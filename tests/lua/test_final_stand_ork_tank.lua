local function script_dir()
	local info = debug and debug.getinfo and debug.getinfo(1, "S")
	local src = (info and info.source) or (arg and arg[0]) or ""
	if string.sub(src, 1, 1) == "@" then
		src = string.sub(src, 2)
	end
	return string.match(src, "^(.*)[/\\][^/\\]+$") or "."
end

local harness = assert(dofile(script_dir() .. "/scar_test_harness.lua"))
local root_dir = harness.public_root_from_script(2)
local allure = harness.load_bridge(root_dir)

local ability_runtime_path = root_dir .. "/assets/shared/scar/ability_runtime.scar"
local mission_runtime_path = root_dir .. "/assets/final_stand/scar/final_stand_mission_runtime.scar"
local summoned_vehicles_path = root_dir .. "/assets/final_stand/scar/final_stand_summoned_vehicles.scar"
local scenarios_py_path = root_dir .. "/packaging/final_stand/final_stand_scenarios.py"

harness.init_scar_constants({ filter_remove = 0 })
harness.install_scartype()

local commands_log = {}
local granted_abilities = {}
local registered_kill_listeners = {}
local world_time = 10.0
local ability_ids = {
	["ability\\core\\race_ork\\survive\\tank_move_to_location"] = 1001,
	["ability\\core\\race_ork\\survive\\tank_cast_boomshot"] = 1002,
	["ability\\core\\race_ork\\survive\\tank_boomshot"] = 1003,
	["ability\\core\\race_imperial_guard\\survive\\chimera_move_to_location"] = 1004,
	["ability\\core\\race_ork\\survive\\global_dakka_run"] = 1005,
	["ability\\core\\race_imperial_guard\\survive\\global_valk_bombing_run"] = 1006,
	["ability\\core\\race_necron\\survive\\awoken\\nightmare"] = 1007,
}

local make_pos = harness.make_pos
harness.install_basic_world(function() return world_time end)
function _G.World_DistancePointToPoint(a, b)
	assert(scartype(a) == ST_SCARPOS and scartype(b) == ST_SCARPOS, "distance requires two positions")
	return harness.distance_xz(a, b)
end

local function make_entity(id, player, squad)
	return { _scartype = ST_ENTITY, id = id, player = player, squad = squad, simVars = {} }
end

local function make_squad(id, player, pos)
	local sq = {
		_scartype = ST_SQUAD,
		id = id,
		player = player,
		pos = pos or make_pos(0, 0),
		entities = {},
		activeCmd = SQUADSTATEID_Idle,
		moving = false,
		attacking = false,
		health = 1.0,
	}
	sq.entities[1] = make_entity(id * 100 + 1, player, sq)
	return sq
end

local function make_sgroup(name, initial_squad)
	local sg = { _scartype = ST_SGROUP, name = name, squads = {} }
	if initial_squad ~= nil then sg.squads[1] = initial_squad end
	return sg
end

local world_players = {
	{ _scartype = ST_PLAYER, id = 101, team = 0, name = "Host" },
	{ _scartype = ST_PLAYER, id = 102, team = 0, name = "Brother" },
	{ _scartype = ST_PLAYER, id = 103, team = 0, name = "AI Companion 2" },
	{ _scartype = ST_PLAYER, id = 104, team = 1, name = "Enemy" },
}

function _G.World_GetPlayerCount() return #world_players end
function _G.World_GetPlayerAt(idx) return world_players[idx] end
function _G.Player_GetID(player) return player.id end
function _G.Player_GetTeam(player) return player and player.team or 0 end
function _G.Player_GetTeamColourName(player) return "colour_" .. tostring(player.id) end
function _G.Player_GrantAbility(player, abilityId)
	granted_abilities[player.id] = granted_abilities[player.id] or {}
	table.insert(granted_abilities[player.id], abilityId)
end

local named_sgroups = {}
function _G.SGroup_Exists(name) return named_sgroups[name] ~= nil end
function _G.SGroup_CreateIfNotFound(name)
	named_sgroups[name] = named_sgroups[name] or make_sgroup(name)
	return named_sgroups[name]
end
function _G.SGroup_FromName(name)
	return assert(named_sgroups[name], "missing sgroup: " .. tostring(name))
end
function _G.SGroup_Clear(sg) sg.squads = {} end
function _G.SGroup_Add(sg, sq) table.insert(sg.squads, sq) end
function _G.SGroup_Remove(sg, sq)
	for i = #sg.squads, 1, -1 do
		if sg.squads[i] == sq then table.remove(sg.squads, i) end
	end
end
function _G.Rule_AddOneShot(fn, delay)
	if (delay or 0) <= 0 then fn() end
end
function _G.Survive_SetAttributeKills() end

function _G.Util_GetAbilityID(bp)
	local id = ability_ids[bp]
	if id == nil then error("Unknown ability blueprint: " .. tostring(bp)) end
	return id
end

function _G.Util_GetPlayerOwner(obj)
	local k = scartype(obj)
	if k == ST_PLAYER then return obj end
	if k == ST_ENTITY or k == ST_SQUAD then return obj.player end
	if k == ST_SGROUP and #obj.squads > 0 then return obj.squads[1].player end
	return nil
end

function _G.Util_GetPosition(obj)
	local k = scartype(obj)
	if k == ST_SCARPOS then return make_pos(obj.x, obj.z) end
	if k == ST_SQUAD then return make_pos(obj.pos.x, obj.pos.z) end
	if k == ST_ENTITY then return make_pos(obj.squad.pos.x, obj.squad.pos.z) end
	if k == ST_SGROUP and #obj.squads > 0 then return make_pos(obj.squads[1].pos.x, obj.squads[1].pos.z) end
	error("no position for " .. tostring(obj))
end

function _G.Util_CreateGroup(name, item)
	assert(item ~= nil, "Invalid item passed in for Util_CreateGroup: NIL")
	if scartype(item) == ST_ENTITY then item = item.squad end
	return make_sgroup(name, item)
end

function _G.Util_GroupDelete(_) end
function _G.Entity_IsValid(_) return true end
function _G.Entity_GetGameID(e) return e.id end
function _G.Entity_GetSquad(e) return e.squad end
function _G.Entity_SetSimVariable(e, var, val)
	assert(var ~= nil, "Entity_SetSimVariable called with nil simvar")
	e.simVars[var] = val
end
function _G.Entity_GetSimVariable(e, var)
	assert(var ~= nil, "Entity_GetSimVariable called with nil simvar")
	return e.simVars[var] or 0
end
function _G.Squad_IsValid(_) return true end
function _G.Squad_GetGameID(sq) return sq.id end
function _G.Squad_Count(sq) return #sq.entities end
function _G.Squad_EntityAt(sq, idx) return sq.entities[idx + 1] end
function _G.SGroup_CountSpawned(sg) return sg ~= nil and #sg.squads or 0 end
function _G.SGroup_GetSpawnedSquadAt(sg, i) return sg ~= nil and sg.squads[i] or nil end
function _G.SGroup_GetRandomSpawnedSquad(sg) return sg ~= nil and sg.squads[1] or nil end
function _G.SGroup_IsMoving(sg, _) return sg ~= nil and #sg.squads > 0 and sg.squads[1].moving or false end
function _G.SGroup_IsDoingAttack(sg, _, _) return sg ~= nil and #sg.squads > 0 and sg.squads[1].attacking or false end
function _G.Util_GetActiveSquadCommand(sg) return sg ~= nil and #sg.squads > 0 and sg.squads[1].activeCmd or SQUADSTATEID_Idle end

function _G.Cmd_StopSquads(sg)
	table.insert(commands_log, { cmd = "stop", sg = sg })
	if sg.squads[1] then
		sg.squads[1].moving = false
		sg.squads[1].attacking = false
		sg.squads[1].activeCmd = SQUADSTATEID_Idle
	end
end

function _G.Cmd_Move(sg, target)
	table.insert(commands_log, { cmd = "move", sg = sg, pos = Util_GetPosition(target) })
	if sg.squads[1] then
		sg.squads[1].moving = true
		sg.squads[1].activeCmd = SQUADSTATEID_Move
	end
end

function _G.Cmd_AttackMove(sg, target)
	table.insert(commands_log, { cmd = "attackmove", sg = sg, pos = Util_GetPosition(target) })
	if sg.squads[1] then
		sg.squads[1].moving = true
		sg.squads[1].activeCmd = SQUADSTATEID_AttackMove
	end
end

function _G.Cmd_Ability(sg, abilityId, target, queued)
	table.insert(commands_log, { cmd = "ability", sg = sg, abilityId = abilityId, pos = Util_GetPosition(target), queued = queued })
	if sg.squads[1] then
		sg.squads[1].moving = false
		sg.squads[1].attacking = false
		sg.squads[1].activeCmd = SQUADSTATEID_Ability
	end
end

function _G.Clone(tbl)
	if type(tbl) ~= "table" then return tbl end
	local copy = {}
	for k, v in pairs(tbl) do
		if type(v) == "table" and k ~= "player" and k ~= "owner" and k ~= "sgroup" and k ~= "squad" then
			copy[k] = Clone(v)
		else
			copy[k] = v
		end
	end
	return copy
end

local stock_enemies_near = {}
function _G.Player_FindFirstEnemyPlayer(player)
	for _, other in ipairs(world_players) do
		if player.team ~= other.team then return other end
	end
end
function _G.SGroup_CreateReplaceIfFound(name)
	local group = SGroup_CreateIfNotFound(name)
	SGroup_Clear(group)
	return group
end
function _G.EGroup_CreateReplaceIfFound(name) return { name = name } end
function _G.Team_GetAllSquadsNearMarker(team, group, origin, radius)
	for _, squad in ipairs(stock_enemies_near) do
		if squad.player.team == team and
			World_DistancePointToPoint(origin, squad.pos) <= radius + (squad.footprint or 0) then
			SGroup_Add(group, squad)
		end
	end
end
function _G.Team_GetAll(team, group, entities)
	for _, squad in ipairs(stock_enemies_near) do
		if squad.player.team == team then SGroup_Add(group, squad) end
	end
end
function _G.SGroup_FilterInfiltrated(group, mode)
	assert(mode == FILTER_REMOVE)
	for i = #group.squads, 1, -1 do
		if group.squads[i].infiltrated then table.remove(group.squads, i) end
	end
end
function _G.SGroup_FilterUnconscious(group, mode)
	assert(mode == FILTER_REMOVE)
	for i = #group.squads, 1, -1 do
		if group.squads[i].unconscious then table.remove(group.squads, i) end
	end
end
function _G.SGroup_ForEach(group, fn)
	for i, squad in ipairs(group.squads) do fn(group, i, squad) end
end
_G.SGroup_ForEachEx = SGroup_ForEach
local stock_spawn_behaviors = nil
local dopp_calls = 0
function _G.Survive_SummonDoppelganger(caster, target, enhancedAttributes)
	dopp_calls = dopp_calls + 1
end

local fake_tank_unit = nil
local base_unit = {}
function base_unit:New(player)
	local u = Clone(self)
	u.player = player
	u.sgroup = make_sgroup("sg_" .. tostring(player.id), nil)
	return u
end
function base_unit:RegisterMinion(u)
	self.minionList = self.minionList or {}
	if type(u.data) == "table" and u.data.name ~= nil then
		self.minionList[u.data.name] = u
	end
	u.owner = self
end
function base_unit:RegisterMinionNoTab(u)
	self:RegisterMinion(u)
end
function base_unit:SetTeamColour() end
function base_unit:TeleportInAnimation() end
function base_unit:EquipWargear() end
function base_unit:Spawn(position, behaviors, modifiers)
	stock_spawn_behaviors = behaviors
	self.spawned = true
	self.behaviors = behaviors
	self.behavior = { state = "idle", stateTime = world_time, stateWaitTime = 0 }
	local sq = make_squad(500, self.player, position)
	self.sgroup = make_sgroup("tank_sg", sq)
	fake_tank_unit = self
end
function base_unit:IncrementSimVariable(simVar, number)
	if simVar == nil then error("stock IncrementSimVariable crashes on nil key") end
	self.simVariables = self.simVariables or {}
	self.simVariables[simVar] = (self.simVariables[simVar] or 0) + number
end
function base_unit:GetSimVariable(simVar)
	if simVar == nil then error("stock GetSimVariable crashes on nil key") end
	return (self.simVariables and self.simVariables[simVar]) or 0
end

local spawn_calls_log = {}
function _G.Action_SpawnLimitedSquad(caster, target, unitName, simVariable, limit, casterVar, noRespawn)
	local casterUnit = Survive.assets.entities[Entity_GetGameID(caster)]
	local unit = Survive.Unit:GetFromName(casterUnit.player, unitName)
	unit.owner = casterUnit
	table.insert(spawn_calls_log, { fn = "limited_squad", unitName = unitName, simVariable = simVariable })
	unit:Spawn(Util_GetPosition(target), {})
end

_G.Survive = {
	data = {
		unitName = {},
		playerRelationshipTable = {
			[101] = world_players[1],
			[102] = world_players[2],
			[103] = world_players[3],
			[104] = world_players[4],
		},
	},
	Unit = base_unit,
	players = {},
	assets = { entities = {} },
	Behavior = {},
	EventHandler = {
		AddEntityKilledListener = function(_, fn, spec)
			table.insert(registered_kill_listeners, { fn = fn, spec = spec })
		end,
	},
	Targeting = {
		GetEnemyTeam = function(unit)
			return unit.enemyTeam or Player_GetTeam(Player_FindFirstEnemyPlayer(Util_GetPlayerOwner(unit.sgroup)))
		end,
		FindNearestEnemyInWorld = function(probe)
			local best, bestD = nil, 999999
			local origin = Util_GetPosition(probe.sgroup)
			for _, sq in ipairs(stock_enemies_near) do
				local d = World_DistancePointToPoint(origin, sq.pos)
				if sq.player.team == Survive.Targeting.GetEnemyTeam(probe) and
					not sq.infiltrated and not sq.unconscious and d < bestD then
					best, bestD = sq, d
				end
			end
			return best and make_sgroup("enemy_world", best) or false
		end,
	},
}

