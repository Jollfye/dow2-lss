local function bootstrap_dir()
	local info = debug and debug.getinfo and debug.getinfo(1, "S")
	local src = (info and info.source) or (arg and arg[0]) or ""
	if string.sub(src, 1, 1) == "@" then
		src = string.sub(src, 2)
	end
	return string.match(src, "^(.*)[/\\][^/\\]+$") or "."
end

local harness = assert(dofile(bootstrap_dir() .. "/scar_test_harness.lua"))
local root_dir = harness.public_root_from_script(2)
local allure = harness.load_bridge(root_dir)

local tactics_path = root_dir .. "/assets/shared/scar/ai_companion_tactics.scar"
local doppel_path = root_dir .. "/assets/shared/scar/doppelganger_runtime.scar"

harness.init_scar_constants()
harness.install_scartype()

local make_pos = harness.make_pos
local world_time = 20.0
harness.install_basic_world(function() return world_time end)

local cmd_log = {}
local valid_abilities = {
	["ability\\core\\race_marine\\cpr"] = 100,
	["ability\\core\\race_marine\\survive\\iron_halo"] = 112,
	["ability\\core\\race_marine\\jump"] = 114,
	["ability\\core\\race_marine\\heal_short_range"] = 115,
	["ability\\core\\race_chaos\\survive\\summon_doppelganger"] = 120,
	["ability\\core\\race_chaos\\survive\\consume_narcissist"] = 121,
	["ability\\core\\race_ork\\survive\\deff_ram"] = 122,
	["ability\\core\\race_chaos\\survive\\summon_doppelganger_advanced"] = 123,
	["ability\\core\\race_chaos\\survive\\summon_doppelganger_advanced_workaround"] = 124,
	["ability\\core\\race_chaos\\survive\\summon_doppelganger_khorne"] = 125,
	["ability\\core\\race_chaos\\survive\\summon_doppelganger_slaanesh"] = 126,
}

local valid_sbps = {
	["sbps\\pvp\\race_marine\\survive\\force_commander_hero"] = { bpId = 1001 },
	["sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero"] = { bpId = 1002 },
	["sbps\\pvp\\race_eldar\\survive\\farseer_hero"] = { bpId = 1003 },
	["sbps\\pvp\\race_ork\\tankbusta"] = { bpId = 1004 },
	["sbps\\pvp\\race_imperial_guard\\chimera_survive"] = { bpId = 1005 },
	["sbps\\core\\race_necron\\survive\\necron_nightbringer"] = { bpId = 1006 },
}

local function clone_tbl(tbl)
	if type(tbl) ~= "table" then return tbl end
	local copy = {}
	for k, v in pairs(tbl) do
		if type(v) == "table" and k ~= "player" and k ~= "owner" and k ~= "sgroup" and k ~= "squad" and k ~= "lssOwnerUnit" and k ~= "lssOwnerGroup" then
			copy[k] = clone_tbl(v)
		else
			copy[k] = v
		end
	end
	return copy
end

local p_host = { _scartype = ST_PLAYER, id = 1, team = 0, human = true, colour = "blood_ravens" }
local p_ai1 = { _scartype = ST_PLAYER, id = 2, team = 0, human = false, colour = "black_legion" }
local p_ai2 = { _scartype = ST_PLAYER, id = 3, team = 0, human = false, colour = "ultramarines" }
local p_enemy = { _scartype = ST_PLAYER, id = 5, team = 1, human = false, colour = "evil_sunz" }
local p_jerk = { _scartype = ST_PLAYER, id = 6, team = 1, human = false, colour = "evil_sunz" }
local world_players = { p_host, p_ai1, p_ai2, p_enemy, p_jerk }

function _G.World_GetPlayerCount() return #world_players end
function _G.World_GetPlayerAt(i) return world_players[i] end
function _G.Misc_IsHumanPlayer(p) return p ~= nil and p.human == true end
function _G.Player_GetTeam(p) return p ~= nil and p.team or 0 end
function _G.Player_GetID(p) return p ~= nil and p.id or -1 end
function _G.Player_GetTeamColourName(p) return p ~= nil and p.colour or nil end

function _G.Util_GetAbilityID(bp)
	local id = valid_abilities[bp]
	if id == nil then error("missing ability: " .. tostring(bp)) end
	return id
end
function _G.Util_GetSquadBlueprintID(bp)
	local id = valid_sbps[bp]
	if id == nil then error("missing sbp: " .. tostring(bp)) end
	return id
end
function _G.Misc_GetAbilityEnergyCost(id, sq) return 10 end
function _G.Loc_FormatText(fmtId, arg1, arg2)
	if type(arg1) == "number" then error("unexpected number locName") end
	return "[" .. tostring(arg1) .. "]"
end
function _G.Util_SetAnimatorAction(_, _) end
function _G.Survive_SetAttributeKills(_, _, _) end
function _G.Survive_RegisterMinionDeathEvent(_, _, _, _, _) return false end

local next_ent_id = 100
local next_sq_id = 500
local function make_squad(id, player, pos, hp, conscious, bp, isHeroType, extraTypes, maxHp)
	next_ent_id = next_ent_id + 1
	local unitTypes = {}
	if isHeroType == true then unitTypes.hero = true end
	if type(extraTypes) == "table" then
		for _, t in ipairs(extraTypes) do
			unitTypes[t] = true
		end
	end
	local sq = {
		_scartype = ST_SQUAD,
		id = id,
		player = player,
		pos = pos or make_pos(0, 0),
		hp = hp or 1.0,
		maxHp = maxHp or 400,
		conscious = (conscious ~= false),
		activeCmd = SQUADSTATEID_Idle,
		moving = false,
		attacking = false,
		underAttack = false,
		bp = bp or "",
		entities = {},
	}
	sq.entities[1] = {
		_scartype = ST_ENTITY,
		id = next_ent_id,
		player = player,
		squad = sq,
		isHero = (unitTypes.hero == true),
		unitTypes = unitTypes,
		simVars = {},
	}
	return sq
end

local function make_sgroup(name, sq)
	local sg = { _scartype = ST_SGROUP, name = name, squads = {}, equipped = {} }
	if sq ~= nil then sg.squads[1] = sq end
	return sg
end

local function make_vp(name, pos, owner)
	return { _scartype = ST_EGROUP, name = name, pos = pos, owner = owner }
end
function _G.EGroup_CountSpawned(vp) return 1 end

function _G.Entity_IsValid(eid) return eid ~= nil end
function _G.Entity_GetGameID(e) return e.id end
function _G.Entity_GetSquad(e) return e.squad end
function _G.Entity_IsOfType(e, t)
	if e == nil then return false end
	if e.unitTypes and e.unitTypes[t] == true then return true end
	if t == "hero" then return e.isHero == true end
	return false
end
function _G.Entity_GetSimVariable(e, var)
	return (e ~= nil and e.simVars and e.simVars[var]) or 0