-- With a locally owned Targeting.scar, run the same cases through its real FS callbacks.
if arg and arg[1] then assert(loadfile(arg[1]))() end

function Survive.Unit:GetFromName(player, name)
	local u = Survive.Unit:New(player)
	u.data = { name = name, behaviorList = {} }
	return u
end

-- Crucially mirror the live crash trigger: GetHero() errors on AI companion positional gear.
local function poison_get_hero(self)
	error("bad argument #1 to 'find' (string expected, got nil)")
end

local host_sq, host_hero
local ork_sq, ork_hero
local ai_sq, ai_hero

local function reset_world_state()
	world_time = 10.0
	commands_log = {}
	granted_abilities = {}
	registered_kill_listeners = {}
	named_sgroups = {}
	stock_enemies_near = {}
	stock_spawn_behaviors = nil
	dopp_calls = 0
	fake_tank_unit = nil
	spawn_calls_log = {}

	host_sq = make_squad(1, world_players[1], make_pos(0, 0))
	host_hero = Survive.Unit:New(world_players[1])
	host_hero.sgroup = make_sgroup("host_sg", host_sq)

	ork_sq = make_squad(2, world_players[2], make_pos(10, 0))
	ork_hero = Survive.Unit:New(world_players[2])
	ork_hero.sgroup = make_sgroup("ork_sg", ork_sq)

	ai_sq = make_squad(3, world_players[3], make_pos(-5, 0))
	ai_hero = Survive.Unit:New(world_players[3])
	ai_hero.sgroup = make_sgroup("ai_sg", ai_sq)

	Survive.assets.entities = {
		[host_sq.entities[1].id] = host_hero,
		[ork_sq.entities[1].id] = ork_hero,
		[ai_sq.entities[1].id] = ai_hero,
	}
	Survive.data.unitName = {}
	Survive.data.lssReviveClaims = nil
	Survive.data.lssAlliedFowShared = nil
	Survive.data.lssMinionFowRuleStarted = nil
	Survive.data.lssTrackedFowSquads = nil
	Survive.players = {
		{ id = world_players[1].id, player = world_players[1], group = host_hero.sgroup, hero = host_hero, GetHero = poison_get_hero },
		{ id = world_players[2].id, player = world_players[2], group = ork_hero.sgroup, hero = ork_hero, GetHero = poison_get_hero },
		{ id = world_players[3].id, player = world_players[3], group = ai_hero.sgroup, hero = ai_hero, GetHero = poison_get_hero },
	}
	_G.CommanderRetreat = nil
	_G.familyManager = nil
end

reset_world_state()

assert(loadfile(ability_runtime_path))()
assert(loadfile(mission_runtime_path))()
assert(loadfile(summoned_vehicles_path))()

local function spawn_ork_looted_tank()
	Action_SpawnProtectorUnitForPlayer(ork_sq.entities[1], make_pos(12, 0), "Looted Tank Protector", nil, 0, 0, false, true)
	local tank_sq = make_squad(500, world_players[2], make_pos(12, 0))
	fake_tank_unit.sgroup.squads = { tank_sq }
	commands_log = {}
	return fake_tank_unit, tank_sq, Survive.Behavior.SummonedVehicleAutonomous, stock_spawn_behaviors[1]
end

local function extract_scenario_safe_lookups(py_src)
	local tuple_block = string.match(py_src, "SCENARIO_SAFE_LOOKUPS%s*=%s*(%b())")
	assert(tuple_block ~= nil, "SCENARIO_SAFE_LOOKUPS tuple missing from final_stand_scenarios.py")
	local parts = {}
	local i = 1
	local len = #tuple_block
	while i <= len do
		local ch = string.sub(tuple_block, i, i)
		if ch == "#" then
			local nl = string.find(tuple_block, "\n", i, true)
			i = nl and (nl + 1) or (len + 1)
		elseif ch == "b" then
			local q = string.sub(tuple_block, i + 1, i + 1)
			if q == '"' or q == "'" then
				i = i + 2
				local buf = {}
				while i <= len do
					local c = string.sub(tuple_block, i, i)
					if c == "\\" then
						local nxt = string.sub(tuple_block, i + 1, i + 1)
						if nxt == "r" then
							table.insert(buf, "\r")
						elseif nxt == "n" then
							table.insert(buf, "\n")
						elseif nxt == "t" then
							table.insert(buf, "\t")
						elseif nxt == "\\" or nxt == "'" or nxt == '"' then
							table.insert(buf, nxt)
						else
							table.insert(buf, "\\" .. nxt)
						end
						i = i + 2
					elseif c == q then
						i = i + 1
						break
					else
						table.insert(buf, c)
						i = i + 1
					end
				end
				table.insert(parts, table.concat(buf))
			else
				i = i + 1
			end
		else
			i = i + 1
		end
	end
	local snippet = table.concat(parts)
	assert(#snippet > 0, "extracted SCENARIO_SAFE_LOOKUPS snippet must be non-empty")
	return snippet
end

-- 1. Match-start SCAR helpers & missing function fallbacks
allure.case("match_start_helpers_and_fallbacks", {
	name = "Match-start global ability grants and missing SCAR helper fallbacks",
	description = "At the start of a Final Stand match, heroes receive their granted vehicle and global abilities while fallback SCAR helpers avoid crashes on missing stock functions or AI companion entries.\n\nThis test verifies that:\n\n1. the three shared and Final Stand SCAR runtime modules install once and reload idempotently;\n2. tank move, Dakka Run, Valkyrie bombing run, and Nightmare abilities are granted to the expected players without failing on nil casters;\n3. `Action_ConfuseTarget` delegates to `Survive_ConfuseTarget`, `Survive_RetreatToCaster` issues a move order, and `Survive_DeployBondmate` deploys once without calling `GetHero()`.\n\n**Technical terms:**\n\n1. `LssAbilityRuntimeInstalled` — idempotency guard global set by `ability_runtime.scar`.\n2. `LssFsMissionRuntimeInstalled` — idempotency guard global set by `final_stand_mission_runtime.scar`.\n3. `LssFsSummonedVehiclesInstalled` — idempotency guard global set by `final_stand_summoned_vehicles.scar`.\n4. `poison_get_hero` — mock `GetHero()` method that errors if invoked on an AI companion slot.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Mission Runtime & SCAR Fallbacks",
	story = "Match-start ability grants and safe helper fallbacks",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	allure.step("Verify runtime module guards and idempotent reloads", function()
		assert(loadfile(ability_runtime_path))()
		assert(loadfile(mission_runtime_path))()
		assert(loadfile(summoned_vehicles_path))()
		local guards = {
			abilityRuntime = _G.LssAbilityRuntimeInstalled == true,
			missionRuntime = _G.LssFsMissionRuntimeInstalled == true,
			summonedVehicles = _G.LssFsSummonedVehiclesInstalled == true,
		}
		allure.attach_json("SCAR runtime guard flags", harness.to_json(guards))
		allure.step("Verify all three runtime installation flags are true", function()
			allure.check_eq("LssAbilityRuntimeInstalled == true", _G.LssAbilityRuntimeInstalled, true)
			allure.check_eq("LssFsMissionRuntimeInstalled == true", _G.LssFsMissionRuntimeInstalled, true)
			allure.check_eq("LssFsSummonedVehiclesInstalled == true", _G.LssFsSummonedVehiclesInstalled, true)
		end)
	end)

	allure.step("Invoke match-start ability grant actions", function()
		Action_AddTankMoveAbility(ork_sq.entities[1], nil)
		Action_AddTankMoveAbility(nil, nil)
		Action_AddDakkaRunToPlayers(nil, nil)
		Action_AddValkyrieRunToPlayers(nil, nil)
		Action_AddNightmareToPlayers(nil, nil)
		allure.attach_json("Granted abilities by player", harness.to_json({
			p101 = #(granted_abilities[101] or {}),
			p102 = #(granted_abilities[102] or {}),
			p103 = #(granted_abilities[103] or {}),
		}))
		allure.step("Verify tank and global abilities granted per player", function()
			allure.check_eq("Ork player 102 granted ability count == 5", #(granted_abilities[102] or {}), 5)
			allure.check_eq("Host player 101 granted ability count == 3", #(granted_abilities[101] or {}), 3)
			allure.check_eq("AI player 103 granted ability count == 3", #(granted_abilities[103] or {}), 3)
		end)
	end)

	allure.step("Verify fallback helper functions and bondmate deployment", function()
		local confuse_target = Survive_ConfuseTarget
		Survive_ConfuseTarget = function(caster, target)
			table.insert(commands_log, { cmd = "confuse", caster = caster, target = target })
			return false
		end
		Action_ConfuseTarget(ork_sq.entities[1], nil)
		Survive_ConfuseTarget = confuse_target
		local confuseCmd = commands_log[#commands_log] and commands_log[#commands_log].cmd

		Survive_RetreatToCaster(ork_sq.entities[1], ai_sq)
		local retreatCmd = commands_log[#commands_log] and commands_log[#commands_log].cmd

		Survive_DeployBondmate(world_players[2], nil)
		Survive_DeployBondmate(world_players[2], nil)

		allure.attach_json("Fallback command summary", harness.to_json({
			confuseCmd = confuseCmd,
			retreatCmd = retreatCmd,
			doppCalls = dopp_calls,
		}))
		allure.step("Verify confuse, retreat, and single-shot bondmate dispatch", function()
			allure.check_eq("type(Action_ConfuseTarget) == function", type(Action_ConfuseTarget), "function")
			allure.check_eq("Action_ConfuseTarget delegates to Survive_ConfuseTarget", confuseCmd, "confuse")
			allure.check_eq("type(Survive_RetreatToCaster) == function", type(Survive_RetreatToCaster), "function")
			allure.check_eq("Survive_RetreatToCaster issues move command", retreatCmd, "move")
			allure.check_eq("Survive_DeployBondmate deploys once without GetHero()", dopp_calls, 1)
		end)
	end)
end)

-- 2. Tank spawn with nil simvar + SummonedVehicleAutonomous injection + safe death listener
allure.case("looted_tank_spawn_and_death_listener", {
	name = "Looted Tank spawn attaches autonomous behavior and safe death listener",
	description = "Summoning a Looted Tank Protector tracks the active vehicle safely even when no simulation variable key is supplied, injects autonomous vehicle behavior, and cleans up safely if its squad table is already empty when destroyed.\n\nThis test verifies that:\n\n1. spawning `Looted Tank Protector` with a `nil` simulation variable increments the hero's nil-key counter to `1`;\n2. the spawned vehicle receives `SummonedVehicleAutonomous` as its behavior;\n3. firing the registered kill listener when the minion squad group is empty decrements the counter back to `0` without raising an error.\n\n**Technical terms:**\n\n1. `Action_SpawnProtectorUnitForPlayer` — SCAR spawner for player-owned protector minions.\n2. `SummonedVehicleAutonomous` — autonomous combat and regroup behavior injected for summoned vehicles.\n3. `registered_kill_listeners` — list of entity-death callbacks registered via `Survive.EventHandler.AddEntityKilledListener`.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Looted Tank spawning and death cleanup",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	allure.step("Spawn Looted Tank Protector with nil simvar", function()
		Action_SpawnProtectorUnitForPlayer(ork_sq.entities[1], make_pos(12, 0), "Looted Tank Protector", nil, 0, 0, false, true)
		local simCount = ork_hero:GetSimVariable(nil)
		local behName = type(stock_spawn_behaviors) == "table" and stock_spawn_behaviors[1] and stock_spawn_behaviors[1].name or nil
		allure.attach_json("Spawned tank state", harness.to_json({
			nilSimVar = simCount,
			behaviorName = behName,
			killListeners = #registered_kill_listeners,
		}))
		allure.step("Verify nil simvar tracking and SummonedVehicleAutonomous injection", function()
			allure.check_eq("nil simvar count == 1", simCount, 1)
			allure.check_eq("behavior[1].name == SummonedVehicleAutonomous", behName, "SummonedVehicleAutonomous")
		end)
	end)

	allure.step("Trigger death listener after minion sgroup is cleared", function()
		fake_tank_unit.sgroup.squads = {}
		registered_kill_listeners[1].fn()
		local afterCount = ork_hero:GetSimVariable(nil)
		allure.attach_json("Post-death state", harness.to_json({ nilSimVar = afterCount }))
		allure.step("Verify nil simvar decrements safely to 0", function()
			allure.check_eq("nil simvar after empty death callback == 0", afterCount, 0)
		end)
	end)
end)

-- 3. Autonomous combat: near enemy -> far world enemy -> owner regroup
allure.case("looted_tank_autonomous_target_priority", {
	name = "Summoned Looted Tank prioritizes nearby enemies over distant map targets",
	description = "When no player command is active, a summoned Looted Tank engages distant enemies across the arena and immediately switches priority to closer threats within local scan range.\n\nThis test verifies that:\n\n1. `LootedTankAutonomous` preserves its alias to `SummonedVehicleAutonomous`;\n2. with only a distant enemy (`x = 80`) in the world, the idle tank issues `attackmove` toward `(80, 0)`;\n3. when a closer enemy (`x = 22`) is also present, the tank prioritizes the closer target within 35 meters.\n\n**Technical terms:**\n\n1. `LootedTankAutonomous` — backward-compatibility behavior alias pointing to `SummonedVehicleAutonomous`.\n2. `footprint` — squad radius contribution used by `Team_GetAllSquadsNearMarker`.\n3. `attackmove` — SCAR `Cmd_AttackMove` order emitted toward the chosen target coordinates.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Autonomous vehicle target prioritization",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()
	local tank_unit, tank_sq, beh, beh_params = spawn_ork_looted_tank()

	allure.step("Verify LootedTankAutonomous alias", function()
		allure.check_eq("LootedTankAutonomous == SummonedVehicleAutonomous", Survive.Behavior.LootedTankAutonomous, beh)
	end)

	local far_enemy = make_squad(901, world_players[4], make_pos(80, 0))
	far_enemy.footprint = 34

	allure.step("Tick idle tank with only distant enemy present", function()
		stock_enemies_near = { far_enemy }
		commands_log = {}
		beh["idle"](tank_unit, beh_params)
		allure.attach_json("Commands for distant enemy", harness.to_json({
			count = #commands_log,
			cmd = commands_log[1] and commands_log[1].cmd or nil,
			targetX = commands_log[1] and commands_log[1].pos and commands_log[1].pos.x or nil,
		}))
		allure.step("Verify tank engages distant enemy at x = 80", function()
			allure.check_eq("command count == 1", #commands_log, 1)
			allure.check_eq("command == attackmove", commands_log[1] and commands_log[1].cmd, "attackmove")
			allure.check_eq("target x == 80", commands_log[1] and commands_log[1].pos and commands_log[1].pos.x, 80)
		end)
	end)

	allure.step("Add nearby enemy at x = 22 and tick idle tank", function()
		local near_enemy = make_squad(902, world_players[4], make_pos(22, 0))
		stock_enemies_near = { near_enemy, far_enemy }
		world_time = world_time + 2
		tank_sq.activeCmd = SQUADSTATEID_Idle
		tank_sq.moving = false
		commands_log = {}
		beh["idle"](tank_unit, beh_params)
		allure.attach_json("Commands with nearby and distant enemies", harness.to_json({
			count = #commands_log,
			cmd = commands_log[1] and commands_log[1].cmd or nil,
			targetX = commands_log[1] and commands_log[1].pos and commands_log[1].pos.x or nil,
		}))
		allure.step("Verify tank prioritizes nearby enemy at x = 22", function()
			allure.check_eq("command count == 1", #commands_log, 1)
			allure.check_eq("command == attackmove", commands_log[1] and commands_log[1].cmd, "attackmove")
			allure.check_eq("target x == 22", commands_log[1] and commands_log[1].pos and commands_log[1].pos.x, 22)
		end)
	end)
end)

-- 4. TankMove interrupts active combat, holds during travel, resumes autonomous combat at arrival
allure.case("tank_move_interrupt_and_resume", {
	name = "Player TankMove order interrupts combat, holds during travel, and resumes on arrival",
	description = "Issuing a manual move command to the Looted Tank stops its current attack, prevents the autonomous AI from overriding the move while travelling, and resumes autonomous engagement once the tank reaches its destination.\n\nThis test verifies that:\n\n1. `Action_TankMoveToPosition` emits `stop` followed by `move` while the tank is attacking;\n2. ticking the `moving` behavior state during travel emits zero overriding orders;\n3. once the squad becomes idle near the destination, the next `idle` tick resumes `attackmove`.\n\n**Technical terms:**\n\n1. `Action_TankMoveToPosition` — player-triggered Looted Tank reposition command.\n2. `SQUADSTATEID_Idle` — SCAR squad state constant indicating no active command.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Player move order preemption and resumption",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()
	local tank_unit, tank_sq, beh, beh_params = spawn_ork_looted_tank()
	stock_enemies_near = { make_squad(902, world_players[4], make_pos(22, 0)) }

	allure.step("Issue player TankMove order during active combat", function()
		tank_sq.attacking = true
		commands_log = {}
		Action_TankMoveToPosition(world_players[2], make_pos(40, 0))
		allure.attach_json("TankMove command sequence", harness.to_json({
			count = #commands_log,
			first = commands_log[1] and commands_log[1].cmd or nil,
			second = commands_log[2] and commands_log[2].cmd or nil,
		}))
		allure.step("Verify stop and move commands were issued", function()
			allure.check_eq("command count == 2", #commands_log, 2)
			allure.check_eq("first command == stop", commands_log[1] and commands_log[1].cmd, "stop")
			allure.check_eq("second command == move", commands_log[2] and commands_log[2].cmd, "move")
		end)
	end)

	allure.step("Tick moving state while player move is in flight", function()
		world_time = world_time + 0.5
		commands_log = {}
		beh["moving"](tank_unit, beh_params)
		allure.step("Verify autonomous AI holds during active player move", function()
			allure.check_eq("moving tick command count == 0", #commands_log, 0)
		end)
	end)

	allure.step("Complete travel and tick idle state", function()
		tank_sq.pos = make_pos(38, 0)
		tank_sq.moving = false
		tank_sq.activeCmd = SQUADSTATEID_Idle
		world_time = world_time + 1.0
		commands_log = {}
		beh["idle"](tank_unit, beh_params)
		allure.attach_json("Commands after arrival", harness.to_json({
			count = #commands_log,
			cmd = commands_log[1] and commands_log[1].cmd or nil,
		}))
		allure.step("Verify autonomous attackmove resumes after arrival", function()
			allure.check_eq("arrival command count == 1", #commands_log, 1)
			allure.check_eq("arrival command == attackmove", commands_log[1] and commands_log[1].cmd, "attackmove")
		end)
	end)
end)

-- 5. Boomshot interrupts combat, holds during cast, resumes autonomous combat afterward
allure.case("boomshot_interrupt_and_resume", {
	name = "BoomShot order interrupts combat, holds during cast, and resumes afterward",
	description = "Casting the Looted Tank's BoomShot ability interrupts ongoing combat, holds autonomous orders while the ability channels, and automatically returns the tank to autonomous combat afterward.\n\nThis test verifies that:\n\n1. `Action_BoomShotToPosition` issues `stop` followed by a queued `ability` order for `tank_boomshot` (ID `1003`);\n2. ticking `combat` during the cast emits zero overriding commands;\n3. returning the squad to `idle` resumes autonomous `attackmove`.\n\n**Technical terms:**\n\n1. `Action_BoomShotToPosition` — player-targeted Looted Tank artillery shell command.\n2. `tank_boomshot` — ability blueprint mapped to ID `1003` in the test environment.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "BoomShot ability preemption and resumption",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()
	local tank_unit, tank_sq, beh, beh_params = spawn_ork_looted_tank()
	stock_enemies_near = { make_squad(902, world_players[4], make_pos(22, 0)) }

	allure.step("Issue BoomShot command during active combat", function()
		tank_sq.attacking = true
		commands_log = {}
		Action_BoomShotToPosition(world_players[2], make_pos(55, 0))
		allure.attach_json("BoomShot command sequence", harness.to_json({
			count = #commands_log,
			first = commands_log[1] and commands_log[1].cmd or nil,
			second = commands_log[2] and commands_log[2].cmd or nil,
			abilityId = commands_log[2] and commands_log[2].abilityId or nil,
			queued = commands_log[2] and commands_log[2].queued or nil,
		}))
		allure.step("Verify stop and queued tank_boomshot ability cast", function()
			allure.check_eq("command count == 2", #commands_log, 2)
			allure.check_eq("first command == stop", commands_log[1] and commands_log[1].cmd, "stop")
			allure.check_eq("second command == ability", commands_log[2] and commands_log[2].cmd, "ability")
			allure.check_eq("abilityId == 1003", commands_log[2] and commands_log[2].abilityId, 1003)
			allure.check_eq("queued == true", commands_log[2] and commands_log[2].queued, true)
		end)
	end)

	allure.step("Tick combat behavior while BoomShot is active", function()
		world_time = world_time + 0.5
		commands_log = {}
		beh["combat"](tank_unit, beh_params)
		allure.step("Verify autonomous AI holds during ability cast", function()
			allure.check_eq("combat tick command count == 0", #commands_log, 0)
		end)
	end)

	allure.step("Finish BoomShot cast and tick idle state", function()
		tank_sq.activeCmd = SQUADSTATEID_Idle
		tank_sq.moving = false
		world_time = world_time + 1.0
		commands_log = {}
		beh["idle"](tank_unit, beh_params)
		allure.step("Verify autonomous attackmove resumes after cast", function()
			allure.check_eq("post-cast command count == 1", #commands_log, 1)
			allure.check_eq("post-cast command == attackmove", commands_log[1] and commands_log[1].cmd, "attackmove")
		end)
	end)
end)

-- 6. Between waves regroup, owner-defense priority, target reacquisition, and interrupted order fallback
allure.case("tank_regroup_owner_defense_and_lost_target", {
	name = "Looted Tank regroups between waves, defends owner first, and recovers from lost targets",
	description = "Between waves and during chaotic fights, a summoned tank protects its owner before chasing distant enemies, ignores hidden or downed foes, regroups when no valid targets exist, and recovers cleanly if a player order ends short as a target vanishes.\n\nThis test verifies that:\n\n1. when idle >14m from its owner with zero enemies, the tank moves back toward its owner at `x = 10`;\n2. enemies threatening the owner take priority over distant wave enemies while infiltrated, unconscious, and allied squads are ignored;\n3. when the owner threat disappears, the next tick acquires the remaining distant wave enemy (`x = 155`);\n4. if a player move finishes right as `FindNearestEnemyInWorld` returns an empty group, `lssPlayerOrder` clears, the tank regroups, and the next tick resumes engagement.\n\n**Technical terms:**\n\n1. `lssPlayerOrder` — vehicle unit field tracking active player-issued move/ability overrides.\n2. `FindNearestEnemyInWorld` — targeting callback locating visible conscious enemies anywhere on the map.\n3. `infiltrated` / `unconscious` — squad flags excluded by `SGroup_FilterInfiltrated` and `SGroup_FilterUnconscious`.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Owner regrouping, defense priority, and lost-target recovery",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()
	local tank_unit, tank_sq, beh, beh_params = spawn_ork_looted_tank()

	allure.step("Verify idle regroup toward owner when no enemies exist", function()
		stock_enemies_near = {}
		tank_sq.activeCmd = SQUADSTATEID_Idle
		tank_sq.moving = false
		tank_sq.pos = make_pos(50, 0)
		world_time = world_time + 2.0
		commands_log = {}
		beh["idle"](tank_unit, beh_params)
		allure.attach_json("Regroup command", harness.to_json({
			count = #commands_log,
			cmd = commands_log[1] and commands_log[1].cmd or nil,
			targetX = commands_log[1] and commands_log[1].pos and commands_log[1].pos.x or nil,
		}))
		allure.step("Verify tank moves to owner at x = 10", function()
			allure.check_eq("command count == 1", #commands_log, 1)
			allure.check_eq("command == move", commands_log[1] and commands_log[1].cmd, "move")
			allure.check_eq("regroup x == 10", commands_log[1] and commands_log[1].pos and commands_log[1].pos.x, 10)
		end)
	end)

	local owner_enemy = make_squad(903, world_players[4], make_pos(15, 0))
	local wave_enemy = make_squad(904, world_players[4], make_pos(155, 0))
	local hidden_enemy = make_squad(905, world_players[4], make_pos(105, 0))
	hidden_enemy.infiltrated = true
	local downed_enemy = make_squad(906, world_players[4], make_pos(102, 0))
	downed_enemy.unconscious = true

	allure.step("Prioritize owner threat while excluding infiltrated, downed, and allied squads", function()
		tank_sq.pos = make_pos(100, 0)
		stock_enemies_near = { owner_enemy, wave_enemy, hidden_enemy, downed_enemy, tank_sq }
		world_time = world_time + 2
		commands_log = {}
		beh.moving(tank_unit, beh_params)
		allure.step("Verify attackmove targets owner threat at x = 15", function()
			allure.check_eq("command count == 1", #commands_log, 1)
			allure.check_eq("command == attackmove", commands_log[1] and commands_log[1].cmd, "attackmove")
			allure.check_eq("target x == 15", commands_log[1] and commands_log[1].pos and commands_log[1].pos.x, 15)
		end)
	end)

	allure.step("Reacquire remaining wave enemy when owner threat vanishes", function()
		stock_enemies_near = { wave_enemy }
		world_time = world_time + 2
		commands_log = {}
		beh.moving(tank_unit, beh_params)
		allure.step("Verify attackmove switches to wave enemy at x = 155", function()
			allure.check_eq("command count == 1", #commands_log, 1)
			allure.check_eq("command == attackmove", commands_log[1] and commands_log[1].cmd, "attackmove")
			allure.check_eq("target x == 155", commands_log[1] and commands_log[1].pos and commands_log[1].pos.x, 155)
		end)
	end)

	allure.step("Recover cleanly after interrupted player move and emptied world target group", function()
		Action_TankMoveToPosition(world_players[2], make_pos(200, 0))
		world_time = world_time + 0.5
		beh.moving(tank_unit, beh_params)
		tank_sq.moving, tank_sq.activeCmd = false, SQUADSTATEID_Idle

		local world_target = Survive.Targeting.FindNearestEnemyInWorld
		Survive.Targeting.FindNearestEnemyInWorld = function(unit, params)
			local result = assert(world_target(unit, params))
			SGroup_Clear(result)
			return result
		end
		commands_log = {}
		world_time = world_time + 0.5
		beh.idle(tank_unit, beh_params)
		local orderAfterLoss = tank_unit.lssPlayerOrder
		local regroupCmd = commands_log[1]
		Survive.Targeting.FindNearestEnemyInWorld = world_target

		commands_log = {}
		world_time = world_time + 2
		beh.moving(tank_unit, beh_params)
		local resumeCmd = commands_log[1]

		allure.attach_json("Lost target recovery trace", harness.to_json({
			clearedOrder = orderAfterLoss == nil,
			regroupCmd = regroupCmd and regroupCmd.cmd or nil,
			regroupX = regroupCmd and regroupCmd.pos and regroupCmd.pos.x or nil,
			resumeCmd = resumeCmd and resumeCmd.cmd or nil,
			resumeX = resumeCmd and resumeCmd.pos and resumeCmd.pos.x or nil,
		}))
		allure.step("Verify regroup on empty target group and re-engagement on next tick", function()
			allure.check_eq("lssPlayerOrder cleared", orderAfterLoss, nil)
			allure.check_eq("regroup command == move", regroupCmd and regroupCmd.cmd, "move")
			allure.check_eq("regroup x == 10", regroupCmd and regroupCmd.pos and regroupCmd.pos.x, 10)
			allure.check_eq("next tick command == attackmove", resumeCmd and resumeCmd.cmd, "attackmove")
			allure.check_eq("next tick target x == 155", resumeCmd and resumeCmd.pos and resumeCmd.pos.x, 155)
		end)
	end)
end)

-- 7. Verify scenario lookup guard parsed directly from final_stand_scenarios.py
allure.case("scenario_safe_lookups_from_python", {
	name = "Packaged scenario safe lookup wrapper handles missing markers and entity groups",
	description = "When Final Stand scenarios are packaged from `final_stand_scenarios.py`, an injected SCAR prologue wraps `Marker_FromName` and `EGroup_FromName` so missing arena markers (such as Calderis `gabriel`) and entity groups (such as `statue`) fall back safely instead of crashing mission startup.\n\nThis test verifies that:\n\n1. the exact `SCENARIO_SAFE_LOOKUPS` Python byte tuple extracted from `final_stand_scenarios.py` compiles and executes cleanly in Lua 5.1;\n2. existing markers and entity groups pass through to their stock lookups unchanged;\n3. missing marker `gabriel` falls back to `spawn_lord` (and `Scar_AddInit` registers the installer callback);\n4. missing entity group `statue` safely creates a fallback group via `EGroup_CreateIfNotFound`.\n\n**Technical terms:**\n\n1. `SCENARIO_SAFE_LOOKUPS` — byte-string tuple in `public/packaging/final_stand/final_stand_scenarios.py` prepended to packaged `.scar` scripts.\n2. `LssFsInstallScenarioSafeLookups` — idempotent SCAR installer wrapping `Marker_FromName` and `EGroup_FromName`.\n3. `Scar_AddInit` — SCAR hook registering initialization functions to re-run at mission start.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Scenario Safety & Mission Utilities",
	story = "Scenario marker and EGroup safe fallbacks",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedMarkerExists = _G.Marker_Exists
	local savedMarkerFromName = _G.Marker_FromName
	local savedEGroupExists = _G.EGroup_Exists
	local savedEGroupCreate = _G.EGroup_CreateIfNotFound
	local savedEGroupFromName = _G.EGroup_FromName
	local savedScarAddInit = _G.Scar_AddInit
	local savedInstalled = _G.LssFsScenarioSafeLookupsInstalled

	local guard_snippet
	local scar_init_callbacks = {}
	allure.step("Extract real SCENARIO_SAFE_LOOKUPS snippet from final_stand_scenarios.py", function()
		local spy = assert(io.open(scenarios_py_path, "rb"))
		local spy_src = spy:read("*a")
		spy:close()
		guard_snippet = extract_scenario_safe_lookups(spy_src)
		allure.attach_json("Extracted Python SCAR prologue summary", harness.to_json({
			bytes = #guard_snippet,
			hasInstaller = string.find(guard_snippet, "LssFsInstallScenarioSafeLookups", 1, true) ~= nil,
			hasScarAddInit = string.find(guard_snippet, "Scar_AddInit", 1, true) ~= nil,
		}))
		allure.step("Verify extracted snippet contains installer and Scar_AddInit registration", function()
			allure.check("guard snippet contains LssFsInstallScenarioSafeLookups",
				string.find(guard_snippet, "LssFsInstallScenarioSafeLookups", 1, true) ~= nil)
			allure.check("guard snippet contains Scar_AddInit",
				string.find(guard_snippet, "Scar_AddInit", 1, true) ~= nil)
		end)
	end)

	allure.step("Execute extracted SCAR snippet against mock Marker and EGroup APIs", function()
		_G.LssFsScenarioSafeLookupsInstalled = nil
		_G.Marker_Exists = function(name, _) return name == "spawn_lord" or name == "entry4" or name == "playerStart" end
		_G.Marker_FromName = function(name, mtype)
			if not Marker_Exists(name, mtype) then error("missing marker: " .. tostring(name)) end
			return { name = name, mtype = mtype }
		end
		_G.EGroup_Exists = function(name) return name == "Point1" end
		_G.EGroup_CreateIfNotFound = function(name) return { egroup = name, created = true } end
		_G.EGroup_FromName = function(name)
			if not EGroup_Exists(name) then error("missing egroup: " .. tostring(name)) end
			return { egroup = name, created = false }
		end
		_G.Scar_AddInit = function(fn)
			table.insert(scar_init_callbacks, fn)
			fn()
		end

		assert(loadstring(guard_snippet))()
		local existingMarker = Marker_FromName("entry4", "")
		local fallbackMarker = Marker_FromName("gabriel", "")
		local existingGroup = EGroup_FromName("Point1")
		local fallbackGroup = EGroup_FromName("statue")

		allure.attach_json("Scenario safe lookup resolution", harness.to_json({
			installed = _G.LssFsScenarioSafeLookupsInstalled == true,
			scarInitCount = #scar_init_callbacks,
			existingMarker = existingMarker.name,
			fallbackMarker = fallbackMarker.name,
			existingGroupCreated = existingGroup.created,
			fallbackGroupName = fallbackGroup.egroup,
			fallbackGroupCreated = fallbackGroup.created,
		}))

		allure.step("Verify stock passthrough, Calderis fallback, and EGroup auto-creation", function()
			allure.check_eq("LssFsScenarioSafeLookupsInstalled == true", _G.LssFsScenarioSafeLookupsInstalled, true)
			allure.check_eq("Scar_AddInit callback count == 1", #scar_init_callbacks, 1)
			allure.check_eq("existing marker entry4 passes through", existingMarker.name, "entry4")
			allure.check_eq("missing marker gabriel falls back to spawn_lord", fallbackMarker.name, "spawn_lord")
			allure.check_eq("existing EGroup Point1 not recreated", existingGroup.created, false)
			allure.check_eq("missing EGroup statue created safely", fallbackGroup.created, true)
		end)
	end)

	_G.Marker_Exists = savedMarkerExists
	_G.Marker_FromName = savedMarkerFromName
	_G.EGroup_Exists = savedEGroupExists
	_G.EGroup_CreateIfNotFound = savedEGroupCreate
	_G.EGroup_FromName = savedEGroupFromName
	_G.Scar_AddInit = savedScarAddInit
	_G.LssFsScenarioSafeLookupsInstalled = savedInstalled
end)

-- 8. SummonedVehicleAutonomous supports Chimera Protector and Deff Dread Protector
allure.case("chimera_and_deff_dread_autonomous_vehicles", {
	name = "Chimera Protector and Deff Dread Protector use SummonedVehicleAutonomous behavior",
	description = "Imperial Guard Chimera and Ork Deff Dread summoned protectors share the same autonomous combat and player-move override behavior as the Looted Tank.\n\nThis test verifies that:\n\n1. `Action_AddChimeraMoveAbility` grants `chimera_move_to_location`;\n2. `Chimera Protector` spawns with `SummonedVehicleAutonomous`, attack-moves nearby enemies, yields to `Action_ChimeraMoveToPosition`, and resumes combat after arrival;\n3. `Action_SpawnLimitedSquad` for `Deff Dread Protector` injects `SummonedVehicleAutonomous` and preserves `lssOwnerGroup`.\n\n**Technical terms:**\n\n1. `Action_AddChimeraMoveAbility` — SCAR helper granting `chimera_move_to_location` to the Chimera's owner.\n2. `Action_ChimeraMoveToPosition` — player move command for a summoned Chimera.\n3. `lssOwnerGroup` — unit field preserving the caster hero's squad group for regrouping.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Chimera and Deff Dread vehicle parity",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()
	local savedGetAbId = _G.Util_GetAbilityID
	_G.Util_GetAbilityID = function(bp)
		if bp == "ability\\core\\race_imperial_guard\\survive\\chimera_move_to_location" then return 901 end
		return savedGetAbId(bp)
	end

	local beh = Survive.Behavior.SummonedVehicleAutonomous

	allure.step("Grant Chimera move ability and spawn Chimera Protector", function()
		local before_p1_ab = #(granted_abilities[101] or {})
		Action_AddChimeraMoveAbility(host_sq.entities[1], nil)
		local grantedId = granted_abilities[101] and granted_abilities[101][before_p1_ab + 1]
		Action_SpawnProtectorUnitForPlayer(host_sq.entities[1], make_pos(5, 0), "Chimera Protector", "chimera_alive", 0, 0, false, true)
		local behName = type(stock_spawn_behaviors) == "table" and stock_spawn_behaviors[1] and stock_spawn_behaviors[1].name
		allure.step("Verify Chimera ability grant and autonomous behavior attachment", function()
			allure.check_eq("granted count incremented by 1", #(granted_abilities[101] or {}), before_p1_ab + 1)
			allure.check_eq("granted abilityId == 901", grantedId, 901)
			allure.check_eq("Chimera Protector behavior == SummonedVehicleAutonomous", behName, "SummonedVehicleAutonomous")
		end)
	end)

	allure.step("Verify Chimera autonomous combat, move override, and resumption", function()
		local chimera_unit = fake_tank_unit
		local chimera_sq = make_squad(600, world_players[1], make_pos(5, 0))
		chimera_unit.sgroup.squads = { chimera_sq }
		local chimera_params = stock_spawn_behaviors[1]

		stock_enemies_near = { make_squad(950, world_players[4], make_pos(20, 0)) }
		commands_log = {}
		beh["idle"](chimera_unit, chimera_params)
		local engageCmd = commands_log[1]

		chimera_sq.attacking = true
		commands_log = {}
		Action_ChimeraMoveToPosition(world_players[1], make_pos(45, 0))
		local moveStop, moveGo = commands_log[1], commands_log[2]

		world_time = world_time + 0.5
		commands_log = {}
		beh["moving"](chimera_unit, chimera_params)
		local holdCount = #commands_log

		chimera_sq.pos = make_pos(44, 0)
		chimera_sq.moving = false
		chimera_sq.activeCmd = SQUADSTATEID_Idle
		world_time = world_time + 1.0
		commands_log = {}
		beh["idle"](chimera_unit, chimera_params)
		local resumeCmd = commands_log[1]

		allure.attach_json("Chimera order lifecycle", harness.to_json({
			engageX = engageCmd and engageCmd.pos and engageCmd.pos.x or nil,
			moveStop = moveStop and moveStop.cmd or nil,
			moveToX = moveGo and moveGo.pos and moveGo.pos.x or nil,
			holdCount = holdCount,
			resumeCmd = resumeCmd and resumeCmd.cmd or nil,
		}))
		allure.step("Verify Chimera attackmove, stop/move override, hold, and resume", function()
			allure.check_eq("engage command == attackmove", engageCmd and engageCmd.cmd, "attackmove")
			allure.check_eq("engage target x == 20", engageCmd and engageCmd.pos and engageCmd.pos.x, 20)
			allure.check_eq("override first command == stop", moveStop and moveStop.cmd, "stop")
			allure.check_eq("override second command == move", moveGo and moveGo.cmd, "move")
			allure.check_eq("override move x == 45", moveGo and moveGo.pos and moveGo.pos.x, 45)
			allure.check_eq("hold count during travel == 0", holdCount, 0)
			allure.check_eq("resume command == attackmove", resumeCmd and resumeCmd.cmd, "attackmove")
		end)
	end)

	allure.step("Spawn Deff Dread Protector via Action_SpawnLimitedSquad", function()
		Action_SpawnLimitedSquad(ork_sq.entities[1], make_pos(12, 0), "Deff Dread Protector", "deff_dread", 1, true, true)
		local behName = type(stock_spawn_behaviors) == "table" and stock_spawn_behaviors[1] and stock_spawn_behaviors[1].name
		allure.step("Verify Deff Dread autonomous behavior and preserved owner group", function()
			allure.check_eq("Deff Dread behavior == SummonedVehicleAutonomous", behName, "SummonedVehicleAutonomous")
			allure.check_eq("lssOwnerGroup == ork_hero.sgroup", fake_tank_unit.lssOwnerGroup, ork_hero.sgroup)
		end)
	end)

	_G.Util_GetAbilityID = savedGetAbId
end)

-- 9. Action_SpawnRangerProtector spawns "ranger protector" cleanly instead of Terminator Protector
allure.case("ranger_protector_spawn_and_cleanup", {
	name = "Ranger protector summon tracks alive count and cleans up safely on death",
	description = "Summoning an Eldar Ranger Protector spawns `ranger protector` instead of `Terminator Protector`, registers it in `dread_nocrash`, increments `ls_ranger_alive`, and decrements it back to zero when slain.\n\nThis test verifies that:\n\n1. `Action_SpawnRangerProtector` spawns `ranger protector` and sets `ls_ranger_alive` to `1`;\n2. the spawned squad is added to `dread_nocrash`;\n3. the registered minion death listener decrements `ls_ranger_alive` to `0` even if the squad group is already empty.\n\n**Technical terms:**\n\n1. `Action_SpawnRangerProtector` — SCAR helper summoning Eldar Ranger protector units.\n2. `ls_ranger_alive` — `familyManager.sim_variable` counter tracking live Ranger protectors.\n3. `dread_nocrash` — shared SGroup tracking summoned protectors for cleanup.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Ranger protector spawning and alive counter cleanup",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()
	Survive.data.unitName = { ["ranger protector"] = true, ["Terminator Protector"] = true }
	_G.familyManager = { sim_variable = { ls_ranger_alive = "ls_ranger_alive", ls_terminator_alive = "ls_terminator_alive" } }

	allure.step("Spawn Ranger Protector for host hero", function()
		Action_SpawnRangerProtector(host_sq.entities[1], make_pos(6, 0))
		local unitName = fake_tank_unit and fake_tank_unit.data and fake_tank_unit.data.name or nil
		local aliveCount = host_hero:GetSimVariable("ls_ranger_alive")
		local dreadCount = SGroup_CountSpawned(SGroup_FromName("dread_nocrash"))
		allure.attach_json("Ranger protector spawn state", harness.to_json({
			unitName = unitName,
			ls_ranger_alive = aliveCount,
			dread_nocrash_count = dreadCount,
			killListeners = #registered_kill_listeners,
		}))
		allure.step("Verify unit name, simvar increment, and dread_nocrash tracking", function()
			allure.check_eq("spawned unit name == ranger protector", unitName, "ranger protector")
			allure.check_eq("ls_ranger_alive == 1", aliveCount, 1)
			allure.check("dread_nocrash count >= 1", dreadCount >= 1)
			allure.check("kill listener registered", #registered_kill_listeners >= 1)
		end)
	end)

	allure.step("Invoke minion death listener with empty squad group", function()
		fake_tank_unit.sgroup.squads = {}
		registered_kill_listeners[1].fn()
		local afterAlive = host_hero:GetSimVariable("ls_ranger_alive")
		allure.step("Verify ls_ranger_alive decrements to 0", function()
			allure.check_eq("ls_ranger_alive after death == 0", afterAlive, 0)
		end)
	end)
end)

-- 10. Cadre Protectors and Spore Mine Protector get valid default behaviors
allure.case("cadre_and_spore_mine_protector_behaviors", {
	name = "Cadre and Spore Mine protectors receive valid default SCAR behaviors",
	description = "Non-vehicle protectors such as Tau Guela Cadre and Tyranid Spore Mines receive valid default behaviors instead of empty lists when spawned.\n\nThis test verifies that:\n\n1. `Guela Protector` spawned with `leash = 0` receives a `Protector` behavior bound to `host_hero.sgroup`;\n2. `Spore Mine Protector` spawned via `Action_SpawnLimitedSquad` receives `NonCombatAbilities`, `CombatAbilities`, and `SearchAndDestroy`.\n\n**Technical terms:**\n\n1. `Protector` — stock SCAR escort behavior following a `friend` SGroup.\n2. `NonCombatAbilities` / `CombatAbilities` / `SearchAndDestroy` — standard SCAR AI ability and engagement behaviors.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Default behaviors for non-vehicle protectors",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	allure.step("Spawn Guela Protector with leash = 0", function()
		Action_SpawnProtectorUnitForPlayer(host_sq.entities[1], make_pos(8, 0), "Guela Protector", "cadre_alive", 0, 0, false, true)
		local names = {}
		for _, b in ipairs(stock_spawn_behaviors or {}) do table.insert(names, b.name) end
		allure.attach_json("Guela Protector behaviors", harness.to_json({ behaviors = names }))
		allure.step("Verify single Protector behavior bound to caster sgroup", function()
			allure.check_eq("behavior count == 1", #(stock_spawn_behaviors or {}), 1)
			allure.check_eq("behavior[1].name == Protector", stock_spawn_behaviors[1] and stock_spawn_behaviors[1].name, "Protector")
			allure.check_eq("behavior[1].friend == host_hero.sgroup", stock_spawn_behaviors[1] and stock_spawn_behaviors[1].friend, host_hero.sgroup)
		end)
	end)

	allure.step("Spawn Spore Mine Protector via Action_SpawnLimitedSquad", function()
		Action_SpawnLimitedSquad(host_sq.entities[1], make_pos(9, 0), "Spore Mine Protector", "spore_alive", 5, true, true)
		local names = {}
		for _, b in ipairs(stock_spawn_behaviors or {}) do table.insert(names, b.name) end
		allure.attach_json("Spore Mine Protector behaviors", harness.to_json({ behaviors = names }))
		allure.step("Verify NonCombatAbilities, CombatAbilities, and SearchAndDestroy", function()
			allure.check_eq("behavior count == 3", #(stock_spawn_behaviors or {}), 3)
			allure.check_eq("behavior[1].name == NonCombatAbilities", stock_spawn_behaviors[1] and stock_spawn_behaviors[1].name, "NonCombatAbilities")
			allure.check_eq("behavior[2].name == CombatAbilities", stock_spawn_behaviors[2] and stock_spawn_behaviors[2].name, "CombatAbilities")
			allure.check_eq("behavior[3].name == SearchAndDestroy", stock_spawn_behaviors[3] and stock_spawn_behaviors[3].name, "SearchAndDestroy")
		end)
	end)
end)

-- 11. Safe Action_UpdateSquadColor & co-op Action_RetreatToPosition / Action_RetreatStormtroopersToPosition
allure.case("squad_color_and_coop_retreat_positions", {
	name = "Squad color updates handle unregistered squads safely and co-op retreats stay isolated per player",
	description = "Updating a summoned squad's team color safely ignores unregistered squads, while Imperial Guard co-op retreat positions are stored and recalled independently per player slot.\n\nThis test verifies that:\n\n1. `Action_UpdateSquadColor` returns `false` without error for an unregistered squad, and applies `host_hero.teamColour` for a registered squad;\n2. `Action_RetreatToPosition` stores separate coordinates in `CommanderRetreat.position_player_1` and `position_player_2`;\n3. `Action_RetreatStormtroopersToPosition` dispatches stormtroopers to their owning player's retreat position and safely ignores a `nil` target.\n\n**Technical terms:**\n\n1. `Action_UpdateSquadColor` — SCAR helper applying the owning hero's chapter team color.\n2. `CommanderRetreat` — per-player retreat coordinate table indexed by `position_player_1` / `position_player_2`.\n3. `Action_RetreatStormtroopersToPosition` — SCAR helper issuing `Cmd_RetreatToLocation` to Stormtrooper squads.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Scenario Safety & Mission Utilities",
	story = "Safe squad coloring and per-player co-op retreat positions",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedSetColour = _G.Squad_SetTeamColourByChapter
	local savedGetUpgrade = _G.Util_GetUpgradeID
	local savedHasUpgrade = _G.Squad_HasUpgrade
	local savedRetreatLoc = _G.Cmd_RetreatToLocation

	local team_colour_calls = {}
	_G.Squad_SetTeamColourByChapter = function(sq, colour)
		table.insert(team_colour_calls, { sq = sq, colour = colour })
	end

	allure.step("Check Action_UpdateSquadColor on unregistered and registered squads", function()
		local unregResult = Action_UpdateSquadColor(nil, make_squad(701, world_players[1], make_pos(1, 1)))
		host_hero.teamColour = "blood_ravens"
		Action_UpdateSquadColor(host_sq.entities[1], host_sq)
		allure.attach_json("Team colour update calls", harness.to_json({
			unregisteredResult = unregResult,
			callCount = #team_colour_calls,
			appliedColour = team_colour_calls[1] and team_colour_calls[1].colour or nil,
		}))
		allure.step("Verify safe false return and blood_ravens chapter application", function()
			allure.check_eq("unregistered squad returns false", unregResult, false)
			allure.check_eq("team colour call count == 1", #team_colour_calls, 1)
			allure.check_eq("applied colour == blood_ravens", team_colour_calls[1] and team_colour_calls[1].colour, "blood_ravens")
		end)
	end)

	local retreat_calls = {}
	_G.Util_GetUpgradeID = function(bp) return bp end
	_G.Squad_HasUpgrade = function(sq, upg)
		return sq.upgrades and sq.upgrades[upg] == true or false
	end
	_G.Cmd_RetreatToLocation = function(sg, pos)
		table.insert(retreat_calls, { squadCount = #sg.squads, x = pos.x, z = pos.z })
	end

	allure.step("Record co-op retreat positions and retreat Stormtroopers", function()
		host_sq.upgrades = { ["upgrade\\core\\race_imperial_guard\\survive\\commander_is_player_1"] = true }
		ork_sq.upgrades = { ["upgrade\\core\\race_imperial_guard\\survive\\commander_is_player_2"] = true }
		Action_RetreatToPosition(host_sq, make_pos(10, 10))
		Action_RetreatToPosition(ork_sq, make_pos(20, 20))

		local storm_sq = make_squad(702, world_players[1], make_pos(0, 0))
		storm_sq.upgrades = { ["upgrade\\core\\race_imperial_guard\\survive\\commander_is_player_1"] = true }
		Action_RetreatStormtroopersToPosition(host_sq, storm_sq)
		Action_RetreatStormtroopersToPosition(host_sq, nil)

		allure.attach_json("Co-op retreat positions and stormtrooper orders", harness.to_json({
			p1X = CommanderRetreat and CommanderRetreat.position_player_1 and CommanderRetreat.position_player_1.x or nil,
			p2X = CommanderRetreat and CommanderRetreat.position_player_2 and CommanderRetreat.position_player_2.x or nil,
			retreatCallCount = #retreat_calls,
			stormRetreat = retreat_calls[3],
		}))
		allure.step("Verify isolated player positions and stormtrooper retreat", function()
			allure.check_eq("position_player_1.x == 10", CommanderRetreat.position_player_1.x, 10)
			allure.check_eq("position_player_2.x == 20", CommanderRetreat.position_player_2.x, 20)
			allure.check_eq("retreat_calls count == 3", #retreat_calls, 3)
			allure.check_eq("stormtrooper retreat x == 10", retreat_calls[3] and retreat_calls[3].x, 10)
			allure.check_eq("stormtrooper retreat z == 10", retreat_calls[3] and retreat_calls[3].z, 10)
		end)
	end)

	_G.Squad_SetTeamColourByChapter = savedSetColour
	_G.Util_GetUpgradeID = savedGetUpgrade
	_G.Squad_HasUpgrade = savedHasUpgrade
	_G.Cmd_RetreatToLocation = savedRetreatLoc
end)

-- 12. Survive_BounceFireball uses caster's player instead of hardcoded player 1
allure.case("bounce_fireball_caster_ownership", {
	name = "Bounce Fireball spawns projectile under the caster player and schedules cleanup",
	description = "When an ally in slot 2 or 3 casts Bounce Fireball, the temporary fireball squad is created for that caster's player rather than hardcoded Player 1 and is destroyed by its scheduled cleanup.\n\nThis test verifies that:\n\n1. `Survive_BounceFireball` spawns the fireball squad under `world_players[2]` when cast by player 2;\n2. the spawned fireball casts `fireball_bounce` (ID `902`);\n3. the scheduled one-shot cleanup destroys the temporary SGroup.\n\n**Technical terms:**\n\n1. `Survive_BounceFireball` — SCAR helper implementing chained fireball projectile spawning.\n2. `Rule_AddOneShot` — SCAR timer callback used to destroy temporary projectile SGroups.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Scenario Safety & Mission Utilities",
	story = "Per-caster fireball ownership and cleanup",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedGetAbId = _G.Util_GetAbilityID
	local savedSGroupCreate = _G.SGroup_Create
	local savedCreateSquads = _G.Util_CreateSquadsAtMarker
	local savedRandomPos = _G.Util_GetRandomPosition
	local savedOneShot = _G.Rule_AddOneShot
	local savedDestroyAll = _G.SGroup_DestroyAllSquads

	local bounce_player = nil
	local bounce_destroyed = false
	local one_shot_fn = nil

	_G.Util_GetAbilityID = function(bp)
		if bp == "ability\\core\\race_chaos\\survive\\fireball_bounce" then return 902 end
		return savedGetAbId(bp)
	end
	_G.SGroup_Create = function(name) return make_sgroup(name) end
	_G.Util_CreateSquadsAtMarker = function(player, sg, bp, pos, count, load)
		bounce_player = player
		sg.squads[1] = make_squad(777, player, pos)
	end
	_G.Util_GetRandomPosition = function(obj, r1, r2) return Util_GetPosition(obj) end
	_G.Rule_AddOneShot = function(fn, delay) one_shot_fn = fn end
	_G.SGroup_DestroyAllSquads = function(sg) bounce_destroyed = true; sg.squads = {} end

	allure.step("Cast Survive_BounceFireball from player 2 entity", function()
		commands_log = {}
		Survive_BounceFireball(ork_sq.entities[1], make_pos(30, 30))
		allure.attach_json("Bounce fireball cast state", harness.to_json({
			spawnedPlayerId = bounce_player and bounce_player.id or nil,
			cmdCount = #commands_log,
			cmd = commands_log[1] and commands_log[1].cmd or nil,
			abilityId = commands_log[1] and commands_log[1].abilityId or nil,
			scheduledCleanup = type(one_shot_fn) == "function",
		}))
		allure.step("Verify player 2 ownership, ability 902 cast, and cleanup registration", function()
			allure.check_eq("fireball spawned for world_players[2]", bounce_player, world_players[2])
			allure.check_eq("command count == 1", #commands_log, 1)
			allure.check_eq("command == ability", commands_log[1] and commands_log[1].cmd, "ability")
			allure.check_eq("abilityId == 902", commands_log[1] and commands_log[1].abilityId, 902)
			allure.check_eq("cleanup callback scheduled", type(one_shot_fn), "function")
		end)
	end)

	allure.step("Invoke scheduled cleanup callback", function()
		one_shot_fn()
		allure.step("Verify temporary fireball SGroup destroyed", function()
			allure.check_eq("bounce_destroyed == true", bounce_destroyed, true)
		end)
	end)

	_G.Util_GetAbilityID = savedGetAbId
	_G.SGroup_Create = savedSGroupCreate
	_G.Util_CreateSquadsAtMarker = savedCreateSquads
	_G.Util_GetRandomPosition = savedRandomPos
	_G.Rule_AddOneShot = savedOneShot
	_G.SGroup_DestroyAllSquads = savedDestroyAll
end)

-- 13. Necron Ancient Awakening upgrade flow & all 7 items + Glyph of the Star Gods collision guard
allure.case("necron_ancient_awakening_lifecycle", {
	name = "Necron Overlord Ancient Awakening menu lifecycle, caps, and wargear catalogue",
	description = "An AI Necron Overlord safely opens the Ancient Awakening upgrade menu only out of combat, purchases up to 3 unlocked upgrades without mutating shared base wargear templates, closes or times out rejected purchases, and never confuses the Glyph of the Star Gods with Phase Shifter.\n\nThis test verifies that:\n\n1. unsafe ticks, unowned open menus, cooldown windows, rejected purchase timeouts, non-Overlord squads, and the 3-upgrade cap are respected;\n2. purchasing `nec_area_siphon_heal` and `nec_cmd_nightbringer` updates the actor's ability copies (`awoken\\...`, range, cooldown) without mutating shared templates;\n3. `accessories_glyphs\\...\\nec_glyph_energy_regen` never triggers Phase Shifter awakening;\n4. all 6 remaining awakening items complete their upgrades and set `lssAwakening.done`.\n\n**Technical terms:**\n\n1. `TryNecronAwakening` — behavior helper driving the two-step upgrade menu and purchase confirmation state machine.\n2. `lssAwakening.done` — per-unit table recording confirmed Ancient Awakening item keys.\n3. `upgrade_menu` / `upgrades` — squad simulation variables tracking native upgrade menu page and purchase count.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Necron Awakening & Guard Stance",
	story = "Necron Overlord Ancient Awakening state machine",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedFamilyMgr = _G.familyManager
	local savedGetBp = _G.Squad_GetBlueprintName
	local savedSpawnedAt = _G.SGroup_GetSpawnedSquadAt
	local savedEquipCnt = _G.SGroup_GetEquippedWargearCount
	local savedEquipGet = _G.SGroup_GetEquippedWargear
	local savedGetSimVar = _G.Squad_GetSimVariable
	local savedGetAbId = _G.Util_GetAbilityID
	local savedCmdAb = _G.Cmd_Ability

	local prefix = "ability\\core\\race_necron\\survive\\"
	local page, upgrades, gear, orders = 0, 0, {}, {}
	_G.familyManager = { sim_variable = { upgrade_menu = 1, upgrades = 2 } }
	local lord = "sbps\\core\\race_necron\\survive\\necron_overlord_hero"
	_G.Squad_GetBlueprintName = function(s) return s.blueprint end
	_G.SGroup_GetSpawnedSquadAt = function(group) return group.squad end
	_G.SGroup_GetEquippedWargearCount = function() return #gear end
	_G.SGroup_GetEquippedWargear = function(_, i) return gear[i] end
	_G.Squad_GetSimVariable = function(_, key) if key == 1 then return page end; return upgrades end
	_G.Util_GetAbilityID = function(bp) return bp end
	_G.Cmd_Ability = function(_, id) orders[#orders + 1] = id end

	local tick = Survive.Behavior.TryNecronAwakening
	local base = { blueprint = prefix .. "nec_area_siphon_heal", energyCost = 9, id = "toggle" }
	local original = { toggleAbilities = { base } }
	local unit = { sgroup = { squad = { blueprint = lord } }, data = { abilities = { base } }, behaviorList = { original } }

	allure.step("Exercise menu open, purchase, non-mutating copy, timeout, and 3-upgrade cap", function()
		gear = { "wargear\\nec_glyph_area_siphon_heal", "wargear\\arm_balanced" }
		local unsafeTick = tick(unit, 1, false)
		local unsafeOrders = #orders
		page = 1
		local unownedMenuTick = tick(unit, 2, true)
		local unownedOrders = #orders
		page = 0
		local openTick = tick(unit, 3, true)
		local openOrder = orders[1]
		page = 1
		local buyTick = tick(unit, 4, true)
		local buyOrder = orders[2]
		local beforeConfirmSame = (unit.data.abilities[1] == base)
		page, upgrades = 0, 1
		local confirmTick = tick(unit, 5, true)
		local upgraded = unit.data.abilities[1]

		local cdBlocked = tick(unit, 124, true)
		local cdBlockedOrders = #orders
		local cdReady = tick(unit, 125, true)
		page = 1
		local closeOnDanger = tick(unit, 126, false)
		local closeDangerOrder = orders[#orders]

		page = 0
		local reopenOk = tick(unit, 246, true)
		page = 1
		local armorBuy = tick(unit, 247, true)
		local armorOrder = orders[#orders]
		local timeoutTick = tick(unit, 251, true)
		local timeoutCloseOrder = orders[#orders]

		upgrades, page = 3, 0
		local count = #orders
		local capBlocked = tick(unit, 400, true)
		local capOrders = #orders
		unit.sgroup.squad.blueprint = "other"
		upgrades = 0
		local nonLordBlocked = tick(unit, 401, true)
		local nonLordOrders = #orders

		allure.attach_json("Menu lifecycle trace", harness.to_json({
			upgradedBlueprint = upgraded.blueprint,
			baseBlueprintPreserved = base.blueprint,
			totalOrders = #orders,
		}))

		allure.step("Verify gating, template isolation, timeout close, and caps", function()
			allure.check("unsafe tick returns false with 0 orders", not unsafeTick and unsafeOrders == 0)
			allure.check("unowned open menu ignored", not unownedMenuTick and unownedOrders == 0)
			allure.check("safe tick opens upgrade menu", openTick and openOrder == prefix .. "upgrade_menu_open")
			allure.check("page 1 purchases area_siphon_heal", buyTick and buyOrder == prefix .. "upgrade\\area_siphon_heal")
			allure.check_eq("unconfirmed order does not replace ability", beforeConfirmSame, true)
			allure.check_eq("confirm tick returns false", not confirmTick, true)
			allure.check_eq("upgraded blueprint == awoken\\area_siphon_heal", upgraded.blueprint, prefix .. "awoken\\area_siphon_heal")
			allure.check_eq("upgraded energyCost == nil", upgraded.energyCost, nil)
			allure.check_eq("behaviorList toggle updated", unit.behaviorList[1].toggleAbilities[1], upgraded)
			allure.check_eq("original toggle template preserved", original.toggleAbilities[1], base)
			allure.check_eq("base blueprint preserved", base.blueprint, prefix .. "nec_area_siphon_heal")
			allure.check_eq("base energyCost preserved", base.energyCost, 9)
			allure.check("cooldown blocks at t=124", not cdBlocked and cdBlockedOrders == 2)
			allure.check("cooldown opens at t=125", cdReady)
			allure.check("danger closes open menu", not closeOnDanger and closeDangerOrder == prefix .. "upgrade_menu_close")
			allure.check("reopen at t=246 and purchase arm_balanced", reopenOk and armorBuy and armorOrder == prefix .. "upgrade\\arm_balanced")
			allure.check("rejected purchase closes on timeout", not timeoutTick and timeoutCloseOrder == prefix .. "upgrade_menu_close")
			allure.check("3 native upgrades cap purchases", not capBlocked and capOrders == count)
			allure.check("non-Overlord blueprint ignored", not nonLordBlocked and nonLordOrders == count)
		end)
	end)

	allure.step("Verify Nightbringer summon awakening without healing glyphs", function()
		local normal = {
			blueprint = prefix .. "nec_tessaract_nightbringer",
			energyCost = 45,
			target = { name = "FindEnemy", distance = 50 },
			requirements = { { name = "RechargeTime", min = 60, max = 70 } },
		}
		local attacker = { sgroup = { squad = { blueprint = lord } }, data = { abilities = { normal } } }
		gear = { "wargear\\nec_cmd_nightbringer" }
		page, upgrades = 0, 0
		local openOk = tick(attacker, 410, true)
		page = 1
		local buyOk = tick(attacker, 411, true)
		local buyOrder = orders[#orders]
		page, upgrades = 0, 1
		local confirmOk = tick(attacker, 412, true)
		local summon = attacker.data.abilities[1]

		allure.step("Verify Nightbringer awoken range 35, cooldown 330, and preserved base", function()
			allure.check("menu opens at t=410", openOk)
			allure.check("upgrade\\tessaract_nightbringer ordered", buyOk and buyOrder == prefix .. "upgrade\\tessaract_nightbringer")
			allure.check_eq("confirmation completes", not confirmOk, true)
			allure.check_eq("summon blueprint == awoken\\tessaract_nightbringer", summon.blueprint, prefix .. "awoken\\tessaract_nightbringer")
			allure.check_eq("summon target distance == 35", summon.target.distance, 35)
			allure.check_eq("summon cooldown min == 330", summon.requirements[1].min, 330)
			allure.check_eq("summon initialUse == true", summon.requirements[1].initialUse, true)
			allure.check_eq("base template distance preserved", normal.target.distance, 50)
			allure.check_eq("base template cooldown preserved", normal.requirements[1].min, 60)
		end)
	end)

	allure.step("Verify Glyph of the Star Gods collision guard and 6 remaining items", function()
		local glyphUser = {
			sgroup = { squad = { blueprint = lord } },
			data = {
				abilities = {
					{
						blueprint = prefix .. "nec_phase_shifter",
						target = { name = "FindEnemy", distance = 50 },
						requirements = { { name = "RechargeTime", min = 75, max = 85 } },
					},
				},
			},
		}
		gear = { "wargear\\wargear\\core\\race_necron\\accessories_glyphs\\survive\\nec_glyph_energy_regen" }
		page, upgrades = 0, 0
		local glyphTriggered = tick(glyphUser, 500, true)
		allure.step("Verify Glyph of the Star Gods never triggers Phase Shifter awakening", function()
			allure.check_eq("Glyph of the Star Gods returns false", not glyphTriggered, true)
		end)

		local items = {
			{ path = "wargear\\wargear\\core\\race_necron\\accessories_cmd\\survive\\nec_glyph_energy_regen",
			  key = "nec_glyph_energy_regen", upg = "phase_shifter", base = "nec_phase_shifter", awoken = "phase_shifter",
			  range = 70, cd = 45, hasTarget = true },
			{ path = "wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_necrotic_wall",
			  key = "nec_necrotic_wall", upg = "necrotic_wall", base = "nec_necrotic_wall", awoken = "necrotic_wall",
			  range = 80, cd = 15, hasTarget = true },
			{ path = "wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_tesseract_cube",
			  key = "nec_tesseract_cube", upg = "tessaract_snare", base = "nec_tessaract_snare", awoken = "tessaract_snare",
			  range = 35, cd = 35, hasTarget = true },
			{ path = "wargear\\wargear\\core\\race_necron\\weapon_melee\\survive\\nec_warscythe_double_head",
			  key = "nec_warscythe_double_head", upg = "melee_aoe_smash", base = "nec_melee_aoe_smash", awoken = "melee_aoe_smash",
			  range = 10, cd = 5, hasTarget = false },
			{ path = "wargear\\wargear\\core\\race_necron\\weapon_melee\\survive\\nec_warscythe_standard",
			  key = "nec_warscythe_standard", upg = "wep_warscythe_standard" },
			{ path = "wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_lightning",
			  key = "nec_lightning", upg = "lightning_blast" },
		}
		local results = {}
		for _, case in ipairs(items) do
			local ab = {
				blueprint = case.base and (prefix .. case.base) or (prefix .. "other"),
				target = case.hasTarget and { name = "FindEnemy", distance = 5 } or nil,
				requirements = { { name = "RechargeTime", min = 60, max = 70 } },
			}
			local actor = { sgroup = { squad = { blueprint = lord } }, data = { abilities = { ab } } }
			gear, upgrades, page = { case.path }, 0, 0
			local opened = tick(actor, 600, true)
			page = 1
			local ordered = tick(actor, 601, true)
			local cmdId = orders[#orders]
			page, upgrades = 0, 1
			local confirmed = tick(actor, 602, true)
			local replaced = actor.data.abilities[1]
			table.insert(results, { key = case.key, done = actor.lssAwakening.done[case.key] == true, awoken = replaced.blueprint })

			allure.step("Verify awakening transition for " .. case.key, function()
				allure.check("menu opened for " .. case.key, opened)
				allure.check_eq("upgrade command for " .. case.key, cmdId, prefix .. "upgrade\\" .. case.upg)
				allure.check("purchase order returned true for " .. case.key, ordered)
				allure.check_eq("confirmation completed for " .. case.key, not confirmed, true)
				allure.check_eq("done flag set for " .. case.key, actor.lssAwakening.done[case.key], true)
				if case.awoken then
					allure.check_eq("awoken blueprint for " .. case.key, replaced.blueprint, prefix .. "awoken\\" .. case.awoken)
					allure.check_eq("awoken cooldown for " .. case.key, replaced.requirements[1].min, case.cd)
					allure.check_eq("awoken initialUse for " .. case.key, replaced.requirements[1].initialUse, true)
					if case.hasTarget then
						allure.check_eq("awoken range for " .. case.key, replaced.target.distance, case.range)
					end
				end
			end)
		end
		allure.attach_json("Remaining 6 awakening item outcomes", harness.to_json(results))
	end)

	_G.familyManager = savedFamilyMgr
	_G.Squad_GetBlueprintName = savedGetBp
	_G.SGroup_GetSpawnedSquadAt = savedSpawnedAt
	_G.SGroup_GetEquippedWargearCount = savedEquipCnt
	_G.SGroup_GetEquippedWargear = savedEquipGet
	_G.Squad_GetSimVariable = savedGetSimVar
	_G.Util_GetAbilityID = savedGetAbId
	_G.Cmd_Ability = savedCmdAb
end)

-- 14. Lord General retinue stance switching (Fix Bayonets! / Fire For Effect!)
allure.case("guard_retinue_stance_switching", {
	name = "Lord General retinue stance switching transitions between melee, ranged, and out-of-combat",
	description = "An AI Lord General activates Fix Bayonets! when eligible Guardsmen enter melee, switches to Fire For Effect! after respecting the minimum hold and 20s recharge timers, turns stances off out of combat, and recovers cleanly if an activation order times out.\n\nThis test verifies that:\n\n1. non-eligible `regimented` squads never trigger stance toggles;\n2. melee contact activates `stancehold`, holds for at least 2.2s, toggles off, waits 20s, and activates `stanceattack` for ranged combat;\n3. leaving combat turns `stanceattack` off to clear the movement speed penalty;\n4. an unconfirmed `ON` order times out after its pending deadline, clears `pending`, and recovers cleanly.\n\n**Technical terms:**\n\n1. `TryGuardRetinueStance` — behavior helper managing Imperial Guard retinue stance toggles.\n2. `stancehold` / `stanceattack` — SCAR ability suffixes for Fix Bayonets! and Fire For Effect!.\n3. `lssGuardStance.pending` — in-flight stance toggle state cleared on confirmation or timeout.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Necron Awakening & Guard Stance",
	story = "Imperial Guard retinue stance state machine",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedGetAbId = _G.Util_GetAbilityID
	local savedGetId = _G.Squad_GetGameID
	local savedConscious = _G.Squad_IsAnyConscious
	local savedSqCount = _G.Squad_Count
	local savedEntAt = _G.Squad_EntityAt
	local savedEntBp = _G.Entity_GetBlueprintName
	local savedCountSpawned = _G.SGroup_CountSpawned
	local savedSpawnedAt = _G.SGroup_GetSpawnedSquadAt
	local savedEquipCnt = _G.SGroup_GetEquippedWargearCount
	local savedEquipGet = _G.SGroup_GetEquippedWargear
	local savedPlayerSquads = _G.Player_GetSquads
	local savedDoingAbility = _G.Squad_IsDoingAbility
	local savedInMelee = _G.Squad_IsInMelee
	local savedAttacking = _G.Squad_IsAttacking
	local savedCmdAb = _G.Cmd_Ability

	local igPrefix = "ability\\core\\race_imperial_guard\\survive\\"
	local pGuard = { _scartype = ST_PLAYER, id = 901, team = 0 }
	local heroSq = make_squad(910, pGuard, make_pos(0, 0))
	local guardsSq = make_squad(911, pGuard, make_pos(10, 0))
	guardsSq.entities[1].bp = "ebps\\core\\race_imperial_guard\\survive\\guardsmen_squad"
	local ignoredRegSq = make_squad(912, pGuard, make_pos(2, 0))
	ignoredRegSq.entities[1].bp = "ebps\\core\\race_imperial_guard\\survive\\regimented\\ig_guardsmen_squad"
	local guardSquads = make_sgroup("guard_all", heroSq)
	local doingHold, doingAttack, inMelee, attacking = false, false, false, false
	local guardEquipped = { "wargear\\wargear\\core\\race_imperial_guard\\accessories\\survive\\retinue\\acc_add_sergeant" }
	local issued = {}

	_G.Util_GetAbilityID = function(bp) return bp end
	_G.Squad_GetGameID = function(s) return s.id end
	_G.Squad_IsAnyConscious = function(s) return s.conscious ~= false end
	_G.Squad_Count = function(s) return #(s.entities or {}) end
	_G.Squad_EntityAt = function(s, i) return s.entities[i + 1] end
	_G.Entity_GetBlueprintName = function(e) return e.bp end
	_G.SGroup_CountSpawned = function(g) return #g.squads end
	_G.SGroup_GetSpawnedSquadAt = function(g, i) return g.squads[i] end
	_G.SGroup_GetEquippedWargearCount = function() return #guardEquipped end
	_G.SGroup_GetEquippedWargear = function(_, i) return guardEquipped[i] end
	_G.Player_GetSquads = function(p) return p == pGuard and guardSquads or make_sgroup("empty") end
	_G.Squad_IsDoingAbility = function(s, id)
		if s ~= heroSq then return false end
		if id == igPrefix .. "stancehold" then return doingHold end
		if id == igPrefix .. "stanceattack" then return doingAttack end
		return false
	end
	_G.Squad_IsInMelee = function(s) return s == guardsSq and inMelee end
	_G.Squad_IsAttacking = function(s) return s == guardsSq and attacking end
	_G.Cmd_Ability = function(_, id) issued[#issued + 1] = id end

	local cmdr = { player = pGuard, sgroup = make_sgroup("cmdr", heroSq), data = { abilities = {} } }
	local stance = Survive.Behavior.TryGuardRetinueStance

	allure.step("Ignore non-eligible regimented squads and activate Fix Bayonets on melee", function()
		guardSquads.squads = { heroSq, ignoredRegSq }
		local regRes = stance(cmdr, 10, { { pos = make_pos(2, 0) } })
		local regIssued = #issued

		guardSquads.squads = { heroSq, guardsSq }
		inMelee = true
		local meleeRes = stance(cmdr, 10, { { pos = make_pos(11, 0) } })
		local meleeOrder = issued[#issued]
		doingHold = true
		local holdKeepRes = stance(cmdr, 11, { { pos = make_pos(11, 0) } })

		allure.step("Verify melee stance activation and hold confirmation", function()
			allure.check("regimented-only squad issues no stance", not regRes and regIssued == 0)
			allure.check("melee contact activates stancehold", meleeRes and meleeOrder == igPrefix .. "stancehold")
			allure.check_eq("active melee holds stance without re-toggling", not holdKeepRes, true)
		end)
	end)

	allure.step("Shift from melee to ranged combat respecting min hold and 20s recharge", function()
		inMelee, attacking = false, true
		local earlyOff = stance(cmdr, 12.5, { { pos = make_pos(30, 0) } })
		local earlyCount = #issued
		local minMetOff = stance(cmdr, 13.5, { { pos = make_pos(30, 0) } })
		local offOrder = issued[#issued]
		doingHold = false
		local confirmOff = stance(cmdr, 14.0, { { pos = make_pos(30, 0) } })
		local cdWait = stance(cmdr, 25.0, { { pos = make_pos(30, 0) } })
		local cdWaitCount = #issued
		local attackOn = stance(cmdr, 35.0, { { pos = make_pos(30, 0) } })
		local attackOrder = issued[#issued]
		doingAttack = true
		local attackKeep = stance(cmdr, 35.5, { { pos = make_pos(30, 0) } })

		allure.step("Verify 2.2s minimum hold, 20s cooldown, and Fire For Effect activation", function()
			allure.check("respects 2s minimum duration at t=12.5", not earlyOff and earlyCount == 1)
			allure.check("toggles stancehold OFF at t=13.5", minMetOff and offOrder == igPrefix .. "stancehold")
			allure.check("confirms OFF at t=14.0 without extra order", not confirmOff and #issued >= 2)
			allure.check("respects 20s cooldown at t=25.0", not cdWait and cdWaitCount == 2)
			allure.check("activates stanceattack at t=35.0", attackOn and attackOrder == igPrefix .. "stanceattack")
			allure.check_eq("keeps stanceattack active at t=35.5", not attackKeep, true)
		end)
	end)

	allure.step("Disable stance out of combat and recover from rejected ON command", function()
		attacking = false
		local oocOff = stance(cmdr, 38.0, {})
		local oocOrder = issued[#issued]
		doingAttack = false
		local oocConfirm = stance(cmdr, 39.0, {})

		inMelee = true
		local retryOn = stance(cmdr, 60.0, { { pos = make_pos(11, 0) } })
		local retryOrder = issued[#issued]
		local timeoutTick = stance(cmdr, 63.0, { { pos = make_pos(11, 0) } })
		local pendingAfterTimeout = cmdr.lssGuardStance.pending
		local recoveredTick = stance(cmdr, 66.0, { { pos = make_pos(11, 0) } })
		local recoveredOrder = issued[#issued]

		allure.attach_json("Issued Guard stance orders", harness.to_json(issued))
		allure.step("Verify out-of-combat toggle OFF and timeout recovery", function()
			allure.check("out of combat turns stanceattack OFF", oocOff and oocOrder == igPrefix .. "stanceattack")
			allure.check_eq("OFF confirmed at t=39.0", not oocConfirm, true)
			allure.check("re-enters stancehold at t=60.0", retryOn and retryOrder == igPrefix .. "stancehold")
			allure.check("timeout at t=63.0 clears pending", not timeoutTick and pendingAfterTimeout == nil)
			allure.check("recovered state issues stanceattack at t=66.0", recoveredTick and recoveredOrder == igPrefix .. "stanceattack")
		end)
	end)

	_G.Util_GetAbilityID = savedGetAbId
	_G.Squad_GetGameID = savedGetId
	_G.Squad_IsAnyConscious = savedConscious
	_G.Squad_Count = savedSqCount
	_G.Squad_EntityAt = savedEntAt
	_G.Entity_GetBlueprintName = savedEntBp
	_G.SGroup_CountSpawned = savedCountSpawned
	_G.SGroup_GetSpawnedSquadAt = savedSpawnedAt
	_G.SGroup_GetEquippedWargearCount = savedEquipCnt
	_G.SGroup_GetEquippedWargear = savedEquipGet
	_G.Player_GetSquads = savedPlayerSquads
	_G.Squad_IsDoingAbility = savedDoingAbility
	_G.Squad_IsInMelee = savedInMelee
	_G.Squad_IsAttacking = savedAttacking
	_G.Cmd_Ability = savedCmdAb
end)

-- 15. Duplicate unique revivable protector guard (Looted Tank, Dreadnought, Wraithlord)
allure.case("unique_revivable_protector_guards", {
	name = "Unique revivable protector guard blocks duplicate Looted Tanks, Dreadnoughts, and Wraithlords",
	description = "Unique revivable protectors (Looted Tank, Space Marine Dreadnought, Eldar Wraithlord) cannot be duplicated while alive, unconscious/revivable, or awaiting a drop pod, and only become re-summonable after permanent death.\n\nThis test verifies that:\n\n1. an unconscious Looted Tank blocks a second Looted Tank spawn until its permanent death listener clears `ls_tank_alive`;\n2. an 8-second pending Dreadnought drop pod or unconscious Dreadnought blocks spawning another Dreadnought variant;\n3. an unconscious Wraithlord Melee Protector blocks spawning a Wraithlord Ranged Protector.\n\n**Technical terms:**\n\n1. `Action_SpawnDreadnoughtForPlayer` — SCAR wrapper scheduling an 8s Dreadnought drop-pod spawn via `Rule_AddOneShot`.\n2. `Action_SpawnRevProtectorUnitForPlayer` — SCAR spawner for revivable protector units (Dreadnought, Wraithlord).\n3. `_lssUniqueProtectors` — per-hero runtime registry enforcing single active instance per protector family.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Summoned Vehicle & Protector Runtime",
	story = "Duplicate unique protector prevention across variants",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedOneShot = _G.Rule_AddOneShot
	local savedGetBp = _G.Squad_GetBlueprintName
	local savedGetId = _G.Squad_GetGameID
	local savedConscious = _G.Squad_IsAnyConscious
	local savedCountSq = _G.Squad_Count
	local savedEntAt = _G.Squad_EntityAt
	local savedSpawnedAt = _G.SGroup_GetSpawnedSquadAt
	local savedCountSpawned = _G.SGroup_CountSpawned
	local savedIsValid = _G.Squad_IsValid
	local savedEquipCnt = _G.SGroup_GetEquippedWargearCount
	local savedEquipGet = _G.SGroup_GetEquippedWargear
	local savedCmd = _G.Cmd_Ability

	_G.Squad_GetGameID = function(s) return s.id end
	_G.Squad_IsValid = function() return true end
	_G.Squad_Count = function(s) return #(s.entities or {}) end
	_G.Squad_EntityAt = function(s, i) return s.entities[i + 1] end
	_G.SGroup_CountSpawned = function(g) return g ~= nil and #g.squads or 0 end
	_G.SGroup_GetSpawnedSquadAt = function(g, i) return g.squads[i] end
	_G.Squad_IsAnyConscious = function(s) return s.conscious ~= false end

	local queued = {}
	_G.Rule_AddOneShot = function(fn, delay)
		if (delay or 0) <= 0 then
			fn()
		else
			table.insert(queued, { fn = fn, delay = delay })
		end
	end

	local orkSpawnCount = 0
	local origGetFromName = Survive.Unit.GetFromName
	local origProtector = Action_SpawnProtectorUnitForPlayer
	ork_hero._lssUniqueProtectors = nil
	ork_hero._lssClearedProtectors = nil
	ork_hero._lssNilSimVars = 0
	ork_hero.simVariables = {}
	ork_hero.minionList = {}
	_G.familyManager = {
		sim_variable = {
			ls_tank_alive = "ls_tank_alive",
			dreadnought_alive = "dreadnought_alive",
			ls_wraithlord_alive = "ls_wraithlord_alive",
		},
	}

	local spawnSeq = 0
	local spawnedUnits = {}
	Survive.Unit.GetFromName = function(unitSelf, p, name)
		local u = origGetFromName(unitSelf, p, name)
		local origSpawn = u.Spawn
		function u:Spawn(pos, behaviors, modifiers)
			spawnSeq = spawnSeq + 1
			if name == "Looted Tank Protector" then orkSpawnCount = orkSpawnCount + 1 end
			origSpawn(self, pos, behaviors, modifiers)
			self.sgroup.squads[1].id = 6000 + spawnSeq
			table.insert(spawnedUnits, self)
		end
		return u
	end

	allure.step("Verify Looted Tank duplicate block while unconscious and respawn after death", function()
		SGroup_Clear(SGroup_CreateIfNotFound("dread_nocrash"))
		Action_SpawnProtectorUnitForPlayer(ork_sq.entities[1], make_pos(15, 0), "Looted Tank Protector", "ls_tank_alive", 0, 0, false, true)
		local firstSpawn = orkSpawnCount
		local alive1 = ork_hero:GetSimVariable("ls_tank_alive")
		local dreadCount = SGroup_CountSpawned(SGroup_FromName("dread_nocrash"))

		local firstTank = spawnedUnits[#spawnedUnits]
		firstTank.sgroup.squads[1].conscious = false
		Action_SpawnProtectorUnitForPlayer(ork_sq.entities[1], make_pos(16, 0), "Looted Tank Protector", "ls_tank_alive", 0, 0, false, true)
		local blockedCount = orkSpawnCount

		firstTank.sgroup.squads = {}
		registered_kill_listeners[#registered_kill_listeners].fn()
		local aliveAfterDeath = ork_hero:GetSimVariable("ls_tank_alive")

		Action_SpawnProtectorUnitForPlayer(ork_sq.entities[1], make_pos(17, 0), "Looted Tank Protector", "ls_tank_alive", 0, 0, false, true)
		local respawnCount = orkSpawnCount
		local aliveRespawn = ork_hero:GetSimVariable("ls_tank_alive")

		allure.step("Verify Looted Tank uniqueness and death reset", function()
			allure.check_eq("first tank spawn count == 1", firstSpawn, 1)
			allure.check_eq("ls_tank_alive after first spawn == 1", alive1, 1)
			allure.check("dread_nocrash tracks Looted Tank", dreadCount >= 1)
			allure.check_eq("unconscious tank blocks second spawn", blockedCount, 1)
			allure.check_eq("permanent death resets ls_tank_alive to 0", aliveAfterDeath, 0)
			allure.check_eq("new tank spawns after permanent death", respawnCount, 2)
			allure.check_eq("ls_tank_alive == 1 after respawn", aliveRespawn, 1)
		end)
	end)

	allure.step("Verify Dreadnought drop-pod pending guard and cross-variant unconscious guard", function()
		host_hero._lssUniqueProtectors = nil
		host_hero._lssClearedProtectors = nil
		host_hero.simVariables = {}
		host_hero.minionList = {}
		local smBefore = #spawnedUnits
		queued = {}
		Action_SpawnDreadnoughtForPlayer(host_sq.entities[1], make_pos(5, 5), world_players[1])
		local queuedCount = #queued
		Action_SpawnRevProtectorUnitForPlayer(host_sq.entities[1], make_pos(6, 6), "Dreadnought Assault Cannon Protector", "dreadnought_alive", 0, 35)
		local duringPending = #spawnedUnits
		queued[1].fn()
		local afterDropPod = #spawnedUnits
		local firstDread = spawnedUnits[#spawnedUnits]
		firstDread.sgroup.squads[1].conscious = false
		Action_SpawnRevProtectorUnitForPlayer(host_sq.entities[1], make_pos(7, 7), "Dreadnought Venerable Protector", "dreadnought_alive", 0, 35)
		local afterVenerableAttempt = #spawnedUnits

		allure.step("Verify drop-pod and unconscious Dreadnought variant blocks", function()
			allure.check_eq("drop pod queued count == 1", queuedCount, 1)
			allure.check_eq("pending delay blocks second Dreadnought", duringPending, smBefore)
			allure.check_eq("pending drop pod completes spawn", afterDropPod, smBefore + 1)
			allure.check_eq("unconscious Dreadnought blocks Venerable variant", afterVenerableAttempt, smBefore + 1)
		end)
	end)

	allure.step("Verify Wraithlord cross-variant unconscious guard", function()
		local eldHero = ai_hero
		eldHero._lssUniqueProtectors = nil
		eldHero._lssClearedProtectors = nil
		eldHero.simVariables = {}
		eldHero.minionList = {}
		local wBefore = #spawnedUnits
		registered_kill_listeners = {}
		Action_SpawnRevProtectorUnitForPlayer(ai_sq.entities[1], make_pos(-12, 0), "Wraithlord Melee Protector", "ls_wraithlord_alive", 0, 65)
		local afterFirstWraith = #spawnedUnits
		local wraithAlive = eldHero:GetSimVariable("ls_wraithlord_alive")
		local firstWraith = spawnedUnits[#spawnedUnits]
		firstWraith.sgroup.squads[1].conscious = false
		Action_SpawnRevProtectorUnitForPlayer(ai_sq.entities[1], make_pos(-13, 0), "Wraithlord Ranged Protector", "ls_wraithlord_alive", 0, 35)
		local afterSecondWraith = #spawnedUnits

		allure.attach_json("Unique protector spawn summary", harness.to_json({
			orkSpawnCount = orkSpawnCount,
			totalSpawnedUnits = #spawnedUnits,
		}))
		allure.step("Verify Wraithlord first spawn and unconscious variant block", function()
			allure.check_eq("first Wraithlord spawns", afterFirstWraith, wBefore + 1)
			allure.check_eq("ls_wraithlord_alive == 1", wraithAlive, 1)
			allure.check_eq("unconscious Wraithlord blocks Ranged variant", afterSecondWraith, wBefore + 1)
		end)
	end)

	Survive.Unit.GetFromName = origGetFromName
	Action_SpawnProtectorUnitForPlayer = origProtector
	_G.Rule_AddOneShot = savedOneShot
	_G.Squad_GetBlueprintName = savedGetBp
	_G.Squad_GetGameID = savedGetId
	_G.Squad_IsAnyConscious = savedConscious
	_G.Squad_Count = savedCountSq
	_G.Squad_EntityAt = savedEntAt
	_G.SGroup_GetSpawnedSquadAt = savedSpawnedAt
	_G.SGroup_CountSpawned = savedCountSpawned
	_G.Squad_IsValid = savedIsValid
	_G.SGroup_GetEquippedWargearCount = savedEquipCnt
	_G.SGroup_GetEquippedWargear = savedEquipGet
	_G.Cmd_Ability = savedCmd
end)

-- 16. Nightbringer FOW registration & player-to-player FOW sharing in final_stand_mission_runtime
allure.case("nightbringer_and_allied_fow_sharing", {
	name = "Final Stand mission runtime shares allied fog of war and prunes berserk or dead Nightbringers",
	description = "In Final Stand, allied players share fog of war with one another and see allied Nightbringer summons, while hostile, berserk (`jerkNPC`), or dead Nightbringer squads stop revealing vision and are pruned safely.\n\nThis test verifies that:\n\n1. `Survive.StartPlayers` enables player-to-player FOW sharing (`enable = false`) strictly among Team-0 players and registers the FOW interval and `GE_SquadCreated` hook;\n2. allied Nightbringers register for FOW reveal (`r = 45`) while enemy Nightbringers are ignored;\n3. when an allied Nightbringer turns berserk (`jerkNPC`), its FOW reveal stops and its tracking entry is pruned immediately;\n4. dead `Squad*` objects raising `ParmTraits<Squad*>::Pop` are pruned without throwing both with and without `Squad_IsValid`.\n\n**Technical terms:**\n\n1. `World_EnablePlayerToPlayerFOW` — engine API taking `enable = false` to share vision between two players.\n2. `lssTrackedFowSquads` — `Survive.data` registry of allied summoned squads receiving periodic `FOW_RevealArea` calls.\n3. `jerkNPC` — hostile neutral faction player that takes over berserk Nightbringer summons below 50% HP.",
	epic = "Match Execution & SCAR Runtime",
	feature = "Allied Fog of War & Minion Tracking",
	story = "Nightbringer vision tracking and berserk/dead pruning",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world_state()

	local savedEnableFow = _G.World_EnablePlayerToPlayerFOW
	local savedReveal = _G.FOW_RevealArea
	local savedAddInterval = _G.Rule_AddInterval
	local savedRuleExists = _G.Rule_Exists
	local savedRuleAddEvent = _G.Rule_AddEvent
	local savedGameHasLocal = _G.Game_HasLocalPlayer
	local savedGetBp = _G.Squad_GetBlueprintName
	local savedGetId = _G.Squad_GetGameID
	local savedCountSpawned = _G.SGroup_CountSpawned
	local savedSpawnedAt = _G.SGroup_GetSpawnedSquadAt
	local savedIsValid = _G.Squad_IsValid
	local savedConscious = _G.Squad_IsAnyConscious
	local savedCountSq = _G.Squad_Count
	local savedStartPlayers = Survive.StartPlayers

	local fowShareCalls, revealCalls, intervalCallbacks, squadCreatedCb = {}, {}, {}, nil
	_G.World_EnablePlayerToPlayerFOW = function(a, b, en)
		table.insert(fowShareCalls, { a = a, b = b, enable = en })
	end
	_G.FOW_RevealArea = function(x, z, r, dur)
		table.insert(revealCalls, { x = x, z = z, r = r, dur = dur })
	end
	_G.Rule_AddInterval = function(fn, sec)
		table.insert(intervalCallbacks, { fn = fn, sec = sec })
	end
	_G.Rule_Exists = function(fn) return squadCreatedCb == fn end
	_G.Rule_AddEvent = function(fn, ev) squadCreatedCb = fn end
	_G.Game_HasLocalPlayer = function() return false end
	_G.Squad_GetBlueprintName = function(s) return s.bp end
	_G.Squad_GetGameID = function(s) return s.id end
	_G.Squad_IsValid = function(id) return id ~= nil end
	_G.Squad_IsAnyConscious = function(s) return s.conscious ~= false end
	_G.Squad_Count = function(s) return #(s.entities or {}) end
	_G.SGroup_CountSpawned = function(g) return g ~= nil and #g.squads or 0 end
	_G.SGroup_GetSpawnedSquadAt = function(g, i) return g.squads[i] end

	Survive.data.enemyNPC = world_players[4]
	Survive.data.jerkNPC = { _scartype = ST_PLAYER, id = 109, team = 10001 }
	_G.GE_SquadCreated = _G.GE_SquadCreated or 17
	Survive.StartPlayers = function() return true end
	_G.LssFsMissionRuntimeInstalled = nil
	assert(loadfile(mission_runtime_path))()

	allure.step("Run Survive.StartPlayers to initialize Team-0 FOW sharing and hooks", function()
		Survive.StartPlayers()
		local allTeam0 = #fowShareCalls > 0
		for _, call in ipairs(fowShareCalls) do
			if not (call.enable == false and call.a.team == 0 and call.b.team == 0) then
				allTeam0 = false
			end
		end
		allure.attach_json("FOW hook initialization", harness.to_json({
			shareCallCount = #fowShareCalls,
			allTeam0 = allTeam0,
			intervalCount = #intervalCallbacks,
			hasSquadCreatedCb = type(squadCreatedCb) == "function",
		}))
		allure.step("Verify Team-0 FOW sharing and interval/event hooks", function()
			allure.check("fowShareCalls non-empty", #fowShareCalls > 0)
			allure.check("FOW shared only across Team-0 players with enable=false", allTeam0)
			allure.check_eq("interval callback count == 1", #intervalCallbacks, 1)
			allure.check_eq("GE_SquadCreated hook registered", type(squadCreatedCb), "function")
		end)
	end)

	local allyNb = make_squad(991, world_players[2], make_pos(44, 55))
	allyNb.bp = "sbps\\core\\race_necron\\survive\\necron_nightbringer"
	local enemyNb = make_squad(992, world_players[4], make_pos(88, 99))
	enemyNb.bp = "sbps\\core\\race_necron\\survive\\necron_nightbringer"

	allure.step("Register allied Nightbringer and verify hostile Nightbringer exclusion", function()
		squadCreatedCb(enemyNb)
		local enemyTracked = Survive.data.lssTrackedFowSquads ~= nil and Survive.data.lssTrackedFowSquads[992] ~= nil
		squadCreatedCb(allyNb)
		local allyTracked = Survive.data.lssTrackedFowSquads[991] ~= nil

		revealCalls = {}
		intervalCallbacks[1].fn()
		local sawAllyNb = false
		for _, c in ipairs(revealCalls) do
			if c.x == 44 and c.z == 55 and c.r == 45 and c.dur > 0 then sawAllyNb = true end
		end

		allure.attach_json("Allied Nightbringer reveal state", harness.to_json({
			enemyTracked = enemyTracked,
			allyTracked = allyTracked,
			sawAllyNb = sawAllyNb,
			reveals = revealCalls,
		}))
		allure.step("Verify allied Nightbringer reveals (44, 55) while enemy is untracked", function()
			allure.check_eq("hostile Nightbringer not tracked", enemyTracked, false)
			allure.check_eq("allied Nightbringer tracked", allyTracked, true)
			allure.check_eq("allied Nightbringer reveals FOW", sawAllyNb, true)
		end)
	end)

	allure.step("Flip Nightbringer to jerkNPC and verify immediate FOW pruning", function()
		allyNb.player = Survive.data.jerkNPC
		revealCalls = {}
		intervalCallbacks[1].fn()
		local sawBerserkNb = false
		for _, c in ipairs(revealCalls) do
			if c.x == 44 and c.z == 55 then sawBerserkNb = true end
		end
		allure.step("Verify berserk Nightbringer stops revealing and is pruned", function()
			allure.check_eq("berserk Nightbringer reveals == false", sawBerserkNb, false)
			allure.check_eq("berserk Nightbringer tracking entry pruned", Survive.data.lssTrackedFowSquads[991], nil)
		end)
	end)

	allure.step("Prune dead throwing Squad* both with and without Squad_IsValid", function()
		local deadNb = make_squad(993, world_players[2], make_pos(12, 34))
		deadNb.bp = "sbps\\core\\race_necron\\survive\\necron_nightbringer"
		_G.Squad_GetGameID = function(s)
			if s == deadNb then
				error("Invalid Squad* in ParmTraits<Squad*>::Pop. Possibly dead squad passed in function Squad_GetGameID")
			end
			return s.id
		end
		_G.Squad_IsValid = function(id) return id ~= nil and id ~= 993 end
		Survive.data.lssTrackedFowSquads = { [993] = { squad = deadNb, radius = 45 } }
		revealCalls = {}
		intervalCallbacks[1].fn()
		local prunedWithIsValid = (Survive.data.lssTrackedFowSquads[993] == nil)

		_G.Squad_IsValid = nil
		Survive.data.lssTrackedFowSquads = { [993] = { squad = deadNb, radius = 45 } }
		intervalCallbacks[1].fn()
		local prunedWithoutIsValid = (Survive.data.lssTrackedFowSquads[993] == nil)

		allure.step("Verify dead Nightbringer pruned cleanly in both modes", function()
			allure.check_eq("pruned with Squad_IsValid == true", prunedWithIsValid, true)
			allure.check_eq("pruned with Squad_IsValid == nil", prunedWithoutIsValid, true)
		end)
	end)

	Survive.StartPlayers = savedStartPlayers
	_G.World_EnablePlayerToPlayerFOW = savedEnableFow
	_G.FOW_RevealArea = savedReveal
	_G.Rule_AddInterval = savedAddInterval
	_G.Rule_Exists = savedRuleExists
	_G.Rule_AddEvent = savedRuleAddEvent
	_G.Game_HasLocalPlayer = savedGameHasLocal
	_G.Squad_GetBlueprintName = savedGetBp
	_G.Squad_GetGameID = savedGetId
	_G.SGroup_CountSpawned = savedCountSpawned
	_G.SGroup_GetSpawnedSquadAt = savedSpawnedAt
	_G.Squad_IsValid = savedIsValid
	_G.Squad_IsAnyConscious = savedConscious
	_G.Squad_Count = savedCountSq
end)

print("final_stand_ork_tank_lua_test: ALL PASSED")