end
function _G.Squad_IsValid(sid) return sid ~= nil end
function _G.Squad_GetGameID(sq) return sq.id end
function _G.Squad_Count(sq) return #sq.entities end
function _G.Squad_EntityAt(sq, idx) return sq.entities[idx + 1] end
function _G.Squad_GetBlueprintName(sq) return sq and sq.bp or "" end
function _G.Squad_GetHealth(sq) return sq.hp end
function _G.Squad_GetHealthMax(sq) return sq.maxHp or 400 end
function _G.Squad_IsAnyConscious(sq) return sq.conscious == true end
function _G.SGroup_Create(name) return make_sgroup(name, nil) end
function _G.SGroup_Add(sg, sq) table.insert(sg.squads, sq) end
function _G.SGroup_CountSpawned(sg) return sg ~= nil and #sg.squads or 0 end
function _G.SGroup_GetSpawnedSquadAt(sg, i) return sg.squads[i] end
function _G.SGroup_GetRandomSpawnedSquad(sg) return sg.squads[1] end
function _G.SGroup_GetAvgHealth(sg) return (#sg.squads > 0 and sg.squads[1].hp) or 0 end
function _G.SGroup_GetEnergy(sg) return 100 end
function _G.SGroup_IsMoving(sg, _) return #sg.squads > 0 and sg.squads[1].moving or false end
function _G.SGroup_IsDoingAttack(sg, _, _) return #sg.squads > 0 and sg.squads[1].attacking or false end
function _G.SGroup_IsUnderAttack(sg, _, _) return #sg.squads > 0 and sg.squads[1].underAttack or false end
function _G.Util_GetActiveSquadCommand(sg) return #sg.squads > 0 and sg.squads[1].activeCmd or SQUADSTATEID_Idle end
function _G.SGroup_GetEquippedWargearCount(sg) return #(sg.equipped or {}) end
function _G.SGroup_GetEquippedWargear(sg, i) return sg.equipped[i] end

function _G.Util_GetPlayerOwner(obj)
	if type(obj) == "table" and obj._scartype == ST_EGROUP then return obj.owner end
	if type(obj) == "table" and obj._scartype == ST_ENTITY then return obj.player end
	if type(obj) == "table" and obj._scartype == ST_SQUAD then return obj.player end
	if type(obj) == "table" and obj._scartype == ST_SGROUP and #obj.squads > 0 then return obj.squads[1].player end
	return nil
end

function _G.Util_GetPosition(obj)
	if scartype(obj) == ST_SCARPOS then return make_pos(obj.x, obj.z) end
	if scartype(obj) == ST_EGROUP or scartype(obj) == ST_SQUAD then return make_pos(obj.pos.x, obj.pos.z) end
	if scartype(obj) == ST_ENTITY then return make_pos(obj.squad.pos.x, obj.squad.pos.z) end
	if scartype(obj) == ST_SGROUP and #obj.squads > 0 then return make_pos(obj.squads[1].pos.x, obj.squads[1].pos.z) end
	return make_pos(0, 0)
end

function _G.Util_GetRandomPosition(obj, _, _) return Util_GetPosition(obj) end
function _G.Util_GetDistance(a, b) return World_DistancePointToPoint(Util_GetPosition(a), Util_GetPosition(b)) end
function _G.Util_CreateGroup(name, item)
	if scartype(item) == ST_ENTITY then item = item.squad end
	return make_sgroup(name, item)
end
function _G.Util_GroupDelete(_) end

function _G.Cmd_Ability(sg, id, target, queued)
	table.insert(cmd_log, { cmd = "ability", actor = sg.squads[1].id, abilityId = id, target = target, queued = queued })
	if id == 100 then sg.squads[1].activeCmd = SQUADSTATEID_Ability end
end
function _G.Cmd_Move(sg, target)
	table.insert(cmd_log, { cmd = "move", actor = sg.squads[1].id, pos = Util_GetPosition(target) })
	sg.squads[1].moving = true
	sg.squads[1].activeCmd = SQUADSTATEID_Move
end
function _G.Cmd_MoveThenCapture(sg, vp)
	table.insert(cmd_log, { cmd = "capture", actor = sg.squads[1].id, vp = vp.name })
	sg.squads[1].moving = true
	sg.squads[1].activeCmd = SQUADSTATEID_Capture
end
function _G.Cmd_Attack(sg, tgtSg)
	table.insert(cmd_log, { cmd = "attack", actor = sg.squads[1].id, targetId = tgtSg.squads[1].id })
	sg.squads[1].attacking = true
end
function _G.Cmd_AttackMove(sg, pos)
	table.insert(cmd_log, { cmd = "attackmove", actor = sg.squads[1].id, pos = Util_GetPosition(pos) })
	sg.squads[1].moving = true
	sg.squads[1].activeCmd = SQUADSTATEID_AttackMove
end

local world_all_units = {}
local world_nearby_override = nil
local spawned_units = {}
local minionTabs = {}
function _G.UI_AddMinionTab(child, parent, slot)
	assert(slot == -1)
	minionTabs[child] = parent
end

_G.ScoreBoard = { controlMultiplierPoints = {} }
_G.WaveManager = { RegisterUnit = function(_, u) u.waveRegistered = true end }
_G.familyManager = {
	sim_variable = {
		doppelganger_alive = "doppelganger_alive",
		armor_enhancer = "armor_enhancer",
		narcissist = "narcissist",
		ls_csm_tzeentch_stack = "ls_csm_tzeentch_stack",
		ls_csm_khorne_stack = "ls_csm_khorne_stack",
		ls_csm_slaanesh_stack = "ls_csm_slaanesh_stack",
	},
}

_G.Survive = {
	data = {
		wargear = {
			["wargear\\wargear\\core\\race_chaos\\armor\\survive\\sorcerer_damage_boost"] = {
				abilities = {
					{
						name = "Summon Doppelganger",
						blueprint = 120,
						target = { name = "GetDoppelgangerTarget", distance = 25, advanced = false },
						abilityBehavior = "Doppelganger",
						requirements = {},
					},
				},
			},
			["wargear\\wargear\\core\\race_chaos\\accessories\\survive\\doppelganger_enhanced"] = {
				abilities = {
					{
						name = "Summon Doppelganger",
						blueprint = 123,
						target = { name = "GetDoppelgangerTarget", distance = 25, advanced = true },
						abilityBehavior = "Doppelganger",
						requirements = {},
					},
				},
			},
			["wargear\\wargear\\core\\race_marine\\accessories\\survive\\iron_halo"] = {
				abilities = {
					{
						blueprint = "ability\\core\\race_marine\\survive\\iron_halo",
						name = "Iron Halo",
						abilityBehavior = "toggle",
						lssDefensive = true,
						lssHealthMax = 0.80,
					},
				},
			},
		},
		playerRelationshipTable = {
			[1] = p_host,
			[2] = p_ai1,
			[3] = p_ai2,
			[5] = p_enemy,
		},
		jerkNPC = p_jerk,
		enemyNPC = p_enemy,
	},
	assets = { entities = {} },
	players = {},
	heroes = {},
	Requirement = {
		Check = function(_, _, _) return true end,
	},
	Targeting = {
		GetAllFriendlyUnconscious = function(self, _)
			local myTeam = Player_GetTeam(self.player)
			local sg = make_sgroup("team_unconscious", nil)
			for _, u in ipairs(world_all_units) do
				if u ~= self and u.sgroup and #u.sgroup.squads > 0 then
					local sq = u.sgroup.squads[1]
					if Player_GetTeam(u.player) == myTeam and not sq.conscious then
						table.insert(sg.squads, sq)
					end
				end
			end
			return (#sg.squads > 0) and sg or false
		end,
		FindAlly = function(self, params)
			local myTeam = Player_GetTeam(self.player)
			for _, u in ipairs(world_all_units) do
				if u ~= self and u.sgroup and #u.sgroup.squads > 0 then
					local sq = u.sgroup.squads[1]
					if Player_GetTeam(u.player) == myTeam then
						if params.which == "Unconscious" and not sq.conscious then return make_sgroup("ally_u", sq) end
						if params.which == "MostDamaged" and sq.conscious then return make_sgroup("ally_d", sq) end
					end
				end
			end
			return false
		end,
		FindEnemy = function(self, params)
			local myTeam = Player_GetTeam(self.player)
			local origin = Util_GetPosition(self.sgroup)
			for _, u in ipairs(world_all_units) do
				if u.sgroup and #u.sgroup.squads > 0 then
					local sq = u.sgroup.squads[1]
					if Player_GetTeam(u.player) ~= myTeam and sq.conscious and
						World_DistancePointToPoint(origin, sq.pos) <= (params.distance or 40) then
						return make_sgroup("fe", sq)
					end
				end
			end
			return false
		end,
		SelfRandomOffset = function(self, _) return Util_GetPosition(self.sgroup) end,
		GetAllNearbyEnemies = function(self, params)
			if world_nearby_override ~= nil then
				return world_nearby_override
			end
			local myTeam = Player_GetTeam(self.player)
			local origin = Util_GetPosition(self.sgroup)
			local sg = make_sgroup("nearby_e", nil)
			for _, u in ipairs(world_all_units) do
				if u.sgroup and #u.sgroup.squads > 0 then
					local sq = u.sgroup.squads[1]
					if Player_GetTeam(u.player) ~= myTeam and sq.conscious and
						World_DistancePointToPoint(origin, sq.pos) <= (params.distance or 40) then
						table.insert(sg.squads, sq)
					end
				end
			end
			return (#sg.squads > 0) and sg or false
		end,
		GetDoppelgangerTarget = function(_, _)
			return false
		end,
		FindNearestEnemyInWorld = function(self, _)
			local myTeam = Player_GetTeam(self.player)
			local origin = Util_GetPosition(self.sgroup)
			local bestSq, bestD = nil, 999999
			for _, u in ipairs(world_all_units) do
				if u.sgroup and #u.sgroup.squads > 0 then
					local sq = u.sgroup.squads[1]
					if Player_GetTeam(u.player) ~= myTeam and sq.conscious then
						local d = World_DistancePointToPoint(origin, sq.pos)
						if d < bestD then
							bestSq, bestD = sq, d
						end
					end
				end
			end
			return bestSq and make_sgroup("fe_world", bestSq) or false
		end,
	},
	Behavior = {
		InitBehavior = function() end,
		FireAbilities = function(_, _) return false end,
		ToggleAbilities = {},
		SearchAndDestroy = { idle = function() end, combat = function() end },
		AddBehavior = function(self, beh)
			self.behaviorList = self.behaviorList or {}
			table.insert(self.behaviorList, beh)
		end,
	},
	Unit = {
		GetPlayerUnit = function(self, player, data)
			local u = {
				player = player,
				data = clone_tbl(data),
				behavior = { stateWaitTime = 0 },
				behaviorList = {},
				SetBehaviors = Survive.Unit.SetBehaviors,
				AddBehavior = Survive.Unit.AddBehavior,
				AddWargearData = Survive.Unit.AddWargearData,
				Spawn = Survive.Unit.Spawn,
				EquipWargear = Survive.Unit.EquipWargear,
				SetTeamColour = Survive.Unit.SetTeamColour,
				SetUnconscious = Survive.Unit.SetUnconscious,
				ApplyAttributes = Survive.Unit.ApplyAttributes,
				IncrementSimVariable = Survive.Unit.IncrementSimVariable,
			}
			return u
		end,
		SetBehaviors = function(self, behaviors)
			self.behaviorList = behaviors or self.data.behaviorList or {}
			Survive.Behavior.InitBehavior(self, 0.1, 1)
		end,
		AddBehavior = function(self, beh)
			Survive.Behavior.AddBehavior(self, beh)
		end,
		AddWargearData = function(self)
			self.data.abilities = self.data.abilities or {}
			for i = 1, SGroup_GetEquippedWargearCount(self.sgroup) do
				local wg = SGroup_GetEquippedWargear(self.sgroup, i)
				local entry = Survive.data.wargear[wg]
				if entry and entry.abilities then
					for _, ab in ipairs(entry.abilities) do
						table.insert(self.data.abilities, clone_tbl(ab))
					end
				end
			end
		end,
		Spawn = function(self, pos, behaviors)
			next_sq_id = next_sq_id + 1
			local bp = self.data.blueprintString or (type(self.data.sbp) == "string" and self.data.sbp) or ""
			local sq = make_squad(next_sq_id, self.player, pos, 1.0, true, bp, false)
			self.sgroup = make_sgroup("spawn_" .. tostring(next_sq_id), sq)
			if type(self.data.wargear) == "table" and next(self.data.wargear) then
				self:EquipWargear(self.data.wargear)
			end
			if self.tabParent then
				UI_AddMinionTab(sq, SGroup_GetSpawnedSquadAt(self.tabParent.sgroup, 1), -1)
			end
			self.behavior = self.behavior or { stateWaitTime = 0 }
			Survive.assets.entities[sq.entities[1].id] = self
			self:SetBehaviors(behaviors)
			self:AddWargearData()
			table.insert(world_all_units, self)
			table.insert(spawned_units, self)
		end,
		EquipWargear = function(self, list)
			if self.errorOnEquip then error("vehicle does not support EquipWargear") end
			self.equippedWargearCalls = self.equippedWargearCalls or {}
			for _, item in ipairs(list) do
				table.insert(self.equippedWargearCalls, item)
			end
		end,
		SetTeamColour = function(self, colour) self.teamColour = colour end,
		SetUnconscious = function(self, state)
			if self.errorOnUnconscious then error("vehicle does not support SetUnconscious") end
			self.unconsciousFlag = state
		end,
		ApplyAttributes = function(self, attrs)
			self.appliedAttributes = (self.appliedAttributes or 0) + 1
		end,
		IncrementSimVariable = function(self, var, delta)
			self.simVars = self.simVars or {}
			self.simVars[var] = (self.simVars[var] or 0) + delta
		end,
	},
}

assert(loadfile(tactics_path))()
assert(_G.LssAiCompanionTacticsInstalled == true, "ai_companion_tactics guard must install")
assert(loadfile(doppel_path))()
assert(_G.LssDoppelgangerRuntimeInstalled == true, "doppelganger_runtime guard must install")
assert(loadfile(doppel_path))()

local tick = Survive.Behavior.LssCompanionTactics["idle"]

local function count_equipped_item(calls, pattern)
	local count = 0
	for _, item in ipairs(calls or {}) do
		if type(item) == "string" and string.find(string.lower(item), pattern, 1, true) then
			count = count + 1
		end
	end
	return count
end

local function summarize_cmd(entry)
	if type(entry) ~= "table" then return nil end
	return {
		cmd = entry.cmd,
		actor = entry.actor,
		abilityId = entry.abilityId,
		vp = entry.vp,
		pos = entry.pos and { x = entry.pos.x, z = entry.pos.z } or nil,
		targetId = entry.targetId or (entry.target and entry.target.id) or nil,
	}
end

local function summarize_cmd_log(log)
	local out = {}
	for _, entry in ipairs(log or {}) do
		table.insert(out, summarize_cmd(entry))
	end
	return out
end

local function make_clone1_abilities()
	return {
		{
			name = "Jump",
			blueprint = "ability\\core\\race_marine\\jump",
			target = { name = "FindEnemy", distance = 45 },
			lssMinHealth = 0.50,
			requirements = {},
		},
		{
			name = "Ally Heal",
			blueprint = "ability\\core\\race_marine\\heal_short_range",
			target = { name = "FindAlly", distance = 25, which = "MostDamaged" },
			lssDefensive = true,
			lssAllyHealthMax = 0.80,
			requirements = {},
		},
		{
			name = "Iron Halo",
			blueprint = "ability\\core\\race_marine\\survive\\iron_halo",
			abilityBehavior = "toggle",
			lssDefensive = true,
			lssHealthMax = 0.80,
			requirements = {},
		},
	}
end

local function reset_world()
	world_time = 20.0
	cmd_log = {}
	spawned_units = {}
	minionTabs = {}
	world_nearby_override = nil
	next_ent_id = 100
	next_sq_id = 500
	ScoreBoard.controlMultiplierPoints = {}
	Survive.data.lssReviveClaims = nil
	Survive.assets.entities = {}
	_G.LssFsMissionOverlayInstalled = nil
	_G.LssFsMissionRuntimeInstalled = nil

	local host_sq = make_squad(1, p_host, make_pos(0, 0), 0.90, true, "sbps\\pvp\\race_marine\\survive\\force_commander_hero", true)
	local host_u = {
		player = p_host,
		sgroup = make_sgroup("host", host_sq),
		data = { name = "Captain" },
		behavior = { stateWaitTime = 0 },
	}
	Survive.assets.entities[host_sq.entities[1].id] = host_u

	local sorc_sq = make_squad(2, p_ai1, make_pos(3, 0), 0.90, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)
	local sorc_u = {
		player = p_ai1,
		sgroup = make_sgroup("sorc", sorc_sq),
		data = { name = "Chaos Sorcerer", behaviorList = { { name = "SearchAndDestroy" } } },
		behavior = { stateWaitTime = 0 },
		RegisterMinion = function(self, u)
			self.lastMinion = u
			u.tabParent = self
		end,
		IncrementSimVariable = Survive.Unit.IncrementSimVariable,
	}
	Survive.assets.entities[sorc_sq.entities[1].id] = sorc_u

	local ally_sq = make_squad(3, p_ai2, make_pos(6, 0), 0.85, true, "sbps\\pvp\\race_eldar\\survive\\farseer_hero", true)
	local ally_u = {
		player = p_ai2,
		sgroup = make_sgroup("ally", ally_sq),
		data = { name = "Farseer Ally", behaviorList = { { name = "SearchAndDestroy" } } },
		behavior = { stateWaitTime = 0 },
	}
	Survive.assets.entities[ally_sq.entities[1].id] = ally_u

	local clone1_sq = make_squad(20, p_enemy, make_pos(20, 0), 0.35, true, "sbps\\pvp\\race_marine\\survive\\force_commander_hero", true)
	local clone1_u = {
		player = p_enemy,
		doppelganger = true,
		sgroup = make_sgroup("clone1", clone1_sq),
		data = {
			name = "Enemy Clone 1",
			sbp = "sbps\\pvp\\race_marine\\survive\\force_commander_hero",
			locName = "Force Commander",
			behaviorList = { { name = "SearchAndDestroy" }, { name = "ReviveUnconscious" } },
			abilities = make_clone1_abilities(),
		},
		behavior = { stateWaitTime = 0 },
		AddBehavior = Survive.Unit.AddBehavior,
	}
	Survive.assets.entities[clone1_sq.entities[1].id] = clone1_u

	local clone2_sq = make_squad(21, p_enemy, make_pos(24, 0), 0.50, false, "sbps\\pvp\\race_eldar\\survive\\farseer_hero", true)
	local clone2_u = {
		player = p_enemy,
		doppelganger = true,
		sgroup = make_sgroup("clone2", clone2_sq),
		data = {
			name = "Enemy Clone 2",
			sbp = "sbps\\pvp\\race_eldar\\survive\\farseer_hero",
			behaviorList = { { name = "SearchAndDestroy" }, { name = "ReviveUnconscious" } },
			abilities = {},
		},
		behavior = { stateWaitTime = 0 },
		AddBehavior = Survive.Unit.AddBehavior,
	}
	Survive.assets.entities[clone2_sq.entities[1].id] = clone2_u

	Survive.players = {
		{ id = 1, player = p_host, hero = host_u },
		{ id = 2, player = p_ai1, hero = sorc_u },
		{ id = 3, player = p_ai2, hero = ally_u },
	}
	world_all_units = { host_u, sorc_u, ally_u, clone1_u, clone2_u }

	return {
		host_sq = host_sq,
		host_u = host_u,
		sorc_sq = sorc_sq,
		sorc_u = sorc_u,
		ally_sq = ally_sq,
		ally_u = ally_u,
		clone1_sq = clone1_sq,
		clone1_u = clone1_u,
		clone2_sq = clone2_sq,
		clone2_u = clone2_u,
	}
end

allure.case("wave_clone_tactics_and_defensive_heal", {
	name = "Wave 16/20 enemy clone adopts companion tactics and casts defensive heal at low HP",
	description = [[During Waves 16 and 20, enemy doppelganger clones mirror player heroes on the arena.

This test verifies that:

1. an enemy wave clone adopts companion combat tactics, auto-attaches toggleable wargear behaviors, and strips stock unconscious-revive loops;
2. at critically low health, the wave clone prioritizes casting its defensive ally heal rather than jumping into combat.

**Technical terms:**

1. `LssCompanionTactics` — custom AI behavior injected in place of stock hero combat loops.
2. `ReviveUnconscious` — stock SCAR revive behavior stripped to prevent conflicting revive claims.
3. `ToggleAbilities` — behavior entry generated automatically for `toggle`-mode abilities such as Iron Halo.
4. `FireAbilities` — combat ability evaluator enforcing defensive priority thresholds.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Wave Clone Tactics & Revive Claims",
	story = "Wave clone behavior sanitization and defensive cast priority",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()
	local cloneToggle = nil
	local sawRevive = false
	local behaviorNames = {}

	allure.step("Initialize behaviors and wargear on Wave 16/20 clone", function()
		Survive.Unit.SetBehaviors(w.clone1_u, nil)
		Survive.Unit.AddWargearData(w.clone1_u)
		for _, b in ipairs(w.clone1_u.behaviorList) do
			table.insert(behaviorNames, b.name)
			if b.name == "ReviveUnconscious" then sawRevive = true end
			if b.name == "ToggleAbilities" then cloneToggle = b end
		end
		allure.attach_json("Wave clone initialized behavior list", harness.to_json({
			behaviors = behaviorNames,
			toggleAbilityCount = cloneToggle and #cloneToggle.toggleAbilities or 0,
		}))
		allure.step("Verify sanitized behavior stack", function()
			allure.check_eq("First behavior is LssCompanionTactics", w.clone1_u.behaviorList[1].name, "LssCompanionTactics")
			allure.check("Stock ReviveUnconscious is stripped", not sawRevive)
			allure.check("ToggleAbilities auto-attached with 1 toggle entry", cloneToggle ~= nil and #cloneToggle.toggleAbilities == 1)
		end)
	end)

	allure.step("Evaluate FireAbilities at low HP (0.35)", function()
		w.clone2_sq.hp = 0.50
		w.clone2_sq.conscious = true
		w.clone1_sq.hp = 0.35
		cmd_log = {}
		local fired = Survive.Behavior.FireAbilities(w.clone1_u, {})
		allure.attach_json("Low-HP wave clone cast log", harness.to_json({
			fired = fired,
			commands = summarize_cmd_log(cmd_log),
		}))
		allure.step("Verify defensive heal priority over offensive jump", function()
			allure.check_eq("FireAbilities returns true", fired, true)
			allure.check_eq("Single command issued", #cmd_log, 1)
			allure.check_eq("Cast ability is Ally Heal (115)", cmd_log[1].abilityId, 115)
		end)
	end)
end)

allure.case("wave_clone_revive_isolation_and_vp_hunt", {
	name = "Wave clone isolates team revive claims, decaps opponent VPs, and hunts idle targets",
	description = [[Enemy wave clones revive fallen clones on their own team without colliding with allied companion revive claims, then capture opponent Victory Points and hunt remaining foes when idle.

This test verifies that:

1. revive claims stay strictly separated between the player team and the enemy wave team;
2. an idle wave clone captures an opponent-controlled Victory Point before marching across the arena;
3. once all Victory Points are secured, the idle wave clone attack-moves toward the nearest opposing hero.

**Technical terms:**

1. `lssReviveClaims` — per-team table preventing multiple heroes from claiming the same downed squad.
2. `controlMultiplierPoints` — scoreboard list of Victory Points evaluated during idle behavior ticks.
3. `attackmove` — SCAR movement-with-engagement order issued when hunting distant enemies.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Wave Clone Tactics & Revive Claims",
	story = "Per-team revive claim isolation and Victory Point hunting",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()

	allure.step("Tick idle behavior with downed units on both teams", function()
		w.clone2_sq.conscious = false
		w.ally_sq.conscious = false
		cmd_log = {}
		tick(w.clone1_u, {})
		tick(w.sorc_u, {})
		allure.attach_json("Per-team revive claims state", harness.to_json({
			clone1Claim = w.clone1_u.lssRevive and w.clone1_u.lssRevive.gid or nil,
			sorcClaim = w.sorc_u.lssRevive and w.sorc_u.lssRevive.gid or nil,
			team1ClaimMatches = Survive.data.lssReviveClaims[1] and Survive.data.lssReviveClaims[1][w.clone2_sq.id] == w.clone1_u,
			team0ClaimMatches = Survive.data.lssReviveClaims[0] and Survive.data.lssReviveClaims[0][w.ally_sq.id] == w.sorc_u,
		}))
		allure.step("Verify isolated revive claims per team", function()
			allure.check("Enemy wave clone claims downed enemy clone", w.clone1_u.lssRevive ~= nil and w.clone1_u.lssRevive.gid == w.clone2_sq.id)
			allure.check("Allied Sorcerer claims downed allied Farseer", w.sorc_u.lssRevive ~= nil and w.sorc_u.lssRevive.gid == w.ally_sq.id)
			allure.check("Team 1 claim table tracks clone1_u", type(Survive.data.lssReviveClaims[1]) == "table" and Survive.data.lssReviveClaims[1][w.clone2_sq.id] == w.clone1_u)
			allure.check("Team 0 claim table tracks sorc_u separately", type(Survive.data.lssReviveClaims[0]) == "table" and Survive.data.lssReviveClaims[0][w.ally_sq.id] == w.sorc_u)
		end)
	end)

	local player_vp = make_vp("PointPlayer", make_pos(55, 0), p_host)

	allure.step("Recover downed units and tick idle clone near opponent-owned VP", function()
		w.clone2_sq.conscious = true
		w.ally_sq.conscious = true
		w.clone1_u.lssRevive = nil
		w.sorc_u.lssRevive = nil
		w.clone1_sq.hp = 0.90
		w.clone1_sq.pos = make_pos(40, 0)
		w.clone1_sq.activeCmd = SQUADSTATEID_Idle
		w.clone1_sq.moving = false
		ScoreBoard.controlMultiplierPoints = { player_vp }
		w.host_sq.pos = make_pos(-60, 0)
		w.sorc_sq.pos = make_pos(-60, 0)
		w.ally_sq.pos = make_pos(-60, 0)
		world_time = world_time + 2.0
		cmd_log = {}
		tick(w.clone1_u, {})
		allure.attach_json("VP capture command log", harness.to_json(summarize_cmd_log(cmd_log)))
		allure.step("Verify wave clone decaps opponent VP", function()
			allure.check_eq("Single command issued", #cmd_log, 1)
			allure.check_eq("Command is capture", cmd_log[1].cmd, "capture")
			allure.check_eq("Target VP is PointPlayer", cmd_log[1].vp, "PointPlayer")
		end)
	end)

	allure.step("Secure VP and tick idle clone to hunt distant opposing units", function()
		player_vp.owner = p_enemy
		world_time = world_time + 2.0
		w.clone1_sq.activeCmd = SQUADSTATEID_Idle
		w.clone1_sq.moving = false
		cmd_log = {}
		tick(w.clone1_u, {})
		allure.attach_json("Map hunt command log", harness.to_json(summarize_cmd_log(cmd_log)))
		allure.step("Verify wave clone attack-moves toward opposing hero", function()
			allure.check_eq("Single command issued", #cmd_log, 1)
			allure.check_eq("Command is attackmove", cmd_log[1].cmd, "attackmove")
			allure.check_eq("Target x coordinate is -60", cmd_log[1].pos.x, -60)
		end)
	end)
end)

allure.case("sorcerer_doppelganger_of_wave_clone", {
	name = "Chaos Sorcerer summons friendly doppelganger from enemy wave clone with sanitized tactics",
	description = [[When the Chaos Sorcerer casts Summon Doppelganger on a Wave 16/20 enemy clone, the summoned copy joins the Sorcerer's team, keeps hero revive permission, avoids double attribute scaling, deduplicates abilities, heals defensively, revives fallen allies, and leashes back to the Sorcerer.

This test verifies that:

1. the spawned doppelganger switches to team 0, keeps hero-revive capability, and skips duplicate `enhancedAttributes`;
2. duplicate abilities are deduplicated and conflicting stock behaviors are replaced with `LssCompanionTactics` and `ToggleAbilities`;
3. the doppelganger casts defensive healing at low HP, revives downed team-0 allies, and regroups when idle beyond leash range.

**Technical terms:**

1. `Survive_SummonDoppelganger` — SCAR entry point spawning and configuring a doppelganger minion.
2. `lssDoppelgangerCanRevive` — flag allowing hero-derived doppelgangers to revive knocked-out allies.
3. `appliedAttributes` — counter verifying `ApplyAttributes` is skipped when cloning an existing wave clone.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Doppelganger Summoning & Guards",
	story = "Friendly doppelganger lifecycle when cloning enemy wave heroes",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()
	w.clone1_u.data.abilities = {
		{
			name = "Ally Heal",
			blueprint = "ability\\core\\race_marine\\heal_short_range",
			target = { name = "FindAlly", distance = 25, which = "MostDamaged" },
			lssDefensive = true,
			lssAllyHealthMax = 0.80,
			requirements = {},
		},
		{
			name = "Ally Heal",
			blueprint = "ability\\core\\race_marine\\heal_short_range",
			target = { name = "FindAlly", distance = 25, which = "MostDamaged" },
			lssDefensive = true,
			lssAllyHealthMax = 0.80,
			requirements = {},
		},
		{
			name = "Iron Halo",
			blueprint = "ability\\core\\race_marine\\survive\\iron_halo",
			abilityBehavior = "toggle",
			lssDefensive = true,
			lssHealthMax = 0.80,
			requirements = {},
		},
	}

	local dopp_wave = nil
	allure.step("Summon enhanced doppelganger from Wave 16/20 enemy clone", function()
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], w.clone1_sq, true)
		dopp_wave = spawned_units[1]
		local behaviors = {}
		local doppHasToggle = false
		local hasUnsafeBehavior = false
		for _, b in ipairs(dopp_wave.behaviorList) do
			table.insert(behaviors, b.name)
			if b.name == "SearchAndDestroy" or b.name == "SelfPreservation" or
				b.name == "CaptureThenDestroy" or b.name == "ReviveUnconscious" then
				hasUnsafeBehavior = true
			end
			if b.name == "ToggleAbilities" then doppHasToggle = true end
		end
		allure.attach_json("Summoned wave-clone doppelganger state", harness.to_json({
			team = dopp_wave and Player_GetTeam(dopp_wave.player) or nil,
			canRevive = dopp_wave and dopp_wave.lssDoppelgangerCanRevive or nil,
			appliedAttributes = dopp_wave and (dopp_wave.appliedAttributes or 0) or nil,
			abilityCount = dopp_wave and #dopp_wave.data.abilities or 0,
			behaviors = behaviors,
		}))
		allure.step("Verify ownership, deduplication, and sanitized behaviors", function()
			allure.check("Doppelganger spawned with summonedDoppelganger flag", dopp_wave ~= nil and dopp_wave.summonedDoppelganger == true)
			allure.check_eq("Doppelganger belongs to caster team 0", Player_GetTeam(dopp_wave.player), 0)
			allure.check_eq("Hero wave-clone copy enables ally revive", dopp_wave.lssDoppelgangerCanRevive, true)
			allure.check_eq("Cloning wave clone does not double-apply attributes", dopp_wave.appliedAttributes or 0, 0)
			allure.check_eq("Duplicate abilities collapsed to 2 unique entries", #dopp_wave.data.abilities, 2)
			allure.check_eq("First behavior is LssCompanionTactics", dopp_wave.behaviorList[1].name, "LssCompanionTactics")
			allure.check("Conflicting stock behaviors are stripped", not hasUnsafeBehavior)
			allure.check("ToggleAbilities auto-attached", doppHasToggle)
		end)
	end)

	allure.step("Verify doppelganger defensive heal, ally revive, and caster leash", function()
		dopp_wave.sgroup.squads[1].hp = 0.35
		w.host_sq.hp = 0.45
		cmd_log = {}
		local fired = Survive.Behavior.FireAbilities(dopp_wave, {})
		local healCmd = cmd_log[1]

		dopp_wave.sgroup.squads[1].hp = 0.95
		w.ally_sq.conscious = false
		world_time = world_time + 2.0
		cmd_log = {}
		tick(dopp_wave, {})
		local reviveClaim = dopp_wave.lssRevive and dopp_wave.lssRevive.gid or nil

		w.ally_sq.conscious = true
		dopp_wave.lssRevive = nil
		dopp_wave.sgroup.squads[1].pos = make_pos(45, 0)
		dopp_wave.sgroup.squads[1].activeCmd = SQUADSTATEID_Idle
		dopp_wave.sgroup.squads[1].moving = false
		w.clone1_sq.pos = make_pos(500, 0)
		w.clone2_sq.pos = make_pos(500, 0)
		ScoreBoard.controlMultiplierPoints = {}
		world_time = world_time + 2.0
		cmd_log = {}
		tick(dopp_wave, {})
		local leashCmd = cmd_log[1]

		allure.attach_json("Doppelganger combat, revive, and leash trace", harness.to_json({
			healFired = fired,
			healAbilityId = healCmd and healCmd.abilityId or nil,
			reviveClaimGid = reviveClaim,
			leashCommand = summarize_cmd(leashCmd),
		}))
		allure.step("Verify defensive heal, team-0 revive, and Sorcerer leash regroup", function()
			allure.check_eq("FireAbilities casts defensive heal at low HP", fired, true)
			allure.check_eq("Cast ability ID is Ally Heal (115)", healCmd and healCmd.abilityId, 115)
			allure.check_eq("Hero doppelganger claims downed team-0 ally", reviveClaim, w.ally_sq.id)
			allure.check_eq("Single leash move command issued", #cmd_log, 1)
			allure.check_eq("Leash command is move", leashCmd and leashCmd.cmd, "move")
			allure.check_eq("Leash move targets Sorcerer x=3", leashCmd and leashCmd.pos.x, 3)
		end)
	end)
end)

allure.case("nonhero_and_vehicle_doppelganger_guards", {
	name = "Non-hero and vehicle doppelgangers disable hero revive and pcall-guard engine calls",
	description = [[Cloning regular infantry or vehicles such as a Tankbusta or Chimera must never crash when optional localization or hero-only wargear/unconscious hooks are absent or throw errors.

This test verifies that:

1. non-hero infantry copies with nil localization strings spawn safely with hero-revive disabled;
2. vehicle copies wrap `EquipWargear` and `SetUnconscious` in protected calls so engine errors on vehicles never abort summoning.

**Technical terms:**

1. `locName` — optional localization key skipped safely when `nil`.
2. `pcall` — Lua protected call trapping errors thrown by vehicle `EquipWargear` and `SetUnconscious`.
3. `lssDoppelgangerCanRevive` — set to `false` for non-hero targets.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Doppelganger Summoning & Guards",
	story = "Non-hero and vehicle error-trapping guards",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()

	local tankbusta_sq = make_squad(30, p_enemy, make_pos(10, 0), 1.0, true, "sbps\\pvp\\race_ork\\tankbusta", false)
	Survive.assets.entities[tankbusta_sq.entities[1].id] = {
		player = p_enemy,
		data = {
			name = "Tankbusta",
			sbp = "sbps\\pvp\\race_ork\\tankbusta",
			locName = nil,
			behaviorList = { { name = "SearchAndDestroy" }, { name = "SelfPreservation" } },
			abilities = { { name = "Deff Ram", blueprint = "ability\\core\\race_ork\\survive\\deff_ram", requirements = {} } },
		},
	}

	allure.step("Summon doppelganger of non-hero Tankbusta with nil locName", function()
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], tankbusta_sq, false)
		local dopp_nonhero = spawned_units[1]
		allure.attach_json("Non-hero doppelganger summary", harness.to_json({
			spawnCount = #spawned_units,
			canRevive = dopp_nonhero and dopp_nonhero.lssDoppelgangerCanRevive,
			appliedAttributes = dopp_nonhero and (dopp_nonhero.appliedAttributes or 0) or nil,
			equipped = dopp_nonhero and dopp_nonhero.equippedWargearCalls or {},
		}))
		allure.step("Verify non-hero revive flag is disabled", function()
			allure.check("Non-hero doppelganger spawned", dopp_nonhero ~= nil)
			allure.check_eq("Non-hero doppelganger disables ally revive", dopp_nonhero.lssDoppelgangerCanRevive, false)
		end)
	end)

	allure.step("Summon doppelganger of Chimera vehicle whose EquipWargear/SetUnconscious throw", function()
		local chimera_sq = make_squad(31, p_enemy, make_pos(11, 0), 1.0, true, "sbps\\pvp\\race_imperial_guard\\chimera_survive", false)
		Survive.assets.entities[chimera_sq.entities[1].id] = {
			player = p_enemy,
			data = {
				name = "Chimera",
				sbp = "sbps\\pvp\\race_imperial_guard\\chimera_survive",
				locName = "Chimera",
				behaviorList = {},
				abilities = {},
			},
		}
		local orig_get_player_unit = Survive.Unit.GetPlayerUnit
		Survive.Unit.GetPlayerUnit = function(self, player, data)
			local u = orig_get_player_unit(self, player, data)
			if data.name == "Chimera" then
				u.errorOnEquip = true
				u.errorOnUnconscious = true
			end
			return u
		end
		spawned_units = {}
		local res = Survive_SummonDoppelganger(w.sorc_sq.entities[1], chimera_sq, true)
		Survive.Unit.GetPlayerUnit = orig_get_player_unit

		allure.attach_json("Vehicle pcall-guarded doppelganger result", harness.to_json({
			returnValue = res,
			spawnCount = #spawned_units,
			summonedDoppelganger = spawned_units[1] and spawned_units[1].summonedDoppelganger or nil,
		}))
		allure.step("Verify vehicle spawn completes cleanly under pcall", function()
			allure.check_eq("Summon returns false cleanly", res, false)
			allure.check_eq("Vehicle doppelganger completes spawn", #spawned_units, 1)
			allure.check_eq("Spawned unit marked as summonedDoppelganger", spawned_units[1].summonedDoppelganger, true)
		end)
	end)
end)

allure.case("doppelganger_fallback_nil_guards_and_enhanced_attributes", {
	name = "Doppelganger handles blueprint fallbacks, nil arguments, and enhanced non-clone scaling",
	description = [[Summoning a doppelganger must degrade safely on unregistered targets, missing blueprints, or nil caster/target arguments, while applying enhanced attribute scaling once to non-clone targets.

This test verifies that:

1. an unregistered squad resolves its blueprint via `Squad_GetBlueprintName` without fatal errors;
2. a unit with a `nil` blueprint safely aborts with zero spawns;
3. `Survive_SummonDoppelganger(nil, target)` returns `false` with zero spawns, and `Survive_SummonDoppelganger(caster, nil)` safely falls back to the caster without crashing;
4. setting `enhancedAttributes = true` on a non-clone squad invokes `ApplyAttributes` once (`appliedAttributes == 1`) and equips `nimbus`.

**Technical terms:**

1. `Squad_GetBlueprintName` — engine fallback queried when `Survive.assets.entities` lacks an entry for the target.
2. `enhancedAttributes` — boolean flag enabling attribute scaling and `nimbus` wargear on non-clone copies.
3. `appliedAttributes` — test spy counter tracking `Unit:ApplyAttributes` invocations.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Doppelganger Summoning & Guards",
	story = "Blueprint fallback, nil-argument guards, and enhanced non-clone scaling",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()

	allure.step("Verify unregistered squad blueprint fallback and nil sbp abort", function()
		local unreg_sq = make_squad(32, p_enemy, make_pos(12, 0), 1.0, true, "sbps\\pvp\\race_ork\\tankbusta", false)
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], unreg_sq, false)
		local unregSpawn = spawned_units[1]

		local broken_sq = make_squad(33, p_enemy, make_pos(13, 0), 1.0, true, "", false)
		Survive.assets.entities[broken_sq.entities[1].id] = {
			player = p_enemy,
			data = { name = nil, sbp = nil, behaviorList = {} },
		}
		spawned_units = {}
		local brokenRes = Survive_SummonDoppelganger(w.sorc_sq.entities[1], broken_sq, false)
		local brokenCount = #spawned_units

		allure.attach_json("Fallback and nil-sbp results", harness.to_json({
			unregBlueprint = unregSpawn and unregSpawn.data.blueprintString or nil,
			brokenReturn = brokenRes,
			brokenSpawnCount = brokenCount,
		}))
		allure.step("Verify fallback spawn and nil-blueprint abort", function()
			allure.check("Unregistered entity resolves blueprint via Squad_GetBlueprintName",
				unregSpawn ~= nil and unregSpawn.data.blueprintString == "sbps\\pvp\\race_ork\\tankbusta")
			allure.check_eq("Nil sbp unit aborts returning false", brokenRes, false)
			allure.check_eq("Nil sbp unit produces zero spawns", brokenCount, 0)
		end)
	end)

	allure.step("Verify nil-caster and nil-target argument guards", function()
		spawned_units = {}
		local nilCasterRes = Survive_SummonDoppelganger(nil, w.clone1_sq, false)
		local nilCasterCount = #spawned_units

		spawned_units = {}
		local nilTargetNoSbpRes = Survive_SummonDoppelganger(w.sorc_sq.entities[1], nil, false)
		local nilTargetNoSbpCount = #spawned_units

		local fallback_sq = make_squad(35, p_ai1, make_pos(4, 0), 1.0, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)
		Survive.assets.entities[fallback_sq.entities[1].id] = {
			player = p_ai1,
			sgroup = make_sgroup("fallback_sorc", fallback_sq),
			data = {
				name = "Chaos Sorcerer",
				sbp = "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero",
				behaviorList = {},
				abilities = {},
			},
			RegisterMinion = w.sorc_u.RegisterMinion,
			IncrementSimVariable = Survive.Unit.IncrementSimVariable,
		}
		spawned_units = {}
		local nilTargetRes = Survive_SummonDoppelganger(fallback_sq.entities[1], nil, false)
		local nilTargetCount = #spawned_units
		local nilTargetBp = spawned_units[1] and spawned_units[1].data.blueprintString or nil

		allure.attach_json("Nil-argument guard results", harness.to_json({
			nilCasterReturn = nilCasterRes,
			nilCasterSpawns = nilCasterCount,
			nilTargetNoSbpReturn = nilTargetNoSbpRes,
			nilTargetNoSbpSpawns = nilTargetNoSbpCount,
			nilTargetReturn = nilTargetRes,
			nilTargetSpawns = nilTargetCount,
			nilTargetFallbackBlueprint = nilTargetBp,
		}))
		allure.step("Verify nil-argument safety invariants", function()
			allure.check_eq("Survive_SummonDoppelganger(nil, target) returns false", nilCasterRes, false)
			allure.check_eq("Survive_SummonDoppelganger(nil, target) spawns 0 units", nilCasterCount, 0)
			allure.check_eq("Survive_SummonDoppelganger(caster, nil) without sbp aborts safely", nilTargetNoSbpRes, false)
			allure.check_eq("Survive_SummonDoppelganger(caster, nil) without sbp spawns 0 units", nilTargetNoSbpCount, 0)
			allure.check_eq("Survive_SummonDoppelganger(caster, nil) returns false cleanly", nilTargetRes, false)
			allure.check_eq("Survive_SummonDoppelganger(caster, nil) falls back to caster once", nilTargetCount, 1)
			allure.check_eq("Self-fallback uses caster blueprint", nilTargetBp, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero")
		end)
	end)

	allure.step("Verify enhancedAttributes = true applies attributes once on non-clone squad", function()
		local tankbusta_sq = make_squad(34, p_enemy, make_pos(14, 0), 1.0, true, "sbps\\pvp\\race_ork\\tankbusta", false)
		Survive.assets.entities[tankbusta_sq.entities[1].id] = {
			player = p_enemy,
			data = {
				name = "Tankbusta",
				sbp = "sbps\\pvp\\race_ork\\tankbusta",
				behaviorList = {},
				abilities = {},
			},
		}
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], tankbusta_sq, true)
		local dopp_enh = spawned_units[1]
		allure.attach_json("Non-clone enhancedAttributes summary", harness.to_json({
			spawnCount = #spawned_units,
			appliedAttributes = dopp_enh and (dopp_enh.appliedAttributes or 0) or nil,
			equipped = dopp_enh and dopp_enh.equippedWargearCalls or {},
		}))
		allure.step("Verify single ApplyAttributes invocation and nimbus wargear", function()
			allure.check("Non-clone enhanced doppelganger spawned", dopp_enh ~= nil)
			allure.check_eq("Non-clone enhancedAttributes applies attributes once", dopp_enh.appliedAttributes or 0, 1)
			allure.check_eq("Enhanced copy equips nimbus wargear", count_equipped_item(dopp_enh.equippedWargearCalls, "accessories\\nimbus"), 1)
		end)
	end)
end)

allure.case("doppelganger_anti_loop_and_target_scoring", {
	name = "Doppelganger blocks recursive Chaos Sorcerer cloning and scores strongest eligible target",
	description = [[A summoned Chaos Sorcerer doppelganger must never clone another Chaos Sorcerer to prevent infinite clone loops, while doppelganger target selection skips ineligible units without stopping early and prefers heroes, vehicles, and high-value infantry according to upgrade tier.

This test verifies that:

1. a summoned doppelganger refuses to clone `chaos_sorcerer_hero` both in `Survive_SummonDoppelganger` and in `FireAbilities`;
2. standard `GetDoppelgangerTarget(advanced = false)` skips `superheavy`, `cannot_copy`, `hero`, and `vehicle` entries instead of breaking early, picking the strongest eligible infantry;
3. enhanced `GetDoppelgangerTarget(advanced = true)` prioritizes Wave 16/20 hero clones over vehicles and vehicles over infantry, while still rejecting `superheavy` and `cannot_copy`.

**Technical terms:**

1. `summonedDoppelganger` — runtime flag marking a unit as a player-summoned clone subject to anti-loop restrictions.
2. `GetDoppelgangerTarget` — SCAR targeting function scoring nearby enemies by `advanced` flag, `unit_type`, points, and health.
3. `cannot_copy` — entity unit-type marker excluding bosses from cloning.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Target Scoring & Variant Selection",
	story = "Anti-infinite-loop protection and strongest-target scoring",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()
	local sorc_dopp_u = {
		player = p_ai1,
		summonedDoppelganger = true,
		sgroup = make_sgroup("sorc_dopp", make_squad(34, p_ai1, make_pos(4, 0), 1.0, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)),
		behavior = { stateWaitTime = 0 },
		data = {
			name = "Chaos Sorcerer Doppelganger",
			abilities = {
				{
					name = "Summon Doppelganger",
					blueprint = "ability\\core\\race_chaos\\survive\\summon_doppelganger",
					target = { name = "GetDoppelgangerTarget", distance = 25, advanced = true },
					requirements = {},
				},
			},
		},
	}
	Survive.assets.entities[sorc_dopp_u.sgroup.squads[1].entities[1].id] = sorc_dopp_u
	local enemy_sorc_sq = make_squad(35, p_enemy, make_pos(8, 0), 1.0, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)
	local tankbusta_sq = make_squad(36, p_enemy, make_pos(10, 0), 1.0, true, "sbps\\pvp\\race_ork\\tankbusta", false)
	local unreg_sq = make_squad(37, p_enemy, make_pos(12, 0), 1.0, true, "sbps\\pvp\\race_ork\\tankbusta", false)

	allure.step("Verify anti-loop block in Survive_SummonDoppelganger, GetDoppelgangerTarget, and FireAbilities", function()
		spawned_units = {}
		local directRes = Survive_SummonDoppelganger(sorc_dopp_u.sgroup.squads[1].entities[1], enemy_sorc_sq, true)
		local directCount = #spawned_units

		world_nearby_override = make_sgroup("hero_then_nonhero", nil)
		world_nearby_override.squads = { enemy_sorc_sq, tankbusta_sq }
		local picked_non_adv = Survive.Targeting.GetDoppelgangerTarget(w.sorc_u, { distance = 30, advanced = false })

		world_nearby_override = make_sgroup("mixed_nearby", nil)
		world_nearby_override.squads = { enemy_sorc_sq, unreg_sq }
		local picked_for_dopp = Survive.Targeting.GetDoppelgangerTarget(sorc_dopp_u, { distance = 30, advanced = true })

		local orig_get_dopp_tgt = Survive.Targeting.GetDoppelgangerTarget
		Survive.Targeting.GetDoppelgangerTarget = function(_, _) return enemy_sorc_sq end
		cmd_log = {}
		local fireRes = Survive.Behavior.FireAbilities(sorc_dopp_u, {})
		Survive.Targeting.GetDoppelgangerTarget = orig_get_dopp_tgt
		world_nearby_override = nil

		allure.attach_json("Anti-loop target and cast checks", harness.to_json({
			directSummonBlocked = (directRes == false and directCount == 0),
			nonAdvPickedId = picked_non_adv and picked_non_adv.id or nil,
			doppPickedId = picked_for_dopp and picked_for_dopp.id or nil,
			fireAbilitiesBlocked = (fireRes == false and #cmd_log == 0),
		}))
		allure.step("Verify anti-loop safeguards hold across all three layers", function()
			allure.check("Summoned doppelganger refuses to clone chaos_sorcerer_hero", directRes == false and directCount == 0)
			allure.check_eq("Standard targeting skips leading hero and selects Tankbusta", picked_non_adv, tankbusta_sq)
			allure.check_eq("Doppelganger targeting skips chaos_sorcerer_hero and selects unregistered target", picked_for_dopp, unreg_sq)
			allure.check("FireAbilities blocks cast when target resolves to chaos_sorcerer_hero", fireRes == false and #cmd_log == 0)
		end)
	end)

	allure.step("Verify unit-type filtering and strongest-target scoring", function()
		local superheavy_sq = make_squad(40, p_enemy, make_pos(9, 0), 1.0, true, "sbps\\pvp\\race_imperial_guard\\baneblade", false, { "superheavy", "vehicle" }, 5000)
		local immune_sq = make_squad(41, p_enemy, make_pos(10, 0), 1.0, true, "sbps\\pvp\\race_ork\\immune_boss", false, { "cannot_copy" }, 3000)
		local veh_sq = make_squad(42, p_enemy, make_pos(11, 0), 1.0, true, "sbps\\pvp\\race_marine\\dreadnought", false, { "vehicle" }, 2500)
		local low_inf_sq = make_squad(43, p_enemy, make_pos(12, 0), 0.8, true, "sbps\\pvp\\race_ork\\slugga", false, { "infantry" }, 300)
		local elite_inf_sq = make_squad(44, p_enemy, make_pos(13, 0), 0.9, true, "sbps\\pvp\\race_marine\\terminator", false, { "heavy_infantry" }, 900)
		Survive.assets.entities[elite_inf_sq.entities[1].id] = { player = p_enemy, data = { points = 40 } }

		world_nearby_override = make_sgroup("filter_std", nil)
		world_nearby_override.squads = { superheavy_sq, immune_sq, w.clone1_sq, veh_sq, low_inf_sq, elite_inf_sq }
		local stdPick = Survive.Targeting.GetDoppelgangerTarget(w.sorc_u, { distance = 30, advanced = false })
		local advHeroPick = Survive.Targeting.GetDoppelgangerTarget(w.sorc_u, { distance = 30, advanced = true })

		world_nearby_override.squads = { superheavy_sq, immune_sq, low_inf_sq, veh_sq }
		local advVehPick = Survive.Targeting.GetDoppelgangerTarget(w.sorc_u, { distance = 30, advanced = true })

		world_nearby_override.squads = { superheavy_sq, immune_sq }
		local onlyImmunePick = Survive.Targeting.GetDoppelgangerTarget(w.sorc_u, { distance = 30, advanced = true })
		world_nearby_override = nil

		allure.attach_json("Target scoring selections", harness.to_json({
			standardPickId = stdPick and stdPick.id or nil,
			advancedHeroPickId = advHeroPick and advHeroPick.id or nil,
			advancedVehiclePickId = advVehPick and advVehPick.id or nil,
			onlyImmunePick = onlyImmunePick,
		}))
		allure.step("Verify scoring hierarchy and exclusions", function()
			allure.check_eq("Standard mode picks strongest legal infantry", stdPick, elite_inf_sq)
			allure.check_eq("Advanced mode prioritizes Wave 16/20 hero clone", advHeroPick, w.clone1_sq)
			allure.check_eq("Advanced mode picks vehicle over infantry when no hero present", advVehPick, veh_sq)
			allure.check_eq("Superheavy and cannot_copy units are rejected", onlyImmunePick, false)
		end)
	end)
end)

allure.case("sorcerer_simvar_and_champion_doppelganger_variants", {
	name = "LSS Sorcerer and LSSFS Chaos Champion select doppelganger variants by simvar state",
	description = [[Chaos Sorcerer and Final Stand Chaos Champion must retain distinct doppelganger combat behaviors and switch between standard, enhanced, and Chaos-god doppelganger spells based on active wargear and Favor stack simulation variables.

This test verifies that:

1. `SetBehaviors` preserves both plain `CombatAbilities` and `CombatAbilities[Doppelganger]` while stripping `ReviveUnconscious`;
2. LSS Sorcerer switches from base `summon_doppelganger` to `summon_doppelganger_advanced` when `armor_enhancer == 1`, and suppresses both when `narcissist == 1`;
3. LSSFS Chaos Champion `undiv_summon_doppelganger` selects base (<3 stacks), Khorne (>=3), Slaanesh (>=3), or Tzeentch advanced (>=3) variants accurately.

**Technical terms:**

1. `armor_enhancer` / `narcissist` — entity simvars gating LSS standard vs enhanced doppelganger casting.
2. `ls_csm_khorne_stack` / `ls_csm_slaanesh_stack` / `ls_csm_tzeentch_stack` — Chaos Champion Favor counters gating `undiv_summon_doppelganger` variants.
3. `CombatAbilities[Doppelganger]` — dedicated behavior block preserving separate doppelganger evaluation.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Target Scoring & Variant Selection",
	story = "Simvar-gated doppelganger variants across LSS Sorcerer and LSSFS Champion",
	layer = "integration",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()
	local veh_sq = make_squad(42, p_enemy, make_pos(11, 0), 1.0, true, "sbps\\pvp\\race_marine\\dreadnought", false, { "vehicle" }, 2500)
	local elite_inf_sq = make_squad(44, p_enemy, make_pos(13, 0), 0.9, true, "sbps\\pvp\\race_marine\\terminator", false, { "heavy_infantry" }, 900)
	Survive.assets.entities[elite_inf_sq.entities[1].id] = { player = p_enemy, data = { points = 40 } }

	local sorc_lss_sq = make_squad(45, p_ai1, make_pos(2, 2), 1.0, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)
	local sorc_lss_u = {
		player = p_ai1,
		lssIsCompanion = true,
		sgroup = make_sgroup("sorc_lss", sorc_lss_sq),
		data = { name = "LSS Sorcerer", abilities = {} },
		behavior = { stateWaitTime = 0 },
		AddBehavior = Survive.Unit.AddBehavior,
	}
	sorc_lss_u.sgroup.equipped = {
		"wargear\\wargear\\core\\race_chaos\\armor\\survive\\sorcerer_damage_boost",
		"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\doppelganger_enhanced",
	}

	allure.step("Verify SetBehaviors preserves distinct CombatAbilities blocks", function()
		Survive.Unit.SetBehaviors(sorc_lss_u, {
			{ name = "SearchAndDestroy" },
			{ name = "CombatAbilities" },
			{ name = "CombatAbilities", abilityBehavior = "Doppelganger" },
			{ name = "ReviveUnconscious" },
		})
		local sawPlainCombat, sawDoppCombat, sawRevive = false, false, false
		for _, b in ipairs(sorc_lss_u.behaviorList) do
			if b.name == "CombatAbilities" and b.abilityBehavior == nil then sawPlainCombat = true end
			if b.name == "CombatAbilities" and b.abilityBehavior == "Doppelganger" then sawDoppCombat = true end
			if b.name == "ReviveUnconscious" then sawRevive = true end
		end
		allure.attach_json("LSS Sorcerer behavior stack", harness.to_json({
			sawPlainCombat = sawPlainCombat,
			sawDoppCombat = sawDoppCombat,
			sawRevive = sawRevive,
		}))
		allure.step("Verify preserved CombatAbilities entries and stripped ReviveUnconscious", function()
			allure.check("Plain CombatAbilities preserved", sawPlainCombat)
			allure.check("CombatAbilities[Doppelganger] preserved", sawDoppCombat)
			allure.check("ReviveUnconscious stripped", not sawRevive)
		end)
	end)

	allure.step("Verify LSS Sorcerer simvar gating (armor_enhancer and narcissist)", function()
		Survive.Unit.AddWargearData(sorc_lss_u)
		world_nearby_override = make_sgroup("simvar_pool", nil)
		world_nearby_override.squads = { veh_sq, elite_inf_sq, w.clone1_sq }

		sorc_lss_sq.entities[1].simVars = { armor_enhancer = 0, narcissist = 0 }
		cmd_log = {}
		local baseRes = Survive.Behavior.FireAbilities(sorc_lss_u, { abilityBehavior = "Doppelganger" })
		local baseCmd = cmd_log[1]

		sorc_lss_sq.entities[1].simVars = { armor_enhancer = 1, narcissist = 0 }
		cmd_log = {}
		local advRes = Survive.Behavior.FireAbilities(sorc_lss_u, { abilityBehavior = "Doppelganger" })
		local advCmd = cmd_log[1]

		sorc_lss_sq.entities[1].simVars = { armor_enhancer = 1, narcissist = 1 }
		cmd_log = {}
		local narcRes = Survive.Behavior.FireAbilities(sorc_lss_u, { abilityBehavior = "Doppelganger" })
		local narcCount = #cmd_log

		allure.attach_json("LSS Sorcerer simvar cast matrix", harness.to_json({
			baseAbilityId = baseCmd and baseCmd.abilityId or nil,
			baseTargetId = baseCmd and baseCmd.target.id or nil,
			advAbilityId = advCmd and advCmd.abilityId or nil,
			advTargetId = advCmd and advCmd.target.id or nil,
			narcissistBlocked = (narcRes == false and narcCount == 0),
		}))
		allure.step("Verify standard, enhanced, and narcissist-suppressed casts", function()
			allure.check_eq("armor_enhancer=0 fires base doppelganger", baseRes, true)
			allure.check_eq("armor_enhancer=0 uses ability 120", baseCmd and baseCmd.abilityId, 120)
			allure.check_eq("armor_enhancer=0 targets elite infantry", baseCmd and baseCmd.target, elite_inf_sq)
			allure.check_eq("armor_enhancer=1 fires enhanced doppelganger", advRes, true)
			allure.check_eq("armor_enhancer=1 uses ability 123", advCmd and advCmd.abilityId, 123)
			allure.check_eq("armor_enhancer=1 targets Wave 16/20 clone", advCmd and advCmd.target, w.clone1_sq)
			allure.check("narcissist=1 suppresses both standard and enhanced casts", narcRes == false and narcCount == 0)
		end)
	end)

	allure.step("Verify LSSFS Chaos Champion undiv_summon_doppelganger Favor stack selection", function()
		local champ_sq = make_squad(46, p_ai1, make_pos(4, 2), 1.0, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)
		local champ_u = {
			player = p_ai1,
			lssIsCompanion = true,
			sgroup = make_sgroup("champ_fs", champ_sq),
			data = { name = "FS Champion", abilities = {} },
			behavior = { stateWaitTime = 0 },
			AddBehavior = Survive.Unit.AddBehavior,
		}
		champ_u.sgroup.equipped = {
			"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\champion\\undiv_summon_doppelganger",
		}
		Survive.Unit.AddWargearData(champ_u)

		champ_sq.entities[1].simVars = { ls_csm_tzeentch_stack = 0, ls_csm_khorne_stack = 0, ls_csm_slaanesh_stack = 0 }
		cmd_log = {}
		local baseOk = Survive.Behavior.FireAbilities(champ_u, {})
		local baseCmd = cmd_log[1]

		champ_sq.entities[1].simVars = { ls_csm_tzeentch_stack = 0, ls_csm_khorne_stack = 3, ls_csm_slaanesh_stack = 0 }
		cmd_log = {}
		local khorneOk = Survive.Behavior.FireAbilities(champ_u, {})
		local khorneCmd = cmd_log[1]

		champ_sq.entities[1].simVars = { ls_csm_tzeentch_stack = 0, ls_csm_khorne_stack = 0, ls_csm_slaanesh_stack = 3 }
		cmd_log = {}
		local slaaneshOk = Survive.Behavior.FireAbilities(champ_u, {})
		local slaaneshCmd = cmd_log[1]

		champ_sq.entities[1].simVars = { ls_csm_tzeentch_stack = 3, ls_csm_khorne_stack = 0, ls_csm_slaanesh_stack = 0 }
		cmd_log = {}
		local tzeentchOk = Survive.Behavior.FireAbilities(champ_u, {})
		local tzeentchCmd = cmd_log[1]

		world_nearby_override = nil

		allure.attach_json("LSSFS Champion Favor stack cast matrix", harness.to_json({
			baseId = baseCmd and baseCmd.abilityId or nil,
			khorneId = khorneCmd and khorneCmd.abilityId or nil,
			slaaneshId = slaaneshCmd and slaaneshCmd.abilityId or nil,
			tzeentchId = tzeentchCmd and tzeentchCmd.abilityId or nil,
		}))
		allure.step("Verify Favor-gated ability IDs and targets", function()
			allure.check("Stacks < 3 cast base 120 on elite infantry", baseOk and baseCmd.abilityId == 120 and baseCmd.target == elite_inf_sq)
			allure.check("Khorne >= 3 casts 125 on elite infantry", khorneOk and khorneCmd.abilityId == 125 and khorneCmd.target == elite_inf_sq)
			allure.check("Slaanesh >= 3 casts 126 on elite infantry", slaaneshOk and slaaneshCmd.abilityId == 126 and slaaneshCmd.target == elite_inf_sq)
			allure.check("Tzeentch >= 3 casts 124 on Wave 16/20 clone", tzeentchOk and tzeentchCmd.abilityId == 124 and tzeentchCmd.target == w.clone1_sq)
		end)
	end)
end)

allure.case("cloned_nightbringer_timeout_wargear", {
	name = "Cloned Nightbringer always enforces 90-second timeout wargear across all casters",
	description = [[Cloning a Necron Nightbringer—whether by the host, an AI companion, or an enemy wave clone, and whether registered or spawned raw—must always equip exactly one 90-second timeout wargear item while ordinary clones retain their normal lifetime.

This test verifies that:

1. all four caster/target combinations attach the Nightbringer copy tab to the actual caster and equip exactly one `nightbringer_timeout`;
2. cloning an ordinary non-Nightbringer unit does not equip `nightbringer_timeout`.

**Technical terms:**

1. `nightbringer_timeout` — wargear item enforcing a 90-second maximum lifetime on cloned Nightbringers.
2. `UI_AddMinionTab` — native UI helper binding the cloned squad's unit tab to its caster.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Doppelganger Summoning & Guards",
	story = "Cloned Nightbringer 90-second timeout enforcement",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()
	local nightbringer = "sbps\\core\\race_necron\\survive\\necron_nightbringer"
	local timeout = "wargear\\wargear\\core\\nightbringer_timeout"
	local summary = {}

	allure.step("Clone registered and unregistered Nightbringers across host, AI, and wave casters", function()
		local cases = {
			{ p_host, p_enemy, false },
			{ p_ai1, p_enemy, true },
			{ p_enemy, p_host, false, 16 },
			{ p_enemy, p_ai1, true, 20 },
		}
		for i, row in ipairs(cases) do
			local issuer = make_squad(160 + i, row[1], make_pos(1, 4), 1, true, w.sorc_sq.bp, true)
			local caster = {
				player = row[1],
				sgroup = make_sgroup("caster", issuer),
				data = { name = "Chaos Sorcerer" },
				doppelganger = row[4] ~= nil,
				RegisterMinion = w.sorc_u.RegisterMinion,
				IncrementSimVariable = w.sorc_u.IncrementSimVariable,
			}
			Survive.assets.entities[issuer.entities[1].id] = caster
			local target = make_squad(170 + i, row[2], make_pos(9, 4), 1, true, nightbringer, true)
			if row[3] then
				Survive.assets.entities[target.entities[1].id] = {
					player = row[2],
					data = { name = "Nightbringer", sbp = nightbringer, wargear = { timeout } },
				}
			end
			spawned_units = {}
			Survive_SummonDoppelganger(issuer.entities[1], target, true)
			local copy = spawned_units[1]
			local timeoutCount = count_equipped_item(copy.equippedWargearCalls, "nightbringer_timeout")
			table.insert(summary, {
				caseIndex = i,
				playerId = row[1].id,
				registeredTarget = row[3],
				timeoutCount = timeoutCount,
				tabMatchesIssuer = (minionTabs[copy.sgroup.squads[1]] == issuer),
			})
			allure.step("Verify Nightbringer timeout and tab owner for caster case #" .. tostring(i), function()
				allure.check("Copy spawned with caster ownership", #spawned_units == 1 and copy.player == row[1] and copy.lssOwnerUnit == caster)
				allure.check("Minion tab attached to actual caster", minionTabs[copy.sgroup.squads[1]] == issuer)
				allure.check_eq("Exactly one nightbringer_timeout equipped", timeoutCount, 1)
			end)
		end

		local tankbusta_sq = make_squad(180, p_enemy, make_pos(10, 0), 1.0, true, "sbps\\pvp\\race_ork\\tankbusta", false)
		Survive.assets.entities[tankbusta_sq.entities[1].id] = {
			player = p_enemy,
			data = { name = "Tankbusta", sbp = "sbps\\pvp\\race_ork\\tankbusta", behaviorList = {}, abilities = {} },
		}
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], tankbusta_sq, false)
		local ordinaryTimeoutCount = count_equipped_item(spawned_units[1].equippedWargearCalls, "nightbringer_timeout")
		allure.attach_json("Nightbringer vs ordinary timeout equip counts", harness.to_json({
			nightbringerCases = summary,
			ordinaryTimeoutCount = ordinaryTimeoutCount,
		}))
		allure.step("Verify ordinary non-Nightbringer copy skips timeout wargear", function()
			allure.check_eq("Ordinary copy equips zero nightbringer_timeout items", ordinaryTimeoutCount, 0)
		end)
	end)
end)

allure.case("doppelganger_lss_vs_lssfs_wargear_parity", {
	name = "Doppelganger equips LSS Chaos decorators or LSSFS doppleganger wargear by active mode",
	description = [[Standalone LSS and Final Stand LSSFS equip different balance decorators on summoned doppelgangers.

This test verifies that:

1. standalone LSS equips Chaos damage decorators (`decorator_anti_infantry_ranged_2` for Terminator Hero and `decorator_anti_everything_melee` for Chaos Lord) without equipping Final Stand `accessories\doppleganger`;
2. LSSFS mode equips `accessories\doppleganger` and skips standalone LSS decorator swaps.

**Technical terms:**

1. `LssFsMissionOverlayInstalled` — runtime flag distinguishing Final Stand overlay mode from standalone LSS mode.
2. `decorator_anti_infantry_ranged_2` / `decorator_anti_everything_melee` — standalone LSS Chaos balance decorators mapped by doppelganger name.
3. `accessories\doppleganger` — Final Stand-specific doppelganger wargear item.]],
	epic = "AI Companion & Clone Tactics",
	feature = "Target Scoring & Variant Selection",
	story = "LSS vs LSSFS doppelganger wargear mode parity",
	layer = "integration",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	local w = reset_world()
	local term_sq = make_squad(62, p_enemy, make_pos(11, 4), 1.0, true, "sbps\\pvp\\race_marine\\survive\\force_commander_hero", true)
	Survive.assets.entities[term_sq.entities[1].id] = {
		player = p_enemy,
		data = {
			name = "Terminator Hero",
			sbp = "sbps\\pvp\\race_marine\\survive\\force_commander_hero",
			behaviorList = {},
			abilities = {},
		},
	}
	local lord_sq = make_squad(63, p_enemy, make_pos(12, 4), 1.0, true, "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero", true)
	Survive.assets.entities[lord_sq.entities[1].id] = {
		player = p_enemy,
		data = {
			name = "Chaos Lord",
			sbp = "sbps\\pvp\\race_chaos\\survive\\chaos_sorcerer_hero",
			behaviorList = {},
			abilities = {},
		},
	}

	allure.step("Verify standalone LSS equips Chaos decorators without FS accessories\\doppleganger", function()
		_G.LssFsMissionOverlayInstalled = nil
		_G.LssFsMissionRuntimeInstalled = nil
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], term_sq, true)
		local lssTermCalls = spawned_units[1].equippedWargearCalls

		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], lord_sq, true)
		local lssLordCalls = spawned_units[1].equippedWargearCalls

		allure.attach_json("Standalone LSS doppelganger equipped wargear", harness.to_json({
			terminator = lssTermCalls,
			chaosLord = lssLordCalls,
		}))
		allure.step("Verify LSS decorator mapping", function()
			allure.check_eq("Standalone LSS excludes FS accessories\\doppleganger", count_equipped_item(lssTermCalls, "accessories\\doppleganger"), 0)
			allure.check_eq("Terminator Hero copy equips decorator_anti_infantry_ranged_2", count_equipped_item(lssTermCalls, "decorator_anti_infantry_ranged_2"), 1)
			allure.check_eq("Chaos Lord copy equips decorator_anti_everything_melee", count_equipped_item(lssLordCalls, "decorator_anti_everything_melee"), 1)
		end)
	end)

	allure.step("Verify LSSFS equips accessories\\doppleganger without LSS decorators", function()
		_G.LssFsMissionOverlayInstalled = true
		spawned_units = {}
		Survive_SummonDoppelganger(w.sorc_sq.entities[1], term_sq, true)
		local fsTermCalls = spawned_units[1].equippedWargearCalls
		_G.LssFsMissionOverlayInstalled = nil

		allure.attach_json("LSSFS doppelganger equipped wargear", harness.to_json({
			terminator = fsTermCalls,
		}))
		allure.step("Verify LSSFS wargear parity", function()
			allure.check_eq("LSSFS equips accessories\\doppleganger", count_equipped_item(fsTermCalls, "accessories\\doppleganger"), 1)
			allure.check_eq("LSSFS skips LSS-only decorator swaps", count_equipped_item(fsTermCalls, "decorator_"), 0)
		end)
	end)
end)

print("doppelganger_and_clones_lua_test: ALL PASSED")
