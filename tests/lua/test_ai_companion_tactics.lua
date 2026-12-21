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

local tactics_path = root_dir .. "/assets/shared/scar/ai_companion_tactics.scar"

harness.init_scar_constants()
harness.install_scartype()

local world_time = 10.0
local cmd_log = {}
local nativeAbilityRoute
local valid_abilities = {
	["ability\\core\\race_marine\\cpr"] = 100,
	["ability\\core\\race_marine\\survive\\intimidating_shout"] = 101,
	["ability\\core\\race_tyranid\\stun_smash"] = 102,
	["ability\\core\\race_chaos\\survive\\consume_narcissist"] = 103,
	["ability\\core\\race_chaos\\survive\\chaos_fissures_scar"] = 104,
	["ability\\core\\race_imperial_guard\\survive\\solid_slug"] = 105,
	["ability\\core\\race_imperial_guard\\survive\\clearout"] = 106,
	["ability\\core\\race_imperial_guard\\survive\\increase_damage_single_target"] = 107,
	["ability\\core\\race_tau\\survive\\overdrive"] = 108,
	["ability\\core\\race_tau\\survive\\stasis_field"] = 109,
	["ability\\core\\race_eldar\\survive\\confuse_mass"] = 110,
	["ability\\core\\race_necron\\survive\\nec_area_siphon_heal"] = 111,
	["ability\\core\\race_marine\\survive\\iron_halo"] = 112,
	["ability\\core\\race_marine\\survive\\storm_shield"] = 113,
	["ability\\core\\race_marine\\jump"] = 114,
	["ability\\core\\race_marine\\heal_short_range"] = 115,
	["ability\\core\\race_ork\\survive\\build_looted_tank"] = 116,
	["ability\\core\\race_eldar\\group_teleport"] = 117,
	["ability\\core\\race_eldar\\holofield"] = 118,
	["ability\\core\\race_tau\\survive\\drone_shield"] = 119,
	["ability\\core\\race_imperial_guard\\survive\\retreat_to_location"] = 120,
	["ability\\core\\race_marine\\frag_grenade"] = 121,
	["ability\\core\\race_marine\\orbital_bombardment"] = 122,
	["ability\\core\\race_ork\\rokks"] = 123,
	["ability\\core\\race_eldar\\eldritch_storm"] = 124,
	["ability\\core\\race_ork\\earthquake"] = 125,
	["ability\\core\\race_eldar\\new\\general\\empower_weapon"] = 126,
	["ability\\core\\race_necron\\survive\\nec_melee_aoe_smash"] = 127,
	["ability\\core\\race_necron\\survive\\nec_necrotic_wall"] = 128,
	["ability\\core\\race_necron\\survive\\nec_phase_shifter"] = 129,
	["ability\\core\\race_eldar\\new\\farseer\\teleport_farseer"] = 201,
	["ability\\core\\race_eldar\\new\\spiritseer\\teleport_spiritseer"] = 202,
	["ability\\core\\race_eldar\\new\\warlock\\teleport_warlock"] = 203,
	["ability\\core\\race_eldar\\new\\general\\group_teleport"] = 204,
	["ability\\core\\race_eldar\\new\\general\\eld_immobilize_target_haywiregrenade"] = 205,
	["ability\\core\\race_eldar\\new\\spiritseer\\energy_transfer"] = 206,
	["ability\\core\\race_ork\\survive\\big_kaboom"] = 207,
	["ability\\core\\race_ork\\big_kaboom"] = 208,
	["ability\\core\\race_ork\\survive\\repair"] = 209,
	["ability\\core\\race_ork\\survive\\mad_teleport"] = 210,
	["ability\\core\\race_eldar\\invulnerability_single_target"] = 211,
	["ability\\core\\race_marine\\taunt_target"] = 212,
	["ability\\core\\race_tau\\survive\\stealth"] = 213,
	["ability\\core\\race_marine\\survive\\drop_pod_dreadnought"] = 214,
	["ability\\core\\race_marine\\survive\\drop_pod_dreadnought_mortis"] = 215,
	["ability\\core\\race_eldar\\survive\\summon_wraithlord_melee"] = 216,
	["ability\\core\\race_eldar\\survive\\summon_wraithlord_ranged"] = 217,
	["ability\\core\\race_chaos\\survive\\raptors\\jump_player"] = 218,
	["ability\\core\\race_ork\\teleport"] = 219,
	["ability\\core\\race_tau\\survive\\jump"] = 220,
	["ability\\core\\race_tau\\survive\\jump_cheap"] = 221,
	["ability\\core\\race_tau\\survive\\jump_light"] = 222,
	["ability\\core\\race_tau\\survive\\jump_heavy"] = 223,
}

local make_pos = harness.make_pos
harness.install_basic_world(function() return world_time end)

local p_host = { _scartype = ST_PLAYER, id = 1, team = 0, human = true }
local p_ai1 = { _scartype = ST_PLAYER, id = 2, team = 0, human = false }
local p_ai2 = { _scartype = ST_PLAYER, id = 3, team = 0, human = false }
local p_ally_npc = { _scartype = ST_PLAYER, id = 4, team = 0, human = false }
local p_enemy = { _scartype = ST_PLAYER, id = 5, team = 1, human = false }
local world_players = { p_host, p_ai1, p_ai2, p_ally_npc, p_enemy }

function _G.World_GetPlayerAt(i) return world_players[i] end
function _G.Misc_IsHumanPlayer(p) return p ~= nil and p.human == true end
function _G.Player_GetTeam(p) return p ~= nil and p.team or 0 end
function _G.Player_GetID(p) return p ~= nil and p.id or -1 end
function _G.Util_GetAbilityID(bp)
	local id = valid_abilities[bp]
	if id == nil then error("missing ability: " .. tostring(bp)) end
	return id
end
function _G.Misc_GetAbilityEnergyCost(id, sq)
	return sq.costs and sq.costs[id] or (id == 117 and 20 or 10)
end

local function make_squad(id, player, pos, hp, conscious)
	return {
		_scartype = ST_SQUAD,
		id = id,
		player = player,
		pos = pos or make_pos(0, 0),
		hp = hp or 1.0,
		conscious = (conscious ~= false),
		activeCmd = SQUADSTATEID_Idle,
		moving = false,
		attacking = false,
		underAttack = false,
	}
end

local function make_sgroup(name, sq)
	local sg = { _scartype = ST_SGROUP, name = name, squads = {} }
	if sq ~= nil then sg.squads[1] = sq end
	return sg
end

local function make_vp(name, pos, owner)
	return { _scartype = ST_EGROUP, name = name, pos = pos, owner = owner }
end
function _G.EGroup_CountSpawned(vp) return vp.spawned == false and 0 or 1 end

function _G.Util_GetPlayerOwner(obj)
	if type(obj) == "table" and obj._scartype == ST_EGROUP then return obj.owner end
	if type(obj) == "table" and obj._scartype == ST_SQUAD then return obj.player end
	if type(obj) == "table" and obj._scartype == ST_SGROUP and #obj.squads > 0 then return obj.squads[1].player end
	return nil
end
function _G.Util_GetPosition(obj)
	if scartype(obj) == ST_SCARPOS then return make_pos(obj.x, obj.z) end
	if scartype(obj) == ST_EGROUP or scartype(obj) == ST_SQUAD then return make_pos(obj.pos.x, obj.pos.z) end
	if scartype(obj) == ST_SGROUP and #obj.squads > 0 then return make_pos(obj.squads[1].pos.x, obj.squads[1].pos.z) end
	return make_pos(0, 0)
end
function _G.Util_CreateGroup(name, sq) return make_sgroup(name, sq) end
function _G.Util_GroupDelete(_) end
function _G.Squad_GetGameID(sq) return sq.id end
function _G.Squad_GetHealth(sq) return sq.hp end
function _G.Squad_IsAnyConscious(sq) return sq.conscious == true end
function _G.SGroup_CountSpawned(sg) return sg ~= nil and #sg.squads or 0 end
function _G.SGroup_GetSpawnedSquadAt(sg, i) return sg.squads[i] end
function _G.SGroup_GetRandomSpawnedSquad(sg) return sg.squads[1] end
function _G.SGroup_GetAvgHealth(sg) return (#sg.squads > 0 and sg.squads[1].hp) or 0 end
function _G.SGroup_GetEnergy(sg) return sg.energy or 100 end
function _G.SGroup_IsMoving(sg, _) return #sg.squads > 0 and sg.squads[1].moving or false end
function _G.SGroup_IsDoingAttack(sg, _, _) return #sg.squads > 0 and sg.squads[1].attacking or false end
function _G.SGroup_IsUnderAttack(sg, _, _) return #sg.squads > 0 and sg.squads[1].underAttack or false end
function _G.Util_GetActiveSquadCommand(sg) return #sg.squads > 0 and sg.squads[1].activeCmd or SQUADSTATEID_Idle end
function _G.SGroup_GetEquippedWargearCount(sg) return #(sg.equipped or {}) end
function _G.SGroup_GetEquippedWargear(sg, i) return sg.equipped[i] end

function _G.Cmd_Ability(sg, id, target, skipCostPrereq)
	local route = nativeAbilityRoute and nativeAbilityRoute(sg, id, target, skipCostPrereq)
	table.insert(cmd_log, {
		cmd = "ability",
		actor = sg.squads[1].id,
		abilityId = id,
		target = target,
		route = route,
		skipCostPrereq = skipCostPrereq,
	})
	sg.squads[1].activeCmd = SQUADSTATEID_Ability
end
function _G.Cmd_Move(sg, target)
	table.insert(cmd_log, { cmd = "move", actor = sg.squads[1].id, pos = Util_GetPosition(target) })
	sg.squads[1].moving = true
	sg.squads[1].activeCmd = SQUADSTATEID_Move
end
function _G.Cmd_MoveThenCapture(sg, vp)
	table.insert(cmd_log, { cmd = "capture", actor = sg.squads[1].id, vp = vp.name })
	sg.squads[1].moving = true
	sg.squads[1].activeCmd = SQUADSTATEID_Move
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

local world_enemies = {}
local search_and_destroy_calls = 0

_G.ScoreBoard = { controlMultiplierPoints = {} }
_G.Survive = {
	data = {
		wargear = {
			["wargear\wargear\core\race_tyranid\accessories\survive\stun_smash"] = {
				abilities = { { blueprint = 102, name = "Broken Smash" } },
			},
			["wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_area_siphon_heal"] = {
				abilities = { { blueprint = 111, target = { name = "FindEnemy", distance = 50 } } },
			},
			["wargear\\wargear\\core\\race_eldar\\accessories\\survive\\mass_confusion_rune"] = {
				abilities = { { blueprint = 999, abilityBehavior = "special", target = { name = "FindEnemy", distance = 28 } } },
			},
		},
	},
	players = {},
	heroes = {},
	Requirement = {
		Check = function(self, _, reqs)
			for _, r in ipairs(reqs or {}) do
				if r.name == "RechargeTime" then
					self.recharge = self.recharge or {}
					local due = self.recharge[r] or world_time + r.min
					if world_time < due then self.recharge[r] = due; return false end
					self.recharge[r] = nil
				end
			end
			return true
		end,
	},
	Targeting = {
		FindAlly = function(self, params)
			for _, p in ipairs(Survive.players) do
				if p.hero ~= self and SGroup_CountSpawned(p.hero.sgroup) > 0 then
					local sq = p.hero.sgroup.squads[1]
					if params.which == "Unconscious" and not sq.conscious then return make_sgroup("ally_u", sq) end
					if params.which == "MostDamaged" and sq.conscious then return make_sgroup("ally_d", sq) end
				end
			end
			return false
		end,
		FindEnemy = function(self, params)
			for _, squad in ipairs(world_enemies) do
				if squad.conscious and World_DistancePointToPoint(Util_GetPosition(self.sgroup), squad.pos) <= params.distance then
					return make_sgroup("fe", squad)
				end
			end
			return false
		end,
		SelfRandomOffset = function(self, _) return Util_GetPosition(self.sgroup) end,
		GetAllNearbyEnemies = function(self, params)
			local sg = make_sgroup("nearby_e", nil)
			local origin = Util_GetPosition(self.sgroup)
			for _, sq in ipairs(world_enemies) do
				if sq.conscious and World_DistancePointToPoint(origin, sq.pos) <= (params.distance or 40) then
					table.insert(sg.squads, sq)
				end
			end
			return (#sg.squads > 0) and sg or false
		end,
		GetAllFriendlyUnconscious = function(_, _) return false end,
	},
	Behavior = {
		InitBehavior = function() end,
		Execute = function(self, name, params)
			local states = Survive.Behavior[name]
			if states and states[self.behavior.state] and Survive.Requirement.Check(self, name, params.requirements) then
				states[self.behavior.state](self, params)
			end
		end,
		RunBehaviors = function(self)
			for _, b in pairs(self.behaviorList) do Survive.Behavior.Execute(self, b.name, b) end
		end,
		Protector = {
			idle = function(self) Cmd_AttackMove(self.sgroup, make_pos(0, 0)) end,
			combat = function(self) Cmd_Move(self.sgroup, make_pos(0, 0)) end,
		},
		CombatAbilities = { combat = function(self, params) Survive.Behavior.FireAbilities(self, params) end },
		FireAbilities = function(self, params) return false end,
		FireToggleAbilities = function() end,
		ToggleAbilities = {
			combat = function(self, params) Survive.Behavior.FireToggleAbilities(self, params, "combat") end,
			idle = function(self, params) Survive.Behavior.FireToggleAbilities(self, params, "idle") end,
		},
		SearchAndDestroy = {
			["idle"] = function(self, params) search_and_destroy_calls = search_and_destroy_calls + 1 end,
			["combat"] = function(self, params) search_and_destroy_calls = search_and_destroy_calls + 1 end,
		},
		AddBehavior = function(self, beh)
			self.behaviorList = self.behaviorList or {}
			table.insert(self.behaviorList, beh)
		end,
	},
	Unit = {
		SetBehaviors = function(self, behaviors)
			local merged = {}
			for _, b in ipairs(behaviors or {}) do table.insert(merged, b) end
			for _, b in ipairs(self.data.behaviorList or {}) do table.insert(merged, b) end
			self.behaviorList = merged
			Survive.Behavior.InitBehavior(self, 0.1, 1)
		end,
		AddBehavior = function(self, beh) Survive.Behavior.AddBehavior(self, beh) end,
		AddWargearData = function(self)
			self.data.abilities = self.data.abilities or {}
			for i = 1, SGroup_GetEquippedWargearCount(self.sgroup) do
				local wg = SGroup_GetEquippedWargear(self.sgroup, i)
				local entry = Survive.data.wargear[wg]
				if entry and entry.abilities then
					for _, ab in ipairs(entry.abilities) do
						table.insert(self.data.abilities, ab)
					end
				end
			end
		end,
	},
}

-- Optional archive-backed run: pass the mission SCAR directory and its
-- simulation/scar/util/table.scar. The simulation and command sinks stay local.
if arg and arg[1] then
	local env = setmetatable({
		Survive = { Object = { New = function() return {} end }, assets = {} },
		Util_LoadOnce = function() end,
		import = function() end,
	}, { __index = _G })
	local function native(path) setfenv(assert(loadfile(path)), env)() end
	native(assert(arg[2], "native table helper required"))
	native(arg[1] .. "/unit.scar")
	native(arg[1] .. "/behavior.scar")
	native(arg[1] .. "/data/behaviors.scar")
	native(arg[1] .. "/targeting.scar")
	native(arg[1] .. "/requirement.scar")
	local commands = setmetatable({ import = function() end }, { __index = _G })
	local commandFile = arg[2]:gsub("util[/\\]table.scar$", "command.scar")
	setfenv(assert(loadfile(commandFile)), commands)()
	local route
	for suffix, name in pairs({ Entity = "entity", Squad = "squad", Pos = "position", [""] = "self" }) do
		commands["Cmd_SquadAbility" .. suffix] = function() route = name end
	end
	commands.SGroup_Create = make_sgroup
	commands.SGroup_Clear = function(sg) sg.squads = {} end
	commands.SGroup_Add = function(sg, sq) table.insert(sg.squads, sq) end
	_G.SGroup_Create = _G.SGroup_Create or make_sgroup
	_G.Player_FindFirstEnemyPlayer = _G.Player_FindFirstEnemyPlayer or function(_) return p_enemy end
	_G.Team_GetAllSquadsNearMarker = _G.Team_GetAllSquadsNearMarker or function(_, sg, pos, dist)
		for _, sq in ipairs(world_enemies) do
			if sq.conscious and World_DistancePointToPoint(pos, sq.pos) <= dist then
				table.insert(sg.squads, sq)
			end
		end
	end
	nativeAbilityRoute = function(...)
		route = nil
		commands.Cmd_Ability(...)
		return assert(route, "missing native ability command")
	end
	local unit = env.Survive.Unit
	local behaviors = env.Survive.Behavior
	for name, value in pairs(Survive.Behavior) do
		if name ~= "Execute" and name ~= "RunBehaviors" and name ~= "AddBehavior" and name ~= "CombatAbilities" and name ~= "ToggleAbilities" and
			name ~= "FireToggleAbilities" then behaviors[name] = value end
	end
	local targeting = env.Survive.Targeting
	for name, value in pairs(Survive.Targeting) do
		if name ~= "FindEnemy" then targeting[name] = value end
	end
	Survive.Targeting = targeting
	Survive.Behavior = behaviors
	Survive.Requirement = env.Survive.Requirement
	Survive.Unit.AddWargearData = unit.AddWargearData
	Survive.Unit.SetBehaviors = function(self, provided)
		self.HasBehaviors = unit.HasBehaviors
		self.requirementData = {}
		unit.SetBehaviors(self, provided)
	end
	env.Survive = Survive
end

assert(loadfile(tactics_path))()

local wg = Survive.data.wargear
local tick = Survive.Behavior.LssCompanionTactics["idle"]

local ability_target_rules = {}
function _G.LssCompanionAbilityTargetRule(id)
	return ability_target_rules[id]
end

local host_sq, ai1_sq, ai2_sq
local host_u, ai1_u, ai2_u, tank_minion

local function reset_tactics_state(skip_default_behaviors)
	world_time = 10.0
	cmd_log = {}
	world_enemies = {}
	search_and_destroy_calls = 0
	ability_target_rules = {}
	ScoreBoard.controlMultiplierPoints = {}
	p_host.team, p_ai1.team, p_ai2.team, p_ally_npc.team, p_enemy.team = 0, 0, 0, 0, 1
	Survive.data.lssReviveClaims = {}
	Survive.data.lssCaptureClaims = nil
	Survive.data.lssAlliedFowShared = nil
	Survive.data.lssMinionFowRuleStarted = nil
	Survive.data.lssTrackedFowSquads = nil
	Survive.data.enemyNPC = nil
	Survive.data.jerkNPC = nil
	Survive.data.allyNPC = nil
	Survive.heroes = {}
	_G.familyManager = nil

	host_sq = make_squad(1, p_host, make_pos(0, 0), 0.9, true)
	ai1_sq = make_squad(2, p_ai1, make_pos(2, 0), 0.85, true)
	ai2_sq = make_squad(3, p_ai2, make_pos(4, 0), 0.85, true)

	host_u = {
		player = p_host,
		sgroup = make_sgroup("u_host", host_sq),
		data = { name = "Captain" },
		behavior = { stateWaitTime = 0 },
	}
	ai1_u = {
		player = p_ai1,
		sgroup = make_sgroup("u_ai1", ai1_sq),
		data = {
			name = "Marine AI",
			behaviorList = {
				{ name = "Protector" },
				{ name = "NonCombatAbilities", abilityBehavior = "nonCombat" },
				{ name = "CombatAbilities" },
				{ name = "ReviveUnconscious" },
			},
		},
		behavior = { stateWaitTime = 0 },
		AddBehavior = Survive.Unit.AddBehavior,
	}
	ai2_u = {
		player = p_ai2,
		sgroup = make_sgroup("u_ai2", ai2_sq),
		data = { name = "Sorcerer Ally Supporter", behaviorList = { { name = "SearchAndDestroy" }, { name = "ReviveUnconscious" } } },
		behavior = { stateWaitTime = 0 },
		AddBehavior = Survive.Unit.AddBehavior,
	}
	tank_minion = {
		player = p_ally_npc,
		owner = host_u,
		sgroup = make_sgroup("tank", make_squad(9, p_ally_npc, make_pos(5, 0), 1.0, true)),
		data = { name = "Looted Tank Protector", behaviorList = {} },
	}

	Survive.players = {
		{ player = p_host, hero = host_u },
		{ player = p_ai1, hero = ai1_u },
		{ player = p_ai2, hero = ai2_u },
	}

	if not skip_default_behaviors then
		Survive.Unit.SetBehaviors(host_u, { { name = "SearchAndDestroy" } })
		Survive.Unit.SetBehaviors(tank_minion, { { name = "LootedTankAutonomous" } })
		Survive.Unit.SetBehaviors(ai1_u, nil)
		Survive.Unit.SetBehaviors(ai2_u, nil)
	end
end

local function create_rescuer(include_ai2)
	local rescuerSq = make_squad(7, p_ai1, make_pos(2, 0), 0.85, true)
	local rescuer = {
		player = p_ai1,
		sgroup = make_sgroup("rescuer", rescuerSq),
		data = { behaviorList = ai1_u.data.behaviorList },
		behavior = { state = "combat" },
		AddBehavior = Survive.Unit.AddBehavior,
	}
	if include_ai2 then
		Survive.players = {
			{ player = p_host, hero = host_u },
			{ player = p_ai1, hero = rescuer },
			{ player = p_ai2, hero = ai2_u },
		}
	else
		Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }
	end
	Survive.Unit.SetBehaviors(rescuer, { { name = "CombatAbilities" } })
	return rescuer, rescuerSq
end

local function run_unit(unit, dt, state)
	world_time = world_time + dt
	unit.behavior.state = state
	cmd_log = {}
	Survive.Behavior.RunBehaviors(unit)
end

local function crowd(x, n)
	local squads = {}
	for i = 1, n do
		squads[i] = make_squad(700 + i, p_enemy, make_pos(x + i, 0), 1, true)
	end
	return squads
end

local function check_sole_cmd(actorSq, cmd, ability, target)
	allure.check_eq("single command emitted", #cmd_log, 1)
	allure.check_eq("command type == " .. cmd, cmd_log[1] and cmd_log[1].cmd, cmd)
	allure.check_eq("command actor matches rescuer squad", cmd_log[1] and cmd_log[1].actor, actorSq.id)
	if ability then
		allure.check_eq("abilityId == " .. tostring(ability), cmd_log[1] and cmd_log[1].abilityId, ability)
		allure.check_eq("command target matches expected", cmd_log[1] and cmd_log[1].target, target)
	end
end

-- Case 1: Wargear patches & validation
allure.case("wargear_table_patches_and_validation", {
	name = "Wargear ability table patches clean typos, classify toggles, and skip missing abilities",
	description = "At mission load, the AI tactics module patches the shared wargear table so broken stock keys are fixed, self-heal toggles are classified properly, LSS/Final Stand wargear abilities are registered, and missing Final Stand-only abilities are skipped safely without aborting load.\n\nThis test verifies that:\n\n1. the broken `stun_smash` typo key is removed and replaced with the valid `stun_smash` key;\n2. `nec_glyph_area_siphon_heal` is marked `toggle` and `mass_confusion_rune` appends `confuse_mass` alongside its existing ability;\n3. all 8 core LSS + Final Stand wargear entries exist with abilities;\n4. an unregistered Final Stand-only ability (`big_stompers`) is skipped cleanly by `pcall(Util_GetAbilityID)`.\n\n**Technical terms:**\n\n1. `Survive.data.wargear` — global wargear ability definition table patched by `ai_companion_tactics.scar`.\n2. `abilityBehavior = \"toggle\"` — classification routing a toggleable buff/aura through `ToggleAbilities`.",
	epic = "AI Companion & Clone Tactics",
	feature = "Companion Wargear & Behaviour Setup",
	story = "Safe wargear table patching on mission startup",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local requiredItems = {
		"wargear\\wargear\\core\\race_marine\\accessories\\survive\\rite_of_intimidation",
		"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\consume",
		"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\chaos_fissures",
		"wargear\\wargear\\core\\race_imperial_guard\\weapon_ranged\\survive\\shotgun_hero",
		"wargear\\wargear\\core\\race_imperial_guard\\weapon_melee\\survive\\power_sword_defense",
		"wargear\\wargear\\core\\race_imperial_guard\\accessories\\survive\\acc_increase_damage",
		"wargear\\wargear\\core\\race_tau\\accessories\\survive\\advanced_drone_controller",
		"wargear\\wargear\\core\\race_marine\\accessories\\survive\\iron_halo",
	}

	allure.step("Inspect patched wargear entries and pcall skip behavior", function()
		local present = {}
		for _, item in ipairs(requiredItems) do
			present[item] = wg[item] ~= nil and #wg[item].abilities or 0
		end
		allure.attach_json("Patched wargear verification summary", harness.to_json({
			brokenStunRemoved = wg["wargear\wargear\core\race_tyranid\accessories\survive\stun_smash"] == nil,
			cleanStunPresent = wg["wargear\\wargear\\core\\race_tyranid\\accessories\\survive\\stun_smash"] ~= nil,
			necSiphonBehavior = wg["wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_area_siphon_heal"].abilities[1].abilityBehavior,
			massConfusionCount = #wg["wargear\\wargear\\core\\race_eldar\\accessories\\survive\\mass_confusion_rune"].abilities,
			bigStompersSkipped = wg["wargear\\wargear\\core\\race_finalstand_warboss\\accessories_hero\\survive\\big_stompers"] == nil,
			requiredItemsCount = present,
		}))

		allure.step("Verify typo cleanup, toggle classification, and 8 patched wargear entries", function()
			allure.check_eq("broken stun_smash key removed",
				wg["wargear\wargear\core\race_tyranid\accessories\survive\stun_smash"], nil)
			allure.check("clean stun_smash key exists",
				wg["wargear\\wargear\\core\\race_tyranid\\accessories\\survive\\stun_smash"] ~= nil)
			allure.check_eq("nec_area_siphon_heal classified as toggle",
				wg["wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_area_siphon_heal"].abilities[1].abilityBehavior,
				"toggle")
			allure.check_eq("mass_confusion_rune has 2 abilities",
				#wg["wargear\\wargear\\core\\race_eldar\\accessories\\survive\\mass_confusion_rune"].abilities, 2)
			for _, item in ipairs(requiredItems) do
				allure.check("patched item present: " .. item, wg[item] ~= nil and #wg[item].abilities >= 1)
			end
			allure.check_eq("missing FS-only big_stompers safely skipped",
				wg["wargear\\wargear\\core\\race_finalstand_warboss\\accessories_hero\\survive\\big_stompers"], nil)
		end)
	end)
end)

-- Case 2: Behavior injection & ToggleAbilities initialization
allure.case("behavior_injection_and_toggle_init", {
	name = "Companion behavior injection targets AI heroes only and deduplicates toggle IDs",
	description = "When units initialize their SCAR behavior lists, only non-human hero companions receive `LssCompanionTactics` (replacing stock `ReviveUnconscious`), while human players and summoned minions keep their own behaviors and toggleable wargear initializes unique toggle IDs.\n\nThis test verifies that:\n\n1. human hero `host_u` keeps `SearchAndDestroy` and minion `tank_minion` keeps `LootedTankAutonomous`;\n2. AI companion `ai1_u` receives `LssCompanionTactics` at index 1 with raw `ReviveUnconscious` removed;\n3. equipping `iron_halo` and `powersword_hero` generates 2 `ToggleAbilities` entries with distinct toggle IDs;\n4. `ToggleAbilities.onInit` removes an empty `ToggleAbilities` entry from `behaviorList`.\n\n**Technical terms:**\n\n1. `LssCompanionTactics` — custom AI companion decision behavior replacing stock revive behavior.\n2. `ToggleAbilities.onInit` — initializer binding equipped toggle abilities and pruning empty toggle placeholders.",
	epic = "AI Companion & Clone Tactics",
	feature = "Companion Wargear & Behaviour Setup",
	story = "AI companion behavior attachment and toggle initialization",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state(true)

	allure.step("Run Survive.Unit.SetBehaviors across human, minion, and AI companions", function()
		Survive.Unit.SetBehaviors(host_u, { { name = "SearchAndDestroy" } })
		Survive.Unit.SetBehaviors(tank_minion, { { name = "LootedTankAutonomous" } })
		Survive.Unit.SetBehaviors(ai1_u, nil)
		Survive.Unit.SetBehaviors(ai2_u, nil)

		local hasRawRevive = false
		for _, b in ipairs(ai1_u.behaviorList) do
			if b.name == "ReviveUnconscious" then hasRawRevive = true end
		end

		allure.step("Verify LssCompanionTactics injected exclusively on AI heroes", function()
			allure.check_eq("human hero keeps SearchAndDestroy", host_u.behaviorList[1].name, "SearchAndDestroy")
			allure.check_eq("minion keeps LootedTankAutonomous", tank_minion.behaviorList[1].name, "LootedTankAutonomous")
			allure.check_eq("AI companion receives LssCompanionTactics", ai1_u.behaviorList[1].name, "LssCompanionTactics")
			allure.check_eq("raw ReviveUnconscious removed", hasRawRevive, false)
		end)
	end)

	allure.step("Verify ToggleAbilities multi-item initialization and empty cleanup", function()
		ai1_u.sgroup.equipped = {
			"wargear\\wargear\\core\\race_marine\\accessories\\survive\\iron_halo",
			"wargear\\wargear\\core\\race_marine\\weapon_melee\\survive\\powersword_hero",
		}
		Survive.Unit.AddWargearData(ai1_u)
		local toggleBeh = nil
		for _, b in pairs(ai1_u.behaviorList) do
			if type(b) == "table" and b.name == "ToggleAbilities" then toggleBeh = b end
		end

		local dummyBeh = { name = "ToggleAbilities", abilityBehavior = "toggle" }
		local dummyUnit = { data = { abilities = {} }, behaviorList = { dummyBeh } }
		Survive.Behavior.ToggleAbilities.onInit(dummyUnit, dummyBeh)

		allure.attach_json("Toggle initialization state", harness.to_json({
			toggleCount = toggleBeh and #toggleBeh.toggleAbilities or 0,
			id1 = toggleBeh and toggleBeh.toggleAbilities[1] and toggleBeh.toggleAbilities[1].id or nil,
			id2 = toggleBeh and toggleBeh.toggleAbilities[2] and toggleBeh.toggleAbilities[2].id or nil,
			emptyRemoved = dummyUnit.behaviorList[1] == nil,
		}))
		allure.step("Verify unique toggle IDs and empty ToggleAbilities removal", function()
			allure.check("toggleBeh exists with 2 abilities", toggleBeh ~= nil and #toggleBeh.toggleAbilities == 2)
			allure.check("toggle IDs do not collide", toggleBeh.toggleAbilities[1].id ~= toggleBeh.toggleAbilities[2].id)
			allure.check_eq("empty ToggleAbilities removed from behaviorList", dummyUnit.behaviorList[1], nil)
		end)
	end)
end)

-- Case 3: Revive commitment under non-lethal attack vs lethal abort
allure.case("revive_commitment_and_lethal_abort", {
	name = "AI companions prioritize downed heroes, hold CPR under survivable fire, and abort only on lethal DPS",
	description = "When both a hero and a revivable summoned tank are downed, an AI companion commits to the unclaimed hero first while a second AI assists the tank, holds the revive channel through non-lethal damage without CPR spam, and aborts to kite only when incoming DPS becomes lethal.\n\nThis test verifies that:\n\n1. `ai1_u` casts CPR (`100`) on the downed hero `host_sq` before the nearer downed tank, while `ai2_u` claims the tank;\n2. non-lethal fire suppresses `SearchAndDestroy` and offensive abilities while avoiding duplicate CPR casts;\n3. a sudden lethal HP drop (`0.80 -> 0.12`) aborts the revive (`lssRevive == nil`), re-enables offensive flags, and issues a `move` kite order.\n\n**Technical terms:**\n\n1. `lssRevive` — active revive commitment state preventing CPR spam and target thrashing.\n2. `lssSuppressOffensive` — flag holding offensive casts and `SearchAndDestroy` while reviving.",
	epic = "AI Companion & Clone Tactics",
	feature = "Revive & Retreat Coordination",
	story = "Downed hero priority, CPR channel lock, and lethal abort",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()

	local savedGetUnconscious = Survive.Targeting.GetAllFriendlyUnconscious
	local tank_sq = tank_minion.sgroup.squads[1]

	allure.step("Prioritize unclaimed downed hero over nearer revivable tank", function()
		host_sq.conscious = false
		tank_sq.conscious = false
		tank_sq.pos = ai1_sq.pos
		Survive.Targeting.GetAllFriendlyUnconscious = function() return make_sgroup("unconscious", tank_sq) end
		world_enemies = { make_squad(501, p_enemy, make_pos(3, 0), 1.0, true) }
		ai1_sq.underAttack = true

		cmd_log = {}
		tick(ai1_u, {})
		local ai1Cmd = cmd_log[1]

		cmd_log = {}
		tick(ai2_u, {})
		local ai2Cmd = cmd_log[1]

		tank_sq.conscious = true
		Survive.Targeting.GetAllFriendlyUnconscious = savedGetUnconscious

		allure.step("Verify hero claimed first and second rescuer assists tank", function()
			allure.check("ai1 casts CPR on downed hero", ai1Cmd and ai1Cmd.cmd == "ability" and ai1Cmd.abilityId == 100 and ai1Cmd.target == host_sq)
			allure.check("ai2 casts CPR on tank", ai2Cmd and ai2Cmd.abilityId == 100 and ai2Cmd.target == tank_sq)
			allure.check_eq("lssSuppressOffensive == true during revive", ai1_u.lssSuppressOffensive, true)
		end)
	end)

	allure.step("Hold CPR channel under non-lethal hit and suppress SearchAndDestroy", function()
		world_time = world_time + 1.0
		ai1_sq.hp = 0.80
		cmd_log = {}
		search_and_destroy_calls = 0
		Survive.Behavior.SearchAndDestroy["combat"](ai1_u, {})
		local sadCalls = search_and_destroy_calls
		tick(ai1_u, {})
		local tickOrders = #cmd_log
		local fireRes = Survive.Behavior.FireAbilities(ai1_u, {})

		allure.step("Verify zero SearchAndDestroy calls, zero CPR spam, and blocked offensive casts", function()
			allure.check_eq("SearchAndDestroy calls == 0", sadCalls, 0)
			allure.check_eq("no duplicate CPR/attack orders during channel", tickOrders, 0)
			allure.check("offensive abilities blocked while reviving", fireRes == false or cmd_log[1] == nil)
		end)
	end)

	allure.step("Trigger lethal DPS drop and verify revive abort + kite move", function()
		world_time = world_time + 1.0
		ai1_sq.hp = 0.12
		cmd_log = {}
		tick(ai1_u, {})
		allure.attach_json("Lethal abort state", harness.to_json({
			lssReviveCleared = ai1_u.lssRevive == nil,
			suppressOffensive = ai1_u.lssSuppressOffensive,
			cmdCount = #cmd_log,
			firstCmd = cmd_log[1] and cmd_log[1].cmd or nil,
		}))
		allure.step("Verify revive aborted and move kite order issued", function()
			allure.check_eq("lssRevive == nil", ai1_u.lssRevive, nil)
			allure.check_eq("lssSuppressOffensive == false", ai1_u.lssSuppressOffensive, false)
			allure.check("kite move order issued", #cmd_log >= 1 and cmd_log[1].cmd == "move")
		end)
	end)
end)

-- Case 4: Multi-AI coordination when 2 allies are downed
allure.case("multi_ai_distinct_revive_claims", {
	name = "Two AI companions claim distinct downed allies instead of duplicating revives",
	description = "When two teammates are downed at the same time, two AI companions coordinate via shared revive claims so each rescues a different ally rather than both walking to the same target.\n\nThis test verifies that:\n\n1. with `host_sq` and `ai3_sq` both unconscious, `ai1_u` and `ai2_u` each acquire an `lssRevive` claim;\n2. `ai1_u.lssRevive.gid` differs from `ai2_u.lssRevive.gid`.\n\n**Technical terms:**\n\n1. `lssReviveClaims` — shared claim registry keyed by squad ID in `Survive.data`.",
	epic = "AI Companion & Clone Tactics",
	feature = "Revive & Retreat Coordination",
	story = "Multi-AI revive target deconfliction",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()

	local ai3_sq = make_squad(6, p_ally_npc, make_pos(5, 0), 0.80, false)
	local ai3_u = { player = p_ally_npc, sgroup = make_sgroup("u_ai3", ai3_sq), data = { name = "Ally Supporter" }, lssIsCompanion = true }
	Survive.heroes = { ai3_u }

	allure.step("Down host and third ally and tick both AI companions", function()
		host_sq.conscious = false
		ai1_sq.hp = 0.85
		ai1_sq.underAttack = false
		ai1_sq.activeCmd = SQUADSTATEID_Idle
		ai1_sq.moving = false
		world_time = world_time + 10.0
		cmd_log = {}
		tick(ai1_u, {})
		tick(ai2_u, {})
		allure.attach_json("Revive claims", harness.to_json({
			ai1TargetGid = ai1_u.lssRevive and ai1_u.lssRevive.gid or nil,
			ai2TargetGid = ai2_u.lssRevive and ai2_u.lssRevive.gid or nil,
		}))
		allure.step("Verify distinct downed squad IDs claimed", function()
			allure.check("ai1_u holds revive claim", ai1_u.lssRevive ~= nil)
			allure.check("ai2_u holds revive claim", ai2_u.lssRevive ~= nil)
			allure.check("claimed squad IDs are distinct", ai1_u.lssRevive.gid ~= ai2_u.lssRevive.gid)
		end)
	end)
end)

-- Case 5: Victory point capture & friendly VP defense
allure.case("victory_point_capture_and_defense_priority", {
	name = "AI companions capture neutral victory points when safe and prioritize defending contested friendly points",
	description = "When no enemies are present, an AI companion moves to capture an unowned victory point; once enemies appear and threaten a friendly victory point, the AI prioritizes defending that point over closer decoy enemies.\n\nThis test verifies that:\n\n1. with neutral `Point1` and friendly `Point2` and no enemies, `ai1_u` emits a `capture` command for `Point1`;\n2. when `Point1` is owned and `vp_attacker` contests `Point2` while `decoy_enemy` is closer to the AI, `ai1_u` engages and sets `lssTargetGid` to `vp_attacker.id`.\n\n**Technical terms:**\n\n1. `ScoreBoard.controlMultiplierPoints` — arena victory point list inspected for capture and defense.\n2. `lssTargetGid` — selected enemy squad ID stored on the AI companion unit.",
	epic = "AI Companion & Clone Tactics",
	feature = "Victory Point & Target Prioritization",
	story = "Victory point capture and defense target selection",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()

	local vp1 = make_vp("Point1", make_pos(40, 0), nil)
	local vp2 = make_vp("Point2", make_pos(-40, 0), p_host)
	ScoreBoard.controlMultiplierPoints = { vp1, vp2 }

	allure.step("Tick AI with neutral Point1 and zero enemies", function()
		world_enemies = {}
		world_time = world_time + 2.0
		ai1_sq.activeCmd = SQUADSTATEID_Idle
		ai1_sq.moving = false
		cmd_log = {}
		tick(ai1_u, {})
		allure.step("Verify capture command issued for Point1", function()
			allure.check_eq("command count == 1", #cmd_log, 1)
			allure.check_eq("command == capture", cmd_log[1] and cmd_log[1].cmd, "capture")
			allure.check_eq("target VP == Point1", cmd_log[1] and cmd_log[1].vp, "Point1")
		end)
	end)

	allure.step("Contest friendly Point2 with vp_attacker while decoy_enemy is closer", function()
		vp1.owner = p_host
		local decoy_enemy = make_squad(601, p_enemy, make_pos(12, 0), 0.9, true)
		local vp_attacker = make_squad(602, p_enemy, make_pos(-35, 0), 0.9, true)
		world_enemies = { decoy_enemy, vp_attacker }
		world_time = world_time + 2.0
		ai1_sq.activeCmd = SQUADSTATEID_Idle
		ai1_sq.moving = false
		cmd_log = {}
		tick(ai1_u, {})
		allure.attach_json("VP defense decision", harness.to_json({
			cmd = cmd_log[1] and cmd_log[1].cmd or nil,
			selectedTargetGid = ai1_u.lssTargetGid,
			vpAttackerGid = vp_attacker.id,
		}))
		allure.step("Verify AI engages enemy contesting Point2", function()
			allure.check_eq("command count == 1", #cmd_log, 1)
			allure.check("command is attack or attackmove",
				cmd_log[1] and (cmd_log[1].cmd == "attack" or cmd_log[1].cmd == "attackmove"))
			allure.check_eq("lssTargetGid == vp_attacker.id", ai1_u.lssTargetGid, vp_attacker.id)
		end)
	end)
end)

-- Case 6: Defensive-first ability priority at low HP + gap-closer blocked when low HP
allure.case("defensive_heal_priority_and_low_hp_jump_block", {
	name = "Low-HP AI companions cast defensive heals before gap-closers and block risky jumps",
	description = "When an AI companion is at low health (`0.35`), offensive gap-closers (`lssMinHealth = 0.50`) are suppressed and defensive healing abilities (`lssDefensive = true`) take priority for damaged allies.\n\nThis test verifies that:\n\n1. `FireAbilities` returns `true` when `ai1_sq.hp == 0.35` and `host_sq.hp == 0.40`;\n2. `Ally Heal` (`115`) is cast while `Jump` (`114`) is suppressed.\n\n**Technical terms:**\n\n1. `lssDefensive` — ability metadata marking survival/heal abilities prioritized at low health.\n2. `lssMinHealth` — minimum caster HP fraction required before casting offensive gap-closers.",
	epic = "AI Companion & Clone Tactics",
	feature = "Ability Targeting, Cost & Toggle Gates",
	story = "Defensive ability priority and low-HP gap-closer suppression",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()

	allure.step("Configure Jump (minHP 0.50) and Ally Heal (defensive) at low HP", function()
		ai1_u.data.abilities = {
			{ name = "Jump", blueprint = 114, target = { name = "FindEnemy", distance = 45 }, lssMinHealth = 0.50, requirements = {} },
			{ name = "Ally Heal", blueprint = 115, target = { name = "FindAlly", distance = 20, which = "MostDamaged" },
			  lssDefensive = true, lssAllyHealthMax = 0.72, requirements = {} },
		}
		ai1_sq.hp = 0.35
		host_sq.hp = 0.40
		world_enemies = { make_squad(501, p_enemy, make_pos(10, 0), 1.0, true) }
		cmd_log = {}
		local fired = Survive.Behavior.FireAbilities(ai1_u, {})
		allure.step("Verify Ally Heal casts and Jump is withheld", function()
			allure.check_eq("FireAbilities returns true", fired, true)
			allure.check_eq("command count == 1", #cmd_log, 1)
			allure.check_eq("abilityId == 115 (Ally Heal)", cmd_log[1] and cmd_log[1].abilityId, 115)
		end)
	end)
end)

-- Case 7: Between waves regroup toward conscious human host
allure.case("between_waves_regroup_toward_human", {
	name = "Idle AI companions far from the human ally regroup between waves",
	description = "Once all victory points are secured and no enemies remain, an AI companion standing far from the human hero moves back to regroup near the human player.\n\nThis test verifies that:\n\n1. with all VPs owned by `p_host`, zero enemies, and `ai1_sq` at `(30, 0)`, an `idle` tick issues a `move` order toward `(0, 0)`.\n\n**Technical terms:**\n\n1. `host_sq` — conscious human hero squad at `(0, 0)` serving as the regroup anchor.",
	epic = "AI Companion & Clone Tactics",
	feature = "Victory Point & Target Prioritization",
	story = "Between-wave regrouping near human host",
	layer = "module",
	owner = "lss-mission",
	severity = "minor",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()

	local vp1 = make_vp("Point1", make_pos(40, 0), p_host)
	local vp2 = make_vp("Point2", make_pos(-40, 0), p_host)
	ScoreBoard.controlMultiplierPoints = { vp1, vp2 }

	allure.step("Tick idle AI at x = 30 with no enemies and all VPs owned", function()
		world_enemies = {}
		ai1_sq.hp = 0.90
		ai1_sq.pos = make_pos(30, 0)
		ai1_sq.moving = false
		ai1_sq.activeCmd = SQUADSTATEID_Idle
		world_time = world_time + 2.0
		cmd_log = {}
		tick(ai1_u, {})
		allure.step("Verify regroup move toward human ally at x = 0", function()
			allure.check_eq("command count == 1", #cmd_log, 1)
			allure.check_eq("command == move", cmd_log[1] and cmd_log[1].cmd, "move")
			allure.check_eq("target x == 0", cmd_log[1] and cmd_log[1].pos and cmd_log[1].pos.x, 0)
		end)
	end)
end)

-- Case 8: Combat-state revive dispatch, channel hold, and retreat recovery
allure.case("combat_dispatch_revive_and_retreat_recovery", {
	name = "Equipped AI rescuer sustains CPR, retreats on lethal HP, holds recovery, and resumes revive",
	description = "Running through full `RunBehaviors` state dispatch, an equipped companion initiates CPR in combat, keeps channeling under non-lethal fire, re-issues CPR if interrupted, retreats away from attackers at critical HP (`0.11`), stays on retreat while recovering (`0.18 -> 0.26`), and returns to finish the revive once healthy (`0.65`).\n\nThis test verifies that:\n\n1. `RunBehaviors` in `combat` issues CPR (`100`) on `host_sq`, holds on the next tick, and re-issues when `activeCmd` becomes `nil`;\n2. dropping to `0.11` HP triggers a `move` retreat away from the enemy (`pos.x < rescuerSq.pos.x`);\n3. while recovering (`0.18`, `0.26` HP) in `moving`, the retreat order is held cleanly;\n4. at `0.65` HP out of attack, the companion resumes CPR (`100`) on `host_sq`.\n\n**Technical terms:**\n\n1. `RunBehaviors` — native behavior dispatcher executing `LssCompanionTactics` and `CombatAbilities`.\n2. `SQUADSTATEID_Idle` / `activeCmd = nil` — interrupted-order condition triggering CPR re-issue.",
	epic = "AI Companion & Clone Tactics",
	feature = "Revive & Retreat Coordination",
	story = "Full RunBehaviors revive, retreat, and recovery loop",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }
	rescuer.sgroup.equipped = { "wargear\\wargear\\core\\race_eldar\\accessories\\survive\\mass_confusion_rune" }
	Survive.Unit.AddWargearData(rescuer)

	local enemy1 = make_squad(501, p_enemy, make_pos(3, 0), 1.0, true)
	host_sq.conscious = false
	world_enemies = { enemy1 }
	rescuerSq.underAttack = true

	allure.step("Initiate CPR, hold channel under fire, and re-issue after order drop", function()
		run_unit(rescuer, 1, "combat")
		allure.step("Verify initial CPR cast", function()
			check_sole_cmd(rescuerSq, "ability", 100, host_sq)
		end)

		run_unit(rescuer, 1, "combat")
		allure.step("Verify CPR channel continues without duplicate cast", function()
			allure.check_eq("channel hold command count == 0", #cmd_log, 0)
		end)

		rescuerSq.activeCmd = nil
		run_unit(rescuer, 1, "combat")
		allure.step("Verify CPR re-issued when activeCmd clears", function()
			check_sole_cmd(rescuerSq, "ability", 100, host_sq)
		end)
	end)

	allure.step("Trigger lethal retreat at 0.11 HP, hold recovery, and resume CPR at 0.65 HP", function()
		rescuerSq.hp = 0.11
		run_unit(rescuer, 1, "combat")
		local retreatPos = cmd_log[1] and cmd_log[1].pos
		allure.step("Verify retreat move away from attacker", function()
			check_sole_cmd(rescuerSq, "move")
			allure.check("retreat x < current x", retreatPos.x < rescuerSq.pos.x)
		end)

		rescuerSq.pos = retreatPos
		for _, health in ipairs({ 0.18, 0.26 }) do
			rescuerSq.hp = health
			run_unit(rescuer, 1, "moving")
			allure.step("Verify retreat order held at HP " .. tostring(health), function()
				allure.check_eq("recovery hold command count == 0 at HP " .. tostring(health), #cmd_log, 0)
			end)
		end

		rescuerSq.hp = 0.65
		rescuerSq.underAttack = false
		run_unit(rescuer, 1, "moving")
		allure.step("Verify CPR resumes at 0.65 HP", function()
			check_sole_cmd(rescuerSq, "ability", 100, host_sq)
		end)
	end)
end)

-- Case 9: Neutral point capture lifecycle & equipped Mass Confusion gates
allure.case("vp_capture_lifecycle_and_mass_confusion_gates", {
	name = "Victory point capture holds until owned, and equipped spells obey range, recharge, energy, and selector gates",
	description = "An AI companion ignores unspawned victory points, holds a capture move/channel until the point is owned, and only casts equipped Mass Confusion (`110`) when an enemy is in range, recharge has elapsed, energy is sufficient, and the targeting selector is valid.\n\nThis test verifies that:\n\n1. an unspawned VP (`removed`) is skipped in favor of `neutral`, `moving` holds the capture, and ownership releases `lssCaptureKey`;\n2. an enemy at 100m, an active recharge cooldown, or zero energy each prevent casting Mass Confusion;\n3. when ready with 100 energy, Mass Confusion casts on `enemy1` and survives the next tick;\n4. an unknown target selector (`NoSuchSelector`) never turns a targeted spell into a self-cast.\n\n**Technical terms:**\n\n1. `lssCaptureKey` — active victory point capture claim cleared upon point ownership.\n2. `Mass Confusion` (`110`) — equipped Eldar crowd-control spell tested across range/recharge/energy/selector gates.",
	epic = "AI Companion & Clone Tactics",
	feature = "Victory Point & Target Prioritization",
	story = "Victory point capture lifecycle and spell gating",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }
	rescuer.sgroup.equipped = { "wargear\\wargear\\core\\race_eldar\\accessories\\survive\\mass_confusion_rune" }
	Survive.Unit.AddWargearData(rescuer)

	local point = make_vp("neutral", make_pos(65, 0), nil)
	local removedPoint = make_vp("removed", make_pos(2, 0), nil)
	removedPoint.spawned = false
	ScoreBoard.controlMultiplierPoints = { removedPoint, point }

	allure.step("Capture neutral VP while ignoring unspawned VP and hold until owned", function()
		run_unit(rescuer, 1, "idle")
		local capCmd = cmd_log[1]
		run_unit(rescuer, 6, "moving")
		local longMoveCount = #cmd_log
		rescuerSq.activeCmd = SQUADSTATEID_Capture
		run_unit(rescuer, 1, "moving")
		local activeCapCount = #cmd_log
		point.owner = p_host
		rescuerSq.activeCmd = nil
		rescuerSq.moving = false
		rescuerSq.pos = make_pos(2, 0)
		run_unit(rescuer, 1, "combat")
		local postCapCount = #cmd_log
		local captureKey = rescuer.lssCaptureKey

		allure.step("Verify capture start, travel hold, active capture hold, and release", function()
			allure.check("sole command captures neutral", capCmd and capCmd.cmd == "capture" and capCmd.vp == "neutral")
			allure.check_eq("long move preserves capture (0 commands)", longMoveCount, 0)
			allure.check_eq("active capture holds (0 commands)", activeCapCount, 0)
			allure.check_eq("owned point yields 0 commands", postCapCount, 0)
			allure.check("lssCaptureKey released", not captureKey)
		end)
	end)

	allure.step("Verify Mass Confusion range, recharge, energy, cast hold, and invalid selector guards", function()
		local enemy1 = make_squad(501, p_enemy, make_pos(3, 0), 1.0, true)
		local distant = make_squad(502, p_enemy, make_pos(100, 0), 1, true)
		world_enemies = { distant }
		run_unit(rescuer, 12, "combat")
		local outOfRangeCount = #cmd_log

		world_enemies = { enemy1 }
		run_unit(rescuer, 1, "combat")
		local rechargeBlocked = true
		for _, order in ipairs(cmd_log) do if order.cmd == "ability" then rechargeBlocked = false end end

		rescuer.sgroup.energy = 0
		run_unit(rescuer, 12, "combat")
		local lowEnergyBlocked = true
		for _, order in ipairs(cmd_log) do if order.cmd == "ability" then lowEnergyBlocked = false end end

		rescuer.sgroup.energy = 100
		run_unit(rescuer, 1, "combat")
		local cast = cmd_log[#cmd_log]

		run_unit(rescuer, 1, "combat")
		local activeCastHold = #cmd_log

		rescuerSq.activeCmd = nil
		rescuer.data.abilities[2].target.name = "NoSuchSelector"
		run_unit(rescuer, 16, "combat")
		local badSelectorBlocked = true
		for _, order in ipairs(cmd_log) do if order.cmd == "ability" then badSelectorBlocked = false end end

		allure.attach_json("Mass Confusion gate outcomes", harness.to_json({
			outOfRangeCount = outOfRangeCount,
			rechargeBlocked = rechargeBlocked,
			lowEnergyBlocked = lowEnergyBlocked,
			castAbilityId = cast and cast.abilityId or nil,
			activeCastHold = activeCastHold,
			badSelectorBlocked = badSelectorBlocked,
		}))
		allure.step("Verify all five Mass Confusion gating invariants", function()
			allure.check_eq("out-of-range enemy produces 0 commands", outOfRangeCount, 0)
			allure.check_eq("unready recharge blocks ability cast", rechargeBlocked, true)
			allure.check_eq("zero energy blocks ability cast", lowEnergyBlocked, true)
			allure.check("ready cast targets enemy1 with ability 110",
				cast ~= nil and cast.cmd == "ability" and cast.abilityId == 110 and cast.target.squads[1] == enemy1)
			allure.check_eq("active cast holds on next combat tick", activeCastHold, 0)
			allure.check_eq("missing selector never falls back to self-cast", badSelectorBlocked, true)
		end)
	end)
end)

-- Case 10: Support-aware jump commitment & pre-advance protection
allure.case("support_aware_jump_and_protection_priority", {
	name = "Support-aware jump commitment evaluates ally proximity and casts protection before advancing",
	description = "An AI companion with an offensive jump (`114`) refuses to jump alone into 3 enemies or at low HP (`0.45`), instead regrouping toward a conscious ally, and commits only when supported or facing manageable odds; if defensive protection (`118`) is equipped, it casts protection before advancing.\n\nThis test verifies that:\n\n1. across the 4-row `(enemies, hp, allyX)` decision matrix, unsupported/low-HP jumps regroup while supported/healthy jumps commit (`attackmove` + `114`);\n2. `FireAbilities` independently rejects unsafe jumps when called directly;\n3. equipping `holofield` (`118`) casts protection before advancing against 3 enemies.\n\n**Technical terms:**\n\n1. `jump` (`114`) — Space Marine offensive gap-closer subject to ally support and health thresholds.\n2. `holofield` (`118`) — protective buff prioritized ahead of offensive advance.",
	epic = "AI Companion & Clone Tactics",
	feature = "Ability Targeting, Cost & Toggle Gates",
	story = "Support-aware jump commitment and pre-advance protection",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local jump = { blueprint = 114, target = { name = "FindEnemy", distance = 45 } }
	local matrix = {
		{ enemies = 3, hp = 1, allyX = -25, commit = false },
		{ enemies = 3, hp = 1, allyX = 32, commit = true },
		{ enemies = 2, hp = 0.45, allyX = -25, commit = false },
		{ enemies = 2, hp = 1, allyX = -25, commit = true },
	}

	allure.step("Evaluate 4-row support-aware jump decision matrix", function()
		for idx, row in ipairs(matrix) do
			rescuerSq.pos, host_sq.pos = make_pos(0, 0), make_pos(row.allyX, 0)
			rescuerSq.hp, rescuerSq.activeCmd, rescuerSq.attacking = row.hp, nil, false
			rescuer.data.abilities, world_enemies = { jump }, crowd(32, row.enemies)
			run_unit(rescuer, 10, "combat")
			allure.step(string.format("Verify row %d (enemies=%d, hp=%.2f, allyX=%d, commit=%s)",
				idx, row.enemies, row.hp, row.allyX, tostring(row.commit)), function()
				if row.commit then
					allure.check_eq("first command == attackmove", cmd_log[1] and cmd_log[1].cmd, "attackmove")
					allure.check_eq("final ability == 114 (Jump)", cmd_log[#cmd_log] and cmd_log[#cmd_log].abilityId, 114)
				else
					check_sole_cmd(rescuerSq, "move")
					allure.check_eq("regroups toward ally at x = -25", cmd_log[1] and cmd_log[1].pos and cmd_log[1].pos.x, -25)
					cmd_log = {}
					local directFire = Survive.Behavior.FireAbilities(rescuer, {})
					allure.check_eq("independent FireAbilities rejects landing", not directFire and #cmd_log == 0, true)
				end
			end)
		end
	end)

	allure.step("Verify protective buff casts before advancing", function()
		rescuerSq.hp, rescuerSq.activeCmd = 1, nil
		host_sq.pos, world_enemies = make_pos(-10, 0), crowd(32, 3)
		rescuer.data.abilities = {
			jump,
			{ blueprint = 118, target = { name = "FindAlly", which = "MostDamaged", distance = 20 } },
		}
		run_unit(rescuer, 10, "combat")
		allure.step("Verify holofield (118) fires before jump advance", function()
			allure.check_eq("command count == 1", #cmd_log, 1)
			allure.check_eq("abilityId == 118 (Holofield)", cmd_log[1] and cmd_log[1].abilityId, 118)
		end)
	end)
end)

-- Case 11: Eldar teleportation_rune ally extraction & clear-ground gating
allure.case("teleportation_rune_ally_extraction_matrix", {
	name = "Eldar teleportation rune extracts an endangered nearby ally only to clear visited ground",
	description = "An Eldar companion carrying the Teleportation Rune (`117`) teleports a nearby low-HP ally back to previously visited clear ground when energy is sufficient, and refuses to fire if the ally is out of range, energy is below 20, the rune is unequipped, or enemies occupy the landing point.\n\nThis test verifies that:\n\n1. across the 5-row `(ally, energy, gear, clear)` matrix, only `(ally=8, energy=20, gear=true, clear=true)` casts `117` to the visited `(-32, 0)` position;\n2. direct `FireAbilities` with `abilityBehavior = \"nonCombat\"` never fires the native enemy-offset selector offensively.\n\n**Technical terms:**\n\n1. `teleportation_rune` (`117`) — Eldar `group_teleport` accessory extracted and tested for ally rescue.\n2. `FindEnemyOffset` — native targeting selector blocked from offensive teleport misuse.",
	epic = "AI Companion & Clone Tactics",
	feature = "Eldar & Mobility Hero Escape Tactics",
	story = "LSS Teleportation Rune clear-ground extraction matrix",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local rune = "wargear\\wargear\\core\\race_eldar\\accessories\\survive\\teleportation_rune"
	local savedRune = wg[rune]
	local savedFindEnemyOffset = Survive.Targeting.FindEnemyOffset

	local teleport = {
		blueprint = 117,
		abilityBehavior = "nonCombat",
		target = { name = "FindEnemyOffset", distance = 120, offset = 4 },
		requirements = { { name = "RechargeTime", min = 7, max = 12 } },
	}
	wg[rune] = { abilities = { teleport } }
	Survive.Targeting.FindEnemyOffset = function() return world_enemies[1] and world_enemies[1].pos end

	local matrix = {
		{ ally = 8, energy = 20, gear = true, clear = true, cast = true },
		{ ally = 16, energy = 20, gear = true, clear = true, cast = false },
		{ ally = 8, energy = 19, gear = true, clear = true, cast = false },
		{ ally = 8, energy = 20, gear = false, clear = true, cast = false },
		{ ally = 8, energy = 20, gear = true, clear = false, cast = false },
	}

	allure.step("Run 5-row teleportation rune extraction matrix", function()
		for idx, row in ipairs(matrix) do
			rescuerSq.activeCmd, rescuerSq.pos = nil, make_pos(-32, 0)
			rescuerSq.moving, rescuerSq.attacking = false, false
			host_sq.pos, host_sq.hp, world_enemies = make_pos(row.ally, 0), 0.4, {}
			rescuer.data.abilities, rescuer.sgroup.equipped = {}, { rune }
			rescuer.requirementData, rescuer.recharge = {}, {}
			Survive.Unit.AddWargearData(rescuer)
			run_unit(rescuer, 15, "idle")
			rescuerSq.pos, rescuerSq.activeCmd = make_pos(0, 0), nil
			rescuer.sgroup.energy = row.energy
			if not row.gear then rescuer.sgroup.equipped = {} end
			world_enemies = crowd(10, 3)
			if not row.clear then
				table.insert(world_enemies, make_squad(740, p_enemy, make_pos(-36, 0), 1, true))
			end
			run_unit(rescuer, 15, "combat")

			local nonCombatRejected
			local tpOrder = cmd_log[1]
			local hasIllegalTp = false
			for _, order in ipairs(cmd_log) do
				if order.abilityId == 117 then hasIllegalTp = true end
			end
			cmd_log = {}
			nonCombatRejected = not Survive.Behavior.FireAbilities(rescuer, { abilityBehavior = "nonCombat" }) and #cmd_log == 0

			allure.step(string.format("Verify row %d (ally=%d, energy=%d, gear=%s, clear=%s)",
				idx, row.ally, row.energy, tostring(row.gear), tostring(row.clear)), function()
				if row.cast then
					allure.check("teleports ally to visited clear ground (-32, 0)",
						tpOrder ~= nil and tpOrder.abilityId == 117 and scartype(tpOrder.target) == ST_SCARPOS and tpOrder.target.x == -32)
				else
					allure.check_eq("illegal or unsafe extraction blocked", hasIllegalTp, false)
				end
				allure.check_eq("nonCombat FindEnemyOffset rejected offensively", nonCombatRejected, true)
			end)
		end
	end)

	wg[rune] = savedRune
	Survive.Targeting.FindEnemyOffset = savedFindEnemyOffset
end)

-- Case 12: InitBehavior malformed/nil behaviorList resilience
allure.case("init_behavior_malformed_list_resilience", {
	name = "InitBehavior handles nil and malformed behaviorList entries without crashing",
	description = "If a unit passes `nil` or a malformed `behaviorList` containing strings or empty tables into `InitBehavior`, `ai_companion_tactics` safely normalizes the list, inserts `LssCompanionTactics`, and keeps valid named behaviors.\n\nThis test verifies that:\n\n1. `behaviorList = nil` initializes `{ { name = \"LssCompanionTactics\" } }`;\n2. `behaviorList = { \"malformed\", {}, { name = \"CombatAbilities\" } }` strips invalid items and retains `LssCompanionTactics` followed by `CombatAbilities`.\n\n**Technical terms:**\n\n1. `InitBehavior` — behavior initialization hook wrapped by `ai_companion_tactics.scar`.",
	epic = "AI Companion & Clone Tactics",
	feature = "Companion Wargear & Behaviour Setup",
	story = "Behavior list sanitization on malformed inputs",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local rescuer = select(1, create_rescuer())

	allure.step("Invoke InitBehavior with nil and malformed behaviorList entries", function()
		rescuer.behaviorList = nil
		Survive.Behavior.InitBehavior(rescuer, 0.1, 1)
		local nilResultCount = type(rescuer.behaviorList) == "table" and #rescuer.behaviorList or -1
		local nilFirstName = rescuer.behaviorList and rescuer.behaviorList[1] and rescuer.behaviorList[1].name or nil

		rescuer.behaviorList = { "malformed", {}, { name = "CombatAbilities" } }
		Survive.Behavior.InitBehavior(rescuer, 0.1, 1)
		local sanitizedCount = #rescuer.behaviorList
		local firstSanitized = rescuer.behaviorList[1] and rescuer.behaviorList[1].name or nil
		local secondSanitized = rescuer.behaviorList[2] and rescuer.behaviorList[2].name or nil

		allure.step("Verify sanitized behavior lists", function()
			allure.check_eq("nil behaviorList produces 1 entry", nilResultCount, 1)
			allure.check_eq("nil entry[1] == LssCompanionTactics", nilFirstName, "LssCompanionTactics")
			allure.check_eq("malformed list reduced to 2 valid entries", sanitizedCount, 2)
			allure.check_eq("sanitized[1] == LssCompanionTactics", firstSanitized, "LssCompanionTactics")
			allure.check_eq("sanitized[2] == CombatAbilities", secondSanitized, "CombatAbilities")
		end)
	end)
end)

-- Case 13: Native Cmd_Ability target-type routing & LssCompanionAbilityTargetRule range gates
allure.case("native_ability_target_routing_and_range_gates", {
	name = "Ability dispatch honors mounted position/squad target types and min/max range rules",
	description = "Depending on `LssCompanionAbilityTargetRule`, abilities route to either a ground `SCARPOS` (`position`) or a squad `SGROUP` (`squad`) and refuse to fire when targets fall inside `minRange` or outside `range`.\n\nThis test verifies that:\n\n1. ability `114` (`position`, `[2.5, 50]`) casts `ST_SCARPOS` at `30m` and is blocked at `2m` and `51m`;\n2. ability `110` (`squad`, `[0, 50]`) casts `ST_SGROUP` at `30m` and is blocked at `51m`;\n3. when archive-backed `command.scar` is loaded, `Cmd_Ability` routes through `Cmd_SquadAbilityPos` / `Cmd_SquadAbilitySquad`.\n\n**Technical terms:**\n\n1. `LssCompanionAbilityTargetRule` — hook returning `{ target, minRange, range }` per ability ID.\n2. `ST_SCARPOS` / `ST_SGROUP` — SCAR type constants distinguishing position vs squad targeting.",
	epic = "AI Companion & Clone Tactics",
	feature = "Ability Targeting, Cost & Toggle Gates",
	story = "Target type routing and min/max range enforcement",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	ability_target_rules[114] = { target = "position", minRange = 2.5, range = 50 }
	ability_target_rules[110] = { target = "squad", minRange = 0, range = 50 }
	rescuer.behaviorList = { { name = "CombatAbilities" } }
	rescuerSq.hp, rescuerSq.pos, rescuer.sgroup.energy = 1, make_pos(0, 0), 100
	rescuer.sgroup.equipped, rescuer.lssHasTeleportRune = {}, nil

	local rows = {
		{ 114, 30, ST_SCARPOS },
		{ 114, 2, false },
		{ 114, 51, false },
		{ 110, 30, ST_SGROUP },
		{ 110, 51, false },
	}
	allure.step("Sweep 5 target-routing and range-gate cases", function()
		local results = {}
		for _, row in ipairs(rows) do
			world_enemies = { make_squad(800, p_enemy, make_pos(row[2], 0), 1, true) }
			rescuerSq.activeCmd = nil
			rescuer.data.abilities = { { blueprint = row[1], target = { name = "FindEnemy", distance = 80 } } }
			run_unit(rescuer, 2, "combat")
			local castType = false
			local actualRoute = nil
			for _, order in ipairs(cmd_log) do
				if order.cmd == "ability" then
					castType = scartype(order.target)
					actualRoute = order.route
				end
			end
			table.insert(results, { abilityId = row[1], dist = row[2], castType = castType, route = actualRoute })
			allure.step(string.format("Verify ability %d at %dm yields %s", row[1], row[2], tostring(row[3])), function()
				allure.check_eq("cast target type matches expected", castType, row[3])
				if nativeAbilityRoute and row[3] then
					allure.check_eq("native route matches target type",
						actualRoute, row[3] == ST_SCARPOS and "position" or "squad")
				end
			end)
		end
		allure.attach_json("Target routing sweep", harness.to_json(results))
	end)
end)

-- Case 14: Shared wargear per-squad cost query & ToggleAbilities energy/priority gating
allure.case("shared_wargear_cost_and_toggle_energy_gates", {
	name = "Shared wargear cost queries per squad and toggles respect energy and priority",
	description = "A single wargear ability table shared by multiple heroes queries energy costs against the specific casting squad (including modifiers), while `ToggleAbilities` obeys `skipCostPrereq = false`, toggles on/off by energy and combat state, and yields to primary combat abilities on the same tick.\n\nThis test verifies that:\n\n1. `FireAbilities` evaluates `Misc_GetAbilityEnergyCost` per casting squad (`10 <= 20` passes, `30 > 20` fails, `15 <= 20` passes);\n2. `ToggleAbilities` skips activation at energy `9` (`< 10`), toggles ON at energy `10`, and toggles OFF on `idle`, always with `skipCostPrereq = false`;\n3. when `CombatAbilities` fires `110` in the same tick, `ToggleAbilities` does not overwrite the cast.\n\n**Technical terms:**\n\n1. `Misc_GetAbilityEnergyCost` — engine query taking `(abilityId, squad)` to honor per-squad cost modifiers.\n2. `skipCostPrereq` — fourth `Cmd_Ability` argument kept `false` for AI toggle activations.",
	epic = "AI Companion & Clone Tactics",
	feature = "Ability Targeting, Cost & Toggle Gates",
	story = "Per-squad energy costs and ToggleAbilities energy gating",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local common = { blueprint = 110, target = { name = "FindEnemy", distance = 50 } }
	world_enemies = { make_squad(801, p_enemy, make_pos(10, 0), 1, true) }

	allure.step("Verify shared wargear entry queries energy cost per casting squad", function()
		for _, row in ipairs({ { rescuer, 10, true }, { ai1_u, 30, false }, { ai1_u, 15, true } }) do
			local actor = row[1]
			local sq = actor.sgroup.squads[1]
			sq.pos, sq.hp, sq.costs = make_pos(0, 0), 1, { [110] = row[2] }
			actor.data.abilities, actor.sgroup.energy, actor.lssSuppressOffensive = { common }, 20, false
			cmd_log = {}
			local cast = Survive.Behavior.FireAbilities(actor, {})
			allure.step(string.format("Verify cost %d vs energy 20 -> %s", row[2], tostring(row[3])), function()
				allure.check_eq("cast outcome matches cost threshold", cast, row[3])
			end)
		end
	end)

	allure.step("Verify ToggleAbilities energy gates, skipCostPrereq=false, and same-tick CombatAbilities priority", function()
		local toggle = { blueprint = 111, id = "siphon", abilityBehavior = "toggle", toggleOn = "combat" }
		rescuer.data.abilities = { toggle }
		rescuer.behaviorList = { { name = "ToggleAbilities", abilityBehavior = "toggle", toggleAbilities = { toggle } } }
		rescuer.siphon, rescuerSq.costs, world_enemies = false, { [111] = 10 }, {}
		host_sq.pos = rescuerSq.pos

		for _, row in ipairs({ { "combat", 9, 0, false }, { "combat", 10, 1, true }, { "idle", 0, 1, false } }) do
			rescuer.sgroup.energy, rescuerSq.activeCmd = row[2], nil
			run_unit(rescuer, 3, row[1])
			local orders, skipped = 0, false
			for _, order in ipairs(cmd_log) do
				if order.cmd == "ability" then
					orders = orders + 1
					skipped = order.skipCostPrereq
				end
			end
			allure.step(string.format("Verify toggle state=%s energy=%d -> orders=%d siphon=%s",
				row[1], row[2], orders, tostring(row[4])), function()
				allure.check_eq("toggle order count", orders, row[3])
				allure.check_eq("skipCostPrereq == false", not skipped, true)
				allure.check_eq("siphon toggle state", rescuer.siphon, row[4])
			end)
		end

		world_enemies, rescuerSq.activeCmd = crowd(3, 1), nil
		rescuer.data.abilities, rescuer.sgroup.energy = { common, toggle }, 100
		table.insert(rescuer.behaviorList, 1, { name = "CombatAbilities" })
		run_unit(rescuer, 5, "combat")
		local sameTick = {}
		for _, order in ipairs(cmd_log) do
			if order.cmd == "ability" then table.insert(sameTick, order.abilityId) end
		end
		allure.step("Verify CombatAbilities cast suppresses same-tick toggle", function()
			allure.check_eq("single ability cast on tick", #sameTick, 1)
			allure.check_eq("abilityId == 110", sameTick[1], 110)
			allure.check_eq("siphon remains false", not rescuer.siphon, true)
		end)
	end)
end)

-- Case 15: Guard lssRetreat clear-ground targeting & TryNecronAwakening safe-window signal
allure.case("guard_retreat_targeting_and_awakening_safe_window", {
	name = "Guard tactical retreat uses clear ground when available and Necron awakening tracks safe windows",
	description = "When retreating under attack, a Lord General with energy uses `retreat_to_location` (`120`) toward a verified clear anchor (or falls back to a `move` at 0 energy), never inventing a retreat point standalone; meanwhile `TryNecronAwakening` receives `safe = true` only when no enemies exist.\n\nThis test verifies that:\n\n1. at 0 energy under attack, the companion falls back to `move`, while at 50 energy it casts `120` toward `(-30, 0)`;\n2. calling `FireAbilities` with `abilityBehavior = \"lssRetreat\"` standalone returns `false` with no invented point;\n3. `TryNecronAwakening` is called with `safe = true` when `world_enemies` is empty and `safe = false` when an enemy is present.\n\n**Technical terms:**\n\n1. `lssRetreat` / `LssRetreatPosition` — ability behavior and targeting selector for Imperial Guard tactical retreats.\n2. `TryNecronAwakening` — Necron Overlord upgrade hook notified with `safe` on `idle` ticks.",
	epic = "AI Companion & Clone Tactics",
	feature = "Ability Targeting, Cost & Toggle Gates",
	story = "Guard retreat targeting and Necron safe-window signal",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedTryAwakening = Survive.Behavior.TryNecronAwakening
	local retreat = { blueprint = 120, abilityBehavior = "lssRetreat", target = { name = "LssRetreatPosition" } }
	rescuer.data.abilities = { retreat }
	rescuer.behaviorList = { { name = "CombatAbilities" } }
	ability_target_rules[120] = { target = "position", minRange = 0, range = 100 }
	host_sq.pos, rescuerSq.pos = make_pos(-30, 0), make_pos(0, 0)
	world_enemies = crowd(1, 3)

	allure.step("Verify Guard retreat fallback at 0 energy and ability 120 at 50 energy", function()
		for _, energy in ipairs({ 0, 50 }) do
			rescuerSq.moving, rescuerSq.activeCmd, rescuerSq.hp, rescuerSq.underAttack = false, nil, 0.2, true
			rescuer.lssNextKiteAt, rescuer.sgroup.energy = 0, energy
			run_unit(rescuer, 10, "combat")
			local order = cmd_log[1] or {}
			allure.step("Verify retreat order at energy " .. tostring(energy), function()
				allure.check_eq("single command emitted", #cmd_log, 1)
				if energy == 0 then
					allure.check_eq("0 energy falls back to move", order.cmd, "move")
				else
					allure.check_eq("50 energy casts ability 120", order.abilityId, 120)
					allure.check_eq("retreat target x == -30", order.target and order.target.x, -30)
				end
			end)
		end

		cmd_log = {}
		local directRetreat = Survive.Behavior.FireAbilities(rescuer, { abilityBehavior = "lssRetreat" })
		allure.step("Verify standalone lssRetreat does not invent a target point", function()
			allure.check_eq("standalone lssRetreat returns false", not directRetreat and #cmd_log == 0, true)
		end)
	end)

	allure.step("Verify TryNecronAwakening safe-window signal against enemy presence", function()
		rescuerSq.hp, rescuerSq.underAttack = 1, false
		local safeAwakening
		Survive.Behavior.TryNecronAwakening = function(_, _, safe)
			safeAwakening = safe
			return safe
		end
		for _, row in ipairs({ { false, true }, { true, false } }) do
			rescuerSq.activeCmd, world_enemies = nil, row[1] and crowd(1, 1) or {}
			run_unit(rescuer, 10, "idle")
			allure.step(string.format("Verify enemies=%s sets safe=%s", tostring(row[1]), tostring(row[2])), function()
				allure.check_eq("safeAwakening matches expected", safeAwakening, row[2])
			end)
		end
	end)

	Survive.Behavior.TryNecronAwakening = savedTryAwakening
end)

-- Case 16: Friendly-fire soft core guard on heavy telegraphed AoE ultimates
allure.case("heavy_aoe_friendly_fire_core_guard", {
	name = "Telegraphed AoE ultimates withhold near low-HP or reviving allies without burning cooldown",
	description = "Heavy telegraphed AoE ultimates (Orbital Bombardment, Roks, Eldritch Storm) cast normally near healthy allies or when vulnerable allies stand outside the core blast radius, but hold fire and preserve their cooldown when a low-HP (`< 0.35`) or reviving ally is inside the core zone, falling through to ready non-ultimates; unrestricted spells such as Earthquake remain unblocked.\n\nThis test verifies that:\n\n1. a healthy non-reviving ally 4m from the target allows Orbital Bombardment (`122`) to cast;\n2. a low-HP (`0.30`) ally 6m from the target defers Orbital Bombardment to `fallbackGrenade` (`121`) without consuming `RechargeTime`;\n3. an ally reviving via `Squad_IsDoingAbility` CPR or `lssRevive` withholds Roks (`123`) and Eldritch Storm (`124`), falling through to `121`;\n4. moving the low-HP ally outside the core radius (`12m`) allows Orbital Bombardment (`122`) using the preserved cooldown;\n5. Earthquake (`125`) remains unrestricted near low-HP allies.\n\n**Technical terms:**\n\n1. `RechargeTime` — native cooldown requirement entry verified untouched when a heavy AoE is deferred.\n2. `Squad_IsDoingAbility` / `lssRevive` — CPR revive indicators checked inside the core blast radius.",
	epic = "AI Companion & Clone Tactics",
	feature = "Friendly-Fire & Telegraphed AoE Guards",
	story = "Heavy AoE ultimate friendly-fire deferral and cooldown preservation",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedDoingAbility = _G.Squad_IsDoingAbility
	local doingCprSq = nil
	_G.Squad_IsDoingAbility = function(sq, id) return sq == doingCprSq and id == 100 end

	local targetEnemy = make_squad(850, p_enemy, make_pos(20, 0), 1, true)
	world_enemies = { targetEnemy }
	rescuerSq.pos, rescuerSq.hp, rescuer.sgroup.energy = make_pos(0, 0), 1.0, 100
	rescuer.lssSuppressOffensive = false
	ability_target_rules[122] = { target = "position", minRange = 0, range = 45 }
	ability_target_rules[123] = { target = "position", minRange = 0, range = 50 }
	ability_target_rules[124] = { target = "position", minRange = 0, range = 50 }

	local cdReq = { name = "RechargeTime", min = 30, max = 30 }
	local rokksReq = { name = "RechargeTime", min = 20, max = 20 }
	local stormReq = { name = "RechargeTime", min = 20, max = 20 }
	local orbital = { blueprint = 122, target = { name = "FindEnemy", distance = 45 }, requirements = { cdReq } }
	local rokks = { blueprint = 123, target = { name = "FindEnemy", distance = 50 }, requirements = { rokksReq } }
	local storm = { blueprint = 124, target = { name = "FindEnemy", distance = 50 }, requirements = { stormReq } }
	local fallbackGrenade = { blueprint = 121, target = { name = "FindEnemy", distance = 45 } }
	local quake = { blueprint = 125 }

	local function primeRecharge(req)
		rescuer.recharge = { [req] = world_time }
		rescuer.requirementData = rescuer.requirementData or {}
		rescuer.requirementData["RechargeTime" .. tostring(req.id or tostring(req))] = world_time
	end
	local function rechargeStillPrimed(req)
		return rescuer.recharge[req] == world_time and
			(rescuer.requirementData["RechargeTime" .. tostring(req.id or tostring(req))] == world_time)
	end

	allure.step("Cast Orbital Bombardment normally near healthy ally", function()
		host_sq.pos, host_sq.hp, host_sq.conscious, host_u.lssRevive = make_pos(24, 0), 0.90, true, nil
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { orbital }, nil, {}
		primeRecharge(cdReq)
		local fired = Survive.Behavior.FireAbilities(rescuer, {})
		allure.step("Verify Orbital Bombardment (122) fires", function()
			allure.check("FireAbilities returns true and casts 122", fired and cmd_log[1] and cmd_log[1].abilityId == 122)
		end)
	end)

	allure.step("Defer Orbital Bombardment near low-HP ally and preserve cooldown", function()
		host_sq.pos, host_sq.hp = make_pos(26, 0), 0.30
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { orbital, fallbackGrenade }, nil, {}
		primeRecharge(cdReq)
		local fired = Survive.Behavior.FireAbilities(rescuer, {})
		local cdPreserved = rechargeStillPrimed(cdReq)
		allure.step("Verify fallbackGrenade (121) casts and RechargeTime stays primed", function()
			allure.check("FireAbilities falls through to 121", fired and #cmd_log == 1 and cmd_log[1].abilityId == 121)
			allure.check_eq("RechargeTime state untouched", cdPreserved, true)
		end)
	end)

	allure.step("Withhold Roks and Eldritch Storm near reviving ally", function()
		host_sq.pos, host_sq.hp, doingCprSq = make_pos(25, 0), 0.95, host_sq
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { rokks, fallbackGrenade }, nil, {}
		primeRecharge(rokksReq)
		local roksDeferred = Survive.Behavior.FireAbilities(rescuer, {}) and cmd_log[1] and cmd_log[1].abilityId == 121
		doingCprSq = nil

		host_sq.pos, host_sq.hp, host_u.lssRevive = make_pos(26, 0), 0.95, { gid = 999 }
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { storm, fallbackGrenade }, nil, {}
		primeRecharge(stormReq)
		local stormDeferred = Survive.Behavior.FireAbilities(rescuer, {}) and cmd_log[1] and cmd_log[1].abilityId == 121
		host_u.lssRevive = nil

		allure.step("Verify Roks and Eldritch Storm both defer to fallback grenade", function()
			allure.check_eq("CPR ally defers Roks to 121", roksDeferred, true)
			allure.check_eq("lssRevive ally defers Eldritch Storm to 121", stormDeferred, true)
		end)
	end)

	allure.step("Cast Orbital Bombardment when vulnerable ally is outside core radius and allow Earthquake", function()
		host_sq.pos, host_sq.hp = make_pos(32, 0), 0.20
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { orbital, fallbackGrenade }, nil, {}
		primeRecharge(cdReq)
		local outsideCast = Survive.Behavior.FireAbilities(rescuer, {}) and cmd_log[1] and cmd_log[1].abilityId == 122

		host_sq.pos, host_sq.hp = make_pos(5, 0), 0.20
		rescuer.data.abilities, rescuer.recharge, rescuerSq.activeCmd, cmd_log = { quake }, {}, nil, {}
		local quakeCast = Survive.Behavior.FireAbilities(rescuer, {}) and cmd_log[1] and cmd_log[1].abilityId == 125

		allure.step("Verify outside-core Orbital Bombardment and unrestricted Earthquake", function()
			allure.check_eq("outside-core Orbital Bombardment casts 122", outsideCast, true)
			allure.check_eq("Earthquake casts 125 near low-HP ally", quakeCast, true)
		end)
	end)

	_G.Squad_IsDoingAbility = savedDoingAbility
end)

-- Case 17: Warlock empower_weapon FF bug guard
allure.case("warlock_empower_weapon_ff_guard", {
	name = "Warlock empower_weapon friendly-fire guard suppresses toggle on Warlock armor or simvar",
	description = "Due to the Eldar Warlock friendly-fire bug on `empower_weapon`, the toggle stays disabled whenever the companion wears Warlock armor or carries `ls_seer_warlock == 1`, while Farseer armor without the Warlock flag enables it normally.\n\nThis test verifies that:\n\n1. `aspiring_warlock` armor keeps `empower_weapon` disabled;\n2. `aspiring_farseer` armor with `ls_seer_warlock == 1` keeps `empower_weapon` disabled;\n3. `aspiring_farseer` armor with `ls_seer_warlock == 0` enables `empower_weapon`.\n\n**Technical terms:**\n\n1. `empower_weapon` — Eldar toggle ability restricted on Warlock builds to avoid friendly fire.\n2. `ls_seer_warlock` — squad simulation variable identifying a Warlock specialization.",
	epic = "AI Companion & Clone Tactics",
	feature = "Friendly-Fire & Telegraphed AoE Guards",
	story = "Warlock empower_weapon friendly-fire guard",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedGetSimVar = _G.Squad_GetSimVariable
	local empRule = wg["wargear\\wargear\\core\\race_eldar\\accessories\\survive\\new\\empower"].abilities[1]
	_G.familyManager = { sim_variable = { ls_seer_warlock = 77 } }
	local warlockSimVal = 0
	_G.Squad_GetSimVariable = function(sq, vid) return (sq == rescuerSq and vid == 77) and warlockSimVal or 0 end
	world_enemies = { make_squad(850, p_enemy, make_pos(20, 0), 1, true) }
	rescuerSq.pos, rescuerSq.hp, rescuer.sgroup.energy = make_pos(0, 0), 1.0, 100

	rescuer.data.abilities = { empRule }
	local toggleBehTest = { name = "ToggleAbilities", abilityBehavior = "toggle" }
	rescuer.behaviorList = { toggleBehTest }
	Survive.Behavior.ToggleAbilities.onInit(rescuer, toggleBehTest)
	rescuer[empRule.id] = false

	local function primeEmp()
		rescuer.recharge = { [empRule.requirements[1]] = world_time }
		rescuer.requirementData = rescuer.requirementData or {}
		rescuer.requirementData["RechargeTime" .. tostring(empRule.requirements[1].id or tostring(empRule.requirements[1]))] = world_time
	end

	allure.step("Test Warlock armor, ls_seer_warlock simvar, and Farseer armor", function()
		rescuer.sgroup.equipped = { "wargear\\wargear\\core\\race_eldar\\armor\\survive\\new\\aspiring_warlock" }
		primeEmp()
		run_unit(rescuer, 3, "combat")
		local warlockArmorState = rescuer[empRule.id]

		rescuer.sgroup.equipped = { "wargear\\wargear\\core\\race_eldar\\armor\\survive\\new\\aspiring_farseer" }
		warlockSimVal = 1
		primeEmp()
		run_unit(rescuer, 3, "combat")
		local warlockSimState = rescuer[empRule.id]

		warlockSimVal = 0
		rescuerSq.activeCmd = nil
		primeEmp()
		run_unit(rescuer, 3, "combat")
		local farseerState = rescuer[empRule.id]

		allure.step("Verify Warlock blocks empower_weapon and Farseer enables it", function()
			allure.check_eq("Warlock armor keeps empower_weapon false", not warlockArmorState, true)
			allure.check_eq("ls_seer_warlock == 1 keeps empower_weapon false", not warlockSimState, true)
			allure.check_eq("Farseer without warlock simvar enables empower_weapon", farseerState, true)
		end)
	end)

	_G.Squad_GetSimVariable = savedGetSimVar
end)

-- Case 18: Necron tactics (wall placement, Phase Shifter escape, smash density, awakened gates)
allure.case("necron_wall_escape_smash_and_awakened_gates", {
	name = "Necron companion tactics place safe walls, escape when threatened, smash close crowds, and gate awakened spells",
	description = "An AI Necron Overlord places Necrotic Walls only with >= 7m ally clearance, saves Phase Shifter escapes for low-HP danger, restricts Warscythe AoE Smash to close/dense contact, and keeps post-awakening abilities locked until Ancient Awakening completes and Siphon Heal is inactive.\n\nThis test verifies that:\n\n1. `FindNecroticWallPosition` picks a protective point between caster and enemy (`[7, 20]`) and returns `nil` when an ally at `(12, 0)` would be obstructed;\n2. `FindSafeEscapePosition` returns `nil` when healthy against 1 enemy, escapes to a clear ally (`45, 0`) at `0.40` HP, and falls back to `lssLastSafePos` (`-30, 0`) when the ally is unsafe;\n3. `nec_melee_aoe_smash` (`127`) withholds against 1 enemy at `8.5m` and fires at `5m`;\n4. `lssRequireAwakened = \"nec_lightning\"` and `nec_siphon_heal_active == 0` gate Lightning Strike (`132`).\n\n**Technical terms:**\n\n1. `FindNecroticWallPosition` — targeting callback ensuring >= 7m ally clearance before placing a blocking wall.\n2. `FindSafeEscapePosition` — Phase Shifter escape selector preferring clear allies over `lssLastSafePos`.\n3. `lssRequireAwakened` / `lssSimVarMax` — ability gate fields guarding post-awakening Necron spells.",
	epic = "AI Companion & Clone Tactics",
	feature = "Necron Companion Tactics",
	story = "Necrotic Wall, Phase Shifter, Warscythe smash, and awakened gates",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedGetSimVar = _G.Squad_GetSimVariable

	local function primeReq(req)
		rescuer.recharge = { [req] = world_time }
		rescuer.requirementData = rescuer.requirementData or {}
		rescuer.requirementData["RechargeTime" .. tostring(req.id or tostring(req))] = world_time
	end

	allure.step("Verify FindNecroticWallPosition ally clearance check", function()
		host_sq.pos, host_sq.hp = make_pos(45, 0), 0.90
		rescuerSq.pos, rescuerSq.hp, rescuer.sgroup.equipped = make_pos(0, 0), 1.0, {}
		world_enemies = { make_squad(860, p_enemy, make_pos(20, 0), 1, true) }
		local wallSafe = Survive.Targeting.FindNecroticWallPosition(rescuer, { distance = 40 })
		host_sq.pos = make_pos(12, 0)
		local wallObstructed = Survive.Targeting.FindNecroticWallPosition(rescuer, { distance = 40 })
		host_sq.pos = make_pos(45, 0)

		allure.step("Verify safe placement and obstructed-ally refusal", function()
			allure.check("safe wall picked in [7, 20]", wallSafe ~= nil and wallSafe.x >= 7 and wallSafe.x <= 20)
			allure.check_eq("obstructing ally returns nil", wallObstructed, nil)
		end)
	end)

	allure.step("Verify FindSafeEscapePosition healthy refusal, ally escape, and lssLastSafePos fallback", function()
		world_enemies = { make_squad(861, p_enemy, make_pos(5, 0), 1, true) }
		local healthyEsc = Survive.Targeting.FindSafeEscapePosition(rescuer, { distance = 50 })
		rescuerSq.hp = 0.40
		local escAlly = Survive.Targeting.FindSafeEscapePosition(rescuer, { distance = 50 })
		rescuer.lssLastSafePos = make_pos(-30, 0)
		table.insert(world_enemies, make_squad(862, p_enemy, make_pos(48, 0), 1, true))
		local escFallback = Survive.Targeting.FindSafeEscapePosition(rescuer, { distance = 70 })

		allure.step("Verify escape target selection", function()
			allure.check_eq("healthy Necron against 1 enemy returns nil", healthyEsc, nil)
			allure.check("low-HP Necron escapes to clear ally at x = 45", escAlly ~= nil and escAlly.x == 45)
			allure.check("unsafe ally falls back to lssLastSafePos at x = -30", escFallback ~= nil and escFallback.x == -30)
		end)
	end)

	allure.step("Verify nec_melee_aoe_smash close-contact density check", function()
		local smashRule = wg["wargear\\wargear\\core\\race_necron\\weapon_melee\\survive\\nec_warscythe_double_head"].abilities[1]
		rescuerSq.hp, rescuerSq.pos = 1.0, make_pos(0, 0)
		world_enemies = { make_squad(863, p_enemy, make_pos(8.5, 0), 1, true) }
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { smashRule }, nil, {}
		primeReq(smashRule.requirements[1])
		local farBlocked = not Survive.Behavior.FireAbilities(rescuer, {}) and #cmd_log == 0

		world_enemies = { make_squad(864, p_enemy, make_pos(5, 0), 1, true) }
		primeReq(smashRule.requirements[1])
		local closeFired = Survive.Behavior.FireAbilities(rescuer, {}) and cmd_log[1] and cmd_log[1].abilityId == 127

		allure.step("Verify smash withholds at 8.5m and fires at 5m", function()
			allure.check_eq("withheld at 8.5m for single enemy", farBlocked, true)
			allure.check_eq("fires ability 127 at 5m close contact", closeFired, true)
		end)
	end)

	allure.step("Verify lssRequireAwakened and nec_siphon_heal_active gates", function()
		local gatedBlast = {
			blueprint = 132,
			lssRequireAwakened = "nec_lightning",
			target = { name = "FindEnemy", distance = 50 },
			lssSimVarMax = { nec_siphon_heal_active = 0 },
		}
		_G.familyManager = { sim_variable = { nec_siphon_heal_active = 88 } }
		local siphonVal = 0
		_G.Squad_GetSimVariable = function(sq, vid) return (sq == rescuerSq and vid == 88) and siphonVal or 0 end
		rescuer.lssAwakening = { done = {} }
		rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = { gatedBlast }, nil, {}
		local preAwakenBlocked = not Survive.Behavior.FireAbilities(rescuer, {}) and #cmd_log == 0

		rescuer.lssAwakening.done["nec_lightning"] = true
		siphonVal = 1
		local siphonBlocked = not Survive.Behavior.FireAbilities(rescuer, {}) and #cmd_log == 0

		siphonVal = 0
		local unlockedFired = Survive.Behavior.FireAbilities(rescuer, {}) and cmd_log[1] and cmd_log[1].abilityId == 132

		allure.step("Verify pre-awakening lock, active siphon block, and unlocked cast", function()
			allure.check_eq("locked before awakening confirmation", preAwakenBlocked, true)
			allure.check_eq("blocked while nec_siphon_heal_active == 1", siphonBlocked, true)
			allure.check_eq("unlocked Lightning Strike (132) fires when siphon == 0", unlockedFired, true)
		end)
	end)

	_G.Squad_GetSimVariable = savedGetSimVar
end)

-- Case 19: Archive-backed donor wargear.scar dispatch (Tau Drone Shield & Marine Grenade/Medkit)
allure.case("archive_donor_wargear_dispatch", {
	name = "Archive donor wargear rules dispatch Tau drone shield and Marine medkit/grenade accurately",
	description = "When executed against a real extracted `data/wargear.scar` donor directory, AI companions dispatch Tau `cmd_drone_shield` per squad without consuming shared recharge rules and prioritize Space Marine `medical_kit` over `frag_grenade_pack` when an injured ally is within heal range.\n\nThis test verifies that:\n\n1. in archive-backed runs (`arg[1]` supplied), two Tau-equipped profiles each execute their own initial drone summon (`119`), combat replacement fires independently, and the source recharge rule keeps `initialUse`;\n2. Space Marine `medical_kit` (`115`) targets the injured nearby ally (`hp=0.25, d=3`) while `frag_grenade_pack` (`121`) fires when the ally is healthy or out of heal range;\n3. in standalone offline runs without `arg[1]`, the archive-only check records a clean skip.\n\n**Technical terms:**\n\n1. `data/wargear.scar` — stock Retribution/Final Stand wargear table loaded when `arg[1]` is supplied.\n2. `cmd_drone_shield` (`119`) — Tau Drone Shield summon ability verified for non-mutating per-squad recharge.",
	epic = "AI Companion & Clone Tactics",
	feature = "Companion Wargear & Behaviour Setup",
	story = "Donor wargear.scar dispatch integration",
	layer = "integration",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	if not (arg and arg[1]) then
		allure.step("Skip archive donor wargear check in standalone mode (no SCAR directory argument)", function()
			allure.check("standalone run without arg[1] skips archive donor verification cleanly", true)
		end)
		return
	end

	p_host.team, p_ai1.team = 3, 3
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local item = "wargear\\wargear\\core\\race_tau\\accessories\\survive\\cmd_drone_shield"
	local gear = "wargear\\wargear\\core\\race_marine\\accessories\\survive\\"
	local grenade, medkit = gear .. "frag_grenade_pack", gear .. "medical_kit"
	local savedItem = wg[item]
	local savedGrenade, savedMedkit = wg[grenade], wg[medkit]

	local env = setmetatable({
		Survive = { data = {} },
		Util_GetAbilityID = function(bp) return valid_abilities[bp] or bp end,
	}, { __index = _G })
	setfenv(assert(loadfile(arg[1] .. "/data/wargear.scar")), env)()
	local donor = assert(env.Survive.data.wargear[item])
	wg[item] = donor

	allure.step("Verify Tau cmd_drone_shield per-squad initial summon and combat replacement", function()
		local states = { { name = "CombatAbilities" }, { name = "NonCombatAbilities", abilityBehavior = "nonCombat" } }
		world_enemies = {}
		for idx, actor in ipairs({ rescuer, ai1_u }) do
			local sq = actor.sgroup.squads[1]
			actor.sgroup.equipped, actor.sgroup.energy, actor.data.abilities = { item }, 100, {}
			actor.requirementData, actor.minionList, actor.data.behaviorList = {}, {}, states
			actor.lssRecovering, actor.lssSuppressOffensive = nil, false
			sq.pos, sq.hp, sq.activeCmd = make_pos(0, 0), 1, nil
			Survive.Unit.SetBehaviors(actor)
			Survive.Unit.AddWargearData(actor)
			Survive.Unit.AddWargearData(actor)
			local abCount = #actor.data.abilities
			actor.behavior.state, cmd_log = "idle", {}
			Survive.Behavior.RunBehaviors(actor)
			local summoned = false
			for _, order in ipairs(cmd_log) do summoned = summoned or order.abilityId == 119 end
			allure.step("Verify Tau actor " .. tostring(idx), function()
				allure.check_eq("ability count == 2", abCount, 2)
				allure.check_eq("initial drone summon fired", summoned, true)
			end)
		end

		rescuer.minionList = {}
		rescuerSq.activeCmd, world_enemies = nil, crowd(4, 1)
		run_unit(rescuer, 2, "combat")
		local combatSummoned = false
		for _, order in ipairs(cmd_log) do combatSummoned = combatSummoned or order.abilityId == 119 end
		allure.step("Verify combat drone replacement and preserved donor initialUse", function()
			allure.check_eq("combat drone replacement fired", combatSummoned, true)
			allure.check_eq("donor initialUse remains true", donor.abilities[1].requirements[1].initialUse, true)
		end)
	end)

	allure.step("Verify Marine medical_kit vs frag_grenade_pack decision matrix", function()
		wg[grenade], wg[medkit] = env.Survive.data.wargear[grenade], env.Survive.data.wargear[medkit]
		rescuer.sgroup.equipped, rescuer.data.abilities = { grenade, medkit }, {}
		Survive.Unit.AddWargearData(rescuer)
		ability_target_rules[115] = { target = "squad", minRange = 0, range = 5 }
		for _, row in ipairs({ { 0.25, 3, 115 }, { 1, 3, 121 }, { 0.25, 25, 121 } }) do
			host_sq.hp, host_sq.pos = row[1], make_pos(row[2], 0)
			rescuerSq.activeCmd, world_enemies = nil, crowd(7, 1)
			for _, ab in ipairs(rescuer.data.abilities) do
				for _, req in ipairs(ab.requirements) do
					if req.name == "RechargeTime" then
						rescuer.requirementData["RechargeTime" .. (req.id or tostring(req))] = world_time
					end
				end
			end
			run_unit(rescuer, 3, "combat")
			local last = cmd_log[#cmd_log] or {}
			allure.step(string.format("Verify ally hp=%.2f dist=%d -> ability %d", row[1], row[2], row[3]), function()
				allure.check_eq("selected abilityId", last.abilityId, row[3])
				if row[3] == 115 then
					allure.check_eq("medkit targets host_sq", last.target and last.target.squads[1], host_sq)
				end
			end)
		end
	end)

	wg[item] = savedItem
	wg[grenade] = savedGrenade
	wg[medkit] = savedMedkit
end)

-- Case 20: Defect #2 — Allied FOW sharing & living Team-0 minion reveal + berserk jerkNPC & dead Squad* pruning
allure.case("allied_fow_sharing_and_dead_squad_pruning", {
	name = "Allied FOW sharing covers Team-0 minions and prunes berserk or dead Nightbringers",
	description = "`EnsureAlliedMinionFow` shares fog of war across Team-0 players and reveals allied minion tanks, tracked Nightbringers, and `allyNPC` turrets, while immediately pruning Nightbringers that flip berserk (`jerkNPC`) or throw `ParmTraits<Squad*>::Pop` when dead.\n\nThis test verifies that:\n\n1. `EnsureAlliedMinionFow` enables FOW sharing (`enable = false`) strictly across Team-0 players;\n2. the periodic FOW tick emits 3 reveals for `minionList` tank, tracked Nightbringer, and `allyNPC` turret;\n3. flipping the Nightbringer to `jerkNPC` drops reveals to 2 and removes `[911]` immediately;\n4. a dead `Squad*` throwing in `Squad_GetGameID` is safely pruned both when `Squad_IsValid` returns `false` and when `Squad_IsValid` is `nil`.\n\n**Technical terms:**\n\n1. `EnsureAlliedMinionFow` — runtime initializer sharing Team-0 vision and starting the minion FOW reveal timer.\n2. `ParmTraits<Squad*>::Pop` — native engine error thrown when a dead `Squad*` handle is passed to `Squad_GetGameID`.",
	epic = "AI Companion & Clone Tactics",
	feature = "Allied Fog of War & Minion Tracking",
	story = "Team-0 minion FOW sharing and berserk/dead pruning",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local rescuer = select(1, create_rescuer())
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedEnableFow = _G.World_EnablePlayerToPlayerFOW
	local savedReveal = _G.FOW_RevealArea
	local savedInterval = _G.Rule_AddInterval
	local savedPlayerSquads = _G.Player_GetSquads
	local savedSquadGetId = _G.Squad_GetGameID
	local savedSquadIsValid = _G.Squad_IsValid

	local fowShares, fowReveals, fowTick = {}, {}, nil
	_G.World_EnablePlayerToPlayerFOW = function(a, b, en)
		table.insert(fowShares, { a = a.id, b = b.id, enable = en })
	end
	_G.FOW_RevealArea = function(x, z, r, dur)
		table.insert(fowReveals, { x = x, z = z, r = r, dur = dur })
	end
	_G.Rule_AddInterval = function(fn, sec) fowTick = fn end

	local p_jerk = { _scartype = ST_PLAYER, id = 9, team = 10001 }
	Survive.data.enemyNPC = p_enemy
	Survive.data.jerkNPC = p_jerk
	Survive.data.allyNPC = p_ally_npc

	local tankPetSq = make_squad(910, p_ally_npc, make_pos(40, 20), 1.0, true)
	rescuer.minionList = { tank = { sgroup = make_sgroup("pet_tank", tankPetSq) } }
	local nbSq = make_squad(911, p_host, make_pos(70, -10), 1.0, true)
	Survive.data.lssTrackedFowSquads = { [911] = { squad = nbSq, radius = 45 } }
	local npcTurret = make_squad(912, p_ally_npc, make_pos(-15, 25), 1.0, true)
	_G.Player_GetSquads = function(p)
		if p == p_ally_npc then return make_sgroup("npc_sq", npcTurret) end
		return make_sgroup("empty", nil)
	end

	allure.step("Initialize allied FOW sharing and verify initial 3 minion/summon reveals", function()
		Survive.Runtime.EnsureAlliedMinionFow()
		local team0Only = true
		for _, call in ipairs(fowShares) do
			if not (call.enable == false and call.a <= 4 and call.b <= 4) then team0Only = false end
		end
		fowReveals = {}
		fowTick()
		allure.attach_json("Initial FOW state", harness.to_json({
			shareCount = #fowShares,
			team0Only = team0Only,
			revealCount = #fowReveals,
		}))
		allure.step("Verify Team-0 FOW sharing and 3 reveals", function()
			allure.check("fowShares >= 2 and fowTick registered", #fowShares >= 2 and fowTick ~= nil)
			allure.check_eq("FOW shared only across Team-0 players", team0Only, true)
			allure.check_eq("reveal count == 3", #fowReveals, 3)
		end)
	end)

	allure.step("Flip Nightbringer to jerkNPC and verify immediate pruning", function()
		nbSq.player = p_jerk
		fowReveals = {}
		fowTick()
		allure.step("Verify reveals drop to 2 and entry 911 is pruned", function()
			allure.check_eq("reveal count == 2", #fowReveals, 2)
			allure.check_eq("lssTrackedFowSquads[911] == nil", Survive.data.lssTrackedFowSquads[911], nil)
		end)
	end)

	allure.step("Prune dead throwing Squad* with and without Squad_IsValid", function()
		local deadNbSq = make_squad(913, p_host, make_pos(55, -20), 0.0, false)
		deadNbSq.dead = true
		_G.Squad_GetGameID = function(sq)
			if sq == deadNbSq then
				error("Invalid Squad* in ParmTraits<Squad*>::Pop. Possibly dead squad passed in function Squad_GetGameID")
			end
			return savedSquadGetId(sq)
		end
		_G.Squad_IsValid = function(id) return id ~= 913 end
		Survive.data.lssTrackedFowSquads = { [913] = { squad = deadNbSq, radius = 45 } }
		fowReveals = {}
		fowTick()
		local countWithIsValid = #fowReveals
		local prunedWithIsValid = Survive.data.lssTrackedFowSquads[913] == nil

		_G.Squad_IsValid = nil
		Survive.data.lssTrackedFowSquads = { [913] = { squad = deadNbSq, radius = 45 } }
		fowReveals = {}
		fowTick()
		local countWithoutIsValid = #fowReveals
		local prunedWithoutIsValid = Survive.data.lssTrackedFowSquads[913] == nil

		allure.step("Verify safe pcall pruning in both Squad_IsValid configurations", function()
			allure.check_eq("reveals == 2 with Squad_IsValid", countWithIsValid, 2)
			allure.check_eq("pruned with Squad_IsValid", prunedWithIsValid, true)
			allure.check_eq("reveals == 2 without Squad_IsValid", countWithoutIsValid, 2)
			allure.check_eq("pruned without Squad_IsValid", prunedWithoutIsValid, true)
		end)
	end)

	_G.World_EnablePlayerToPlayerFOW = savedEnableFow
	_G.FOW_RevealArea = savedReveal
	_G.Rule_AddInterval = savedInterval
	_G.Player_GetSquads = savedPlayerSquads
	_G.Squad_GetGameID = savedSquadGetId
	_G.Squad_IsValid = savedSquadIsValid
end)

-- Case 21: Defect #3 — Unique protector AI summon gates (Looted Tank, Dreadnought, Wraithlord)
allure.case("unique_protector_ai_summon_gates", {
	name = "Unique protector wargear rules gate Looted Tank, Dreadnought, and Wraithlord summons",
	description = "AI companions are prevented from repeatedly casting unique protector summons while a protector (alive or unconscious) is already present or after a once-per-match summon has been used.\n\nThis test verifies that:\n\n1. `commander_tank` enforces `lssOncePerMatchKey = \"ork_looted_tank\"` and `ls_tank_alive == 0`;\n2. both `dreadnought_drop_pod` variants gate `dreadnought_alive == 0` and both `epic_spiritseer` Wraithlord variants gate `eld_wraithlord` + `ls_wraithlord_alive == 0`;\n3. `FireAbilities` blocks tank casting when `ls_tank_alive == 1` OR when `lssCastOnce.ork_looted_tank == true`.\n\n**Technical terms:**\n\n1. `lssOncePerMatchKey` — per-unit cast-once gate stored in `lssCastOnce`.\n2. `lssSimVarMax` — maximum squad simulation variable threshold checked before casting.",
	epic = "AI Companion & Clone Tactics",
	feature = "Mekboy Explosives & Unique Summon Gates",
	story = "Unique protector AI summon gates",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedGetSimVar = _G.Squad_GetSimVariable

	local tankRule = assert(wg["wargear\\wargear\\core\\race_ork\\accessories\\survive\\commander_tank"].abilities[1])
	local dreadRule1 = assert(wg["wargear\\wargear\\core\\race_marine\\accessories\\survive\\dreadnought_drop_pod"].abilities[1])
	local dreadRule2 = assert(wg["wargear\\wargear\\core\\race_marine\\accessories\\survive\\dreadnought_drop_pod"].abilities[2])
	local wraithRules = wg["wargear\\wargear\\core\\race_eldar\\armor\\survive\\new\\epic_spiritseer"].abilities
	local wraithCount = 0
	for _, r in ipairs(wraithRules) do
		if r.lssOncePerMatchKey == "eld_wraithlord" and r.lssSimVarMax and r.lssSimVarMax.ls_wraithlord_alive == 0 then
			wraithCount = wraithCount + 1
		end
	end

	allure.step("Verify wargear rule metadata for Tank, Dreadnought, and Wraithlord", function()
		allure.step("Verify oncePerMatch and simvar gates", function()
			allure.check_eq("tank oncePerMatchKey == ork_looted_tank", tankRule.lssOncePerMatchKey, "ork_looted_tank")
			allure.check_eq("tank lssSimVarMax.ls_tank_alive == 0", tankRule.lssSimVarMax.ls_tank_alive, 0)
			allure.check_eq("dreadnought variant 1 gate == 0", dreadRule1.lssSimVarMax.dreadnought_alive, 0)
			allure.check_eq("dreadnought variant 2 gate == 0", dreadRule2.lssSimVarMax.dreadnought_alive, 0)
			allure.check_eq("both Wraithlord variants gated (count == 2)", wraithCount, 2)
		end)
	end)

	allure.step("Verify FireAbilities blocks tank summon on ls_tank_alive=1 and lssCastOnce", function()
		_G.familyManager = { sim_variable = { ls_tank_alive = 55 } }
		local tankSimVal = 1
		_G.Squad_GetSimVariable = function(sq, vid) return (sq == rescuerSq and vid == 55) and tankSimVal or 0 end
		rescuer.sgroup.equipped, rescuer.data.abilities = {}, { tankRule }
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd, rescuer.sgroup.energy = make_pos(0, 0), 1.0, nil, 100
		world_enemies = { make_squad(920, p_enemy, make_pos(12, 0), 1, true) }

		cmd_log = {}
		local blockedByAlive = not Survive.Behavior.FireAbilities(rescuer, {}) and #cmd_log == 0

		tankSimVal = 0
		rescuer.lssCastOnce = { ork_looted_tank = true }
		local blockedByOnce = not Survive.Behavior.FireAbilities(rescuer, {}) and #cmd_log == 0

		allure.step("Verify runtime refusal for both gates", function()
			allure.check_eq("ls_tank_alive=1 blocks tank summon", blockedByAlive, true)
			allure.check_eq("lssCastOnce blocks second tank summon", blockedByOnce, true)
		end)
	end)

	_G.Squad_GetSimVariable = savedGetSimVar
end)

-- Case 22: Defect #4 — Mekboy 'Uge Kaboom detonation, FF guard, bomb cap, repair & smart ability rules
allure.case("mekboy_kaboom_ff_guard_repair_and_smart_rules", {
	name = "Mekboy kaboom detonation respects friendly-fire radius and cap, grants repair, and validates smart rules",
	description = "An AI Mekboy replaces stock `DetonateExplosives`, detonates LSS/Final Stand bombs when enemies are near without endangering low-HP allies inside the inner 4.5m blast radius, caps planted bombs at 2, receives intrinsic Repair (`209`), and loads smart rules for Haywire, Energy Transfer, Taunt, and Stealth.\n\nThis test verifies that:\n\n1. `InitBehavior` strips stock `DetonateExplosives` from companions;\n2. an LSS bomb near an enemy vehicle detonates while a Final Stand bomb near a `0.25` HP ally (3m) defers, then detonates once the ally moves away;\n3. 2 active bombs block planting a 3rd `huge_kaboom`;\n4. `mekboy_hero` receives intrinsic Repair (`209`);\n5. Haywire (`FindEnemyExcluding`), Energy Transfer (`LowestEnergy`), Taunt (`lssMinHealth == 0.50`), and Tau Stealth (`lssHealthMax == 0.65`) match their contracts.\n\n**Technical terms:**\n\n1. `DetonateExplosives` — stock Mekboy behavior stripped so tactical friendly-fire checks control detonation.\n2. `FindEnemyExcluding` — targeting selector requiring `vehicle` and excluding `carnifex` for Haywire.",
	epic = "AI Companion & Clone Tactics",
	feature = "Mekboy Explosives & Unique Summon Gates",
	story = "Mekboy kaboom friendly-fire guard, cap, repair, and smart rules",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local savedPlayerEntities = _G.Player_GetEntities
	local savedEGroupCount = _G.EGroup_CountSpawned
	local savedEGroupAt = _G.EGroup_GetSpawnedEntityAt
	local savedEntityBp = _G.Entity_GetBlueprintName
	local savedEntityKill = _G.Entity_Kill
	local savedEntityIsType = _G.Entity_IsOfType
	local savedSquadBp = _G.Squad_GetBlueprintName
	local savedSquadCount = _G.Squad_Count
	local savedSquadEntityAt = _G.Squad_EntityAt

	allure.step("Verify stock DetonateExplosives is stripped by InitBehavior", function()
		rescuer.behaviorList = { { name = "CombatAbilities" }, { name = "DetonateExplosives" } }
		Survive.Behavior.InitBehavior(rescuer, 0.1, 1)
		local hasDetonate = false
		for _, b in ipairs(rescuer.behaviorList) do
			if b.name == "DetonateExplosives" then hasDetonate = true end
		end
		allure.step("Verify DetonateExplosives absent", function()
			allure.check_eq("DetonateExplosives stripped", hasDetonate, false)
		end)
	end)

	local activeBombs, killedBombs = {}, {}
	_G.Player_GetEntities = function(p)
		return (p == rescuer.player) and { _scartype = ST_EGROUP, list = activeBombs } or { _scartype = ST_EGROUP, list = {} }
	end
	_G.EGroup_CountSpawned = function(eg) return eg.list and #eg.list or (eg.spawned == false and 0 or 1) end
	_G.EGroup_GetSpawnedEntityAt = function(eg, i) return eg.list[i] end
	_G.Entity_GetBlueprintName = function(e) return e.bp end
	_G.Entity_Kill = function(e) table.insert(killedBombs, e) end
	_G.Entity_IsOfType = function(e, t) return e.types and e.types[t] == true or false end
	_G.Squad_Count = function(s) return 1 end
	_G.Squad_EntityAt = function(s, i) return s end

	allure.step("Verify LSS/LSSFS kaboom friendly-fire radius guard and 2-bomb cap", function()
		local fsBomb = { _scartype = ST_EGROUP, bp = "ebps\\projectiles\\race_ork\\survive\\ork_big_kaboom", pos = make_pos(20, 0) }
		local lssBomb = { _scartype = ST_EGROUP, bp = "ebps\\projectiles\\race_ork\\ork_big_kaboom", pos = make_pos(-20, 0) }
		local vehEnemy = make_squad(930, p_enemy, make_pos(-12, 0), 1, true)
		vehEnemy.types = { vehicle = true }
		world_enemies = { make_squad(931, p_enemy, make_pos(22, 0), 1, true), vehEnemy }
		host_sq.pos, host_sq.hp, host_sq.conscious = make_pos(23, 0), 0.25, true
		activeBombs, killedBombs = { fsBomb, lssBomb }, {}
		run_unit(rescuer, 2, "combat")
		local firstDetonatedCount = #killedBombs
		local firstDetonatedBomb = killedBombs[1]

		host_sq.pos = make_pos(-60, 0)
		activeBombs, killedBombs = { fsBomb }, {}
		run_unit(rescuer, 2, "combat")
		local secondDetonatedCount = #killedBombs
		local secondDetonatedBomb = killedBombs[1]

		local kaboomRule = assert(wg["wargear\\wargear\\core\\race_ork\\accessories\\survive\\huge_kaboom"].abilities[1])
		activeBombs = { fsBomb, lssBomb }
		rescuerSq.pos, rescuer.data.abilities, rescuerSq.activeCmd, cmd_log = make_pos(0, 0), { kaboomRule }, nil, {}
		local capBlocked = not Survive.Behavior.FireAbilities(rescuer, {}) and #cmd_log == 0
		activeBombs = {}

		allure.step("Verify FF deferral, clear detonation, and 2-bomb cap", function()
			allure.check_eq("only LSS bomb detonates initially", firstDetonatedCount, 1)
			allure.check_eq("detonated bomb == lssBomb", firstDetonatedBomb, lssBomb)
			allure.check_eq("LSSFS bomb detonates once ally clears 4.5m", secondDetonatedCount, 1)
			allure.check_eq("detonated bomb == fsBomb", secondDetonatedBomb, fsBomb)
			allure.check_eq("2 active bombs block planting a 3rd", capBlocked, true)
		end)
	end)

	allure.step("Verify Mekboy intrinsic repair injection and smart wargear ability rules", function()
		_G.Squad_GetBlueprintName = function(s) return s == rescuerSq and "sbps\\core\\race_ork\\survive\\mekboy_hero" or "other" end
		rescuer.sgroup.equipped, rescuer.data.abilities, rescuer.behaviorList = {}, {}, {}
		Survive.Unit.AddWargearData(rescuer)
		local hasIntrinsicRepair = false
		for _, ab in ipairs(rescuer.data.abilities) do
			if ab.blueprint == 209 then hasIntrinsicRepair = true end
		end

		local hayRule = assert(wg["wargear\\wargear\\core\\race_eldar\\accessories\\survive\\new\\haywire"].abilities[1])
		local etRule = assert(wg["wargear\\wargear\\core\\race_eldar\\armor\\survive\\new\\epic_spiritseer"].abilities[3])
		local tauntRule = assert(wg["wargear\\wargear\\core\\race_marine\\weapon_melee\\survive\\powersword_hero"].abilities[2])
		local tauStealth = assert(wg["wargear\\wargear\\core\\race_tau\\armor\\survive\\new\\crisis_xv94_stealth"].abilities[1])

		allure.step("Verify intrinsic Repair (209) and 4 smart ability targeting rules", function()
			allure.check_eq("mekboy_hero receives Repair (209)", hasIntrinsicRepair, true)
			allure.check_eq("Haywire selector == FindEnemyExcluding", hayRule.target.name, "FindEnemyExcluding")
			allure.check_eq("Haywire requireTypes[1] == vehicle", hayRule.target.requireTypes[1], "vehicle")
			allure.check_eq("Haywire excludeTypes[1] == carnifex", hayRule.target.excludeTypes[1], "carnifex")
			allure.check_eq("Energy Transfer which == LowestEnergy", etRule.target.which, "LowestEnergy")
			allure.check_eq("Energy Transfer excludeSelf == true", etRule.target.excludeSelf, true)
			allure.check_eq("SM Taunt lssMinHealth == 0.50", tauntRule.lssMinHealth, 0.50)
			allure.check_eq("Tau Stealth lssHealthMax == 0.65", tauStealth.lssHealthMax, 0.65)
		end)
	end)

	_G.Player_GetEntities = savedPlayerEntities
	_G.EGroup_CountSpawned = savedEGroupCount
	_G.EGroup_GetSpawnedEntityAt = savedEGroupAt
	_G.Entity_GetBlueprintName = savedEntityBp
	_G.Entity_Kill = savedEntityKill
	_G.Entity_IsOfType = savedEntityIsType
	_G.Squad_GetBlueprintName = savedSquadBp
	_G.Squad_Count = savedSquadCount
	_G.Squad_EntityAt = savedSquadEntityAt
end)

-- Case 23: Defect #5 (Eldar) — FS new/teleportation_rune, Farseer self-escape, group extraction & 2-step rescue
allure.case("eldar_fs_teleport_rune_rescue_and_escape", {
	name = "Final Stand Eldar teleportation rune supports self-escape, group extraction, and 2-step rescue",
	description = "In Final Stand, `new/teleportation_rune` registers all 4 Eldar armor variants and drives smart tactical teleports: Farseer directional self-escape, withholding group teleports when an ally revives (while personal Warlock teleport still escapes), critical-HP `mad_teleport` clamping, blocking personal `group_teleport` (`204`) from ally extraction, group extraction of threatened rescuers + corpses, fast blink-to-revive, 2-step rescue with Cegorach's Pendant (`0.8x` cooldown), and survival kite-luring.\n\nThis test verifies that:\n\n1. `fsRune` registers 4 armor variants and sets `lssHasTeleportRune = true`;\n2. Farseer (`201`) escapes via directional rally (`>= 18m`), holds group teleport while a healthy ally revives (whereas Warlock `203` still fires), and personal `204` never triggers team extraction;\n3. critical HP (`0.30`) fires `mad_teleport` (`210`) clamped within `22m`;\n4. Farseer group-extracts threatened rescuer + downed ally (`>= 24m`), breaks an active threatened CPR (`lssRevive == nil`) to extract, fast-blinks (`<= 11m`) to a clear downed ally, executes a 2-step contested rescue with Cegorach's Pendant (`4.0s` CD), and kite-lures (`>= 30m`) when pressured.\n\n**Technical terms:**\n\n1. `lssHasTeleportRune` — unit flag enabled by `AddWargearData` for Final Stand `new/teleportation_rune`.\n2. `command_decoy` — Cegorach's Pendant applying `0.8x` cooldown scaling (`5.0s -> 4.0s`).\n3. `lssExtractionUntil` — extraction cooldown guard preventing back-to-back team teleport loops.",
	epic = "AI Companion & Clone Tactics",
	feature = "Eldar & Mobility Hero Escape Tactics",
	story = "Final Stand Eldar teleport rune rescue and escape choreography",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local rescuer, rescuerSq = create_rescuer()
	Survive.players = { { player = p_host, hero = host_u }, { player = p_ai1, hero = rescuer } }

	local fsRune = "wargear\\wargear\\core\\race_eldar\\accessories\\survive\\new\\teleportation_rune"
	local farseerArmor = "wargear\\wargear\\core\\race_eldar\\armor\\survive\\new\\epic_farseer"
	local warlockArmor = "wargear\\wargear\\core\\race_eldar\\armor\\survive\\new\\epic_warlock"
	local cdRune = "wargear\\wargear\\core\\race_eldar\\accessories\\survive\\new\\command_decoy"

	local function startRecharge()
		for _, ab in ipairs(rescuer.data.abilities or {}) do
			Survive.Requirement.Check(rescuer, nil, ab.requirements)
		end
	end

	allure.step("Verify 4 armor variants and Farseer directional self-escape", function()
		rescuer.sgroup.equipped = { fsRune, farseerArmor }
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}
		Survive.Unit.AddWargearData(rescuer)
		local hasRuneFlag = rescuer.lssHasTeleportRune
		rescuer.lssLastSafePos = nil
		host_sq.pos, rescuerSq.pos = make_pos(4, 0), make_pos(0, 0)
		host_sq.hp, rescuerSq.hp, rescuerSq.activeCmd, rescuerSq.moving = 0.90, 0.38, nil, false
		world_enemies = crowd(5, 3)
		run_unit(rescuer, 15, "idle")
		rescuerSq.activeCmd = nil
		run_unit(rescuer, 15, "combat")
		local tpCmd = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then tpCmd = c end end

		allure.step("Verify rune registration and directional rally escape >= 18m", function()
			allure.check("FS teleportation_rune registers 4 armor variants", wg[fsRune] ~= nil and #wg[fsRune].abilities == 4)
			allure.check_eq("lssHasTeleportRune == true", hasRuneFlag, true)
			allure.check("Farseer self-escapes >= 18m via teleport_farseer",
				tpCmd ~= nil and scartype(tpCmd.target) == ST_SCARPOS and harness.distance_xz(rescuerSq.pos, tpCmd.target) >= 18)
		end)
	end)

	allure.step("Verify healthy-ally-reviving block for Farseer vs Warlock personal escape and 204 guard", function()
		host_u.lssRevive = { gid = 999 }
		rescuerSq.hp, rescuerSq.activeCmd, rescuerSq.pos = 0.40, nil, make_pos(0, 0)
		run_unit(rescuer, 10, "combat")
		local farseerBlocked = true
		for _, c in ipairs(cmd_log) do if c.abilityId == 201 then farseerBlocked = false end end

		rescuer.sgroup.equipped = { fsRune, warlockArmor }
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}
		Survive.Unit.AddWargearData(rescuer)
		run_unit(rescuer, 10, "idle")
		rescuerSq.activeCmd = nil
		run_unit(rescuer, 10, "combat")
		local warlockTp = false
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 203 then warlockTp = true end end
		host_u.lssRevive = nil

		-- Critical HP mad_teleport (210)
		local madBlink = {
			blueprint = 210,
			lssMinHealth = 0.50,
			target = { name = "FindEnemy", distance = 22 },
			requirements = { { name = "RechargeTime", min = 5, max = 10 } },
		}
		rescuer.sgroup.equipped = {}
		rescuer.lssHasTeleportRune = nil
		rescuer.lssCastOnce, rescuer.lssNextKiteAt, rescuer.lssRecovering = nil, 0, nil
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = { madBlink }, {}, {}
		Survive.Requirement.Check(rescuer, nil, madBlink.requirements)
		host_sq.pos = make_pos(-45, 0)
		rescuerSq.pos, rescuerSq.hp, rescuerSq.underAttack, rescuerSq.activeCmd = make_pos(0, 0), 0.30, true, nil
		rescuer.sgroup.energy = 100
		world_enemies = { make_squad(940, p_enemy, make_pos(6, 0), 1, true) }
		run_unit(rescuer, 10, "combat")
		local blinkCmd = cmd_log[1]

		-- Personal 204 must not trigger team extraction
		rescuer.sgroup.equipped = { fsRune }
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}
		rescuer.lssRevive, rescuer.lssExtractionUntil = nil, 0
		Survive.Unit.AddWargearData(rescuer)
		run_unit(rescuer, 15, "idle")
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd, rescuerSq.underAttack = make_pos(0, 0), 0.90, nil, false
		host_sq.pos, host_sq.hp, host_sq.conscious = make_pos(8, 0), 0.40, true
		rescuer.lssLastSafePos = make_pos(-35, 0)
		world_enemies = crowd(6, 3)
		run_unit(rescuer, 15, "combat")
		local personal204Blocked = true
		for _, c in ipairs(cmd_log) do if c.abilityId == 204 then personal204Blocked = false end end

		allure.step("Verify Warlock personal escape, mad_teleport range clamp, and 204 exclusion", function()
			allure.check_eq("group teleport_farseer blocked while ally revives", farseerBlocked, true)
			allure.check_eq("personal teleport_warlock (203) still escapes", warlockTp, true)
			allure.check("critical HP mad_teleport (210) clamped <= 22m",
				blinkCmd ~= nil and blinkCmd.cmd == "ability" and blinkCmd.abilityId == 210 and
				scartype(blinkCmd.target) == ST_SCARPOS and harness.distance_xz(rescuerSq.pos, blinkCmd.target) <= 22)
			allure.check_eq("personal Point teleport 204 blocked from team extraction", personal204Blocked, true)
		end)
	end)

	allure.step("Verify group extraction, CPR break extract, fast blink, 2-step Cegorach rescue, and kite-lure", function()
		Survive.players = {
			{ player = p_host, hero = host_u },
			{ player = p_ai1, hero = rescuer },
			{ player = p_ai2, hero = ai2_u },
		}
		rescuer.sgroup.equipped = { fsRune, farseerArmor }
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}
		Survive.Unit.AddWargearData(rescuer)
		run_unit(rescuer, 10, "idle")

		-- D5
		ai2_sq.pos, ai2_sq.hp, ai2_sq.conscious = make_pos(6, 0), 0.10, false
		host_sq.pos, host_sq.hp, host_sq.conscious = make_pos(5, 0), 0.85, true
		host_u.lssRevive = { gid = ai2_sq.id }
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.85, nil
		rescuer.lssLastSafePos, rescuer.lssExtractionUntil, rescuer.sgroup.energy = nil, 0, 100
		world_enemies = crowd(8, 3)
		run_unit(rescuer, 10, "combat")
		local rescueCmd = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then rescueCmd = c end end
		local d5Dist = rescueCmd and scartype(rescueCmd.target) == ST_SCARPOS and harness.distance_xz(ai2_sq.pos, rescueCmd.target) or 0
		host_u.lssRevive = nil
		startRecharge()

		-- D6
		rescuer.lssRevive = { gid = ai2_sq.id, squad = ai2_sq, startedAt = world_time, lastIssuedAt = world_time }
		rescuerSq.activeCmd, rescuer.lssExtractionUntil = SQUADSTATEID_Ability, 0
		ai2_sq.pos, ai2_sq.conscious = make_pos(4, 0), false
		host_sq.pos, host_sq.hp, host_sq.conscious = make_pos(80, 0), 0.90, true
		world_enemies = crowd(6, 2)
		run_unit(rescuer, 10, "combat")
		local channelExtract = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then channelExtract = c end end
		local reviveClearedOnExtract = rescuer.lssRevive == nil
		local d6Dist = channelExtract and harness.distance_xz(ai2_sq.pos, channelExtract.target) or 0
		startRecharge()

		-- D7
		ai2_sq.conscious = true
		run_unit(rescuer, 10, "idle")
		ai2_sq.pos, ai2_sq.conscious = make_pos(70, 0), false
		host_sq.pos, host_sq.conscious = make_pos(0, 0), true
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd, rescuer.lssExtractionUntil = make_pos(0, 0), 0.90, nil, 0
		world_enemies = { make_squad(950, p_enemy, make_pos(-40, 0), 1, true) }
		run_unit(rescuer, 1, "combat")
		local blinkBody = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then blinkBody = c end end
		local d7Dist = blinkBody and harness.distance_xz(ai2_sq.pos, blinkBody.target) or 999

		-- D8
		rescuer.sgroup.equipped = { fsRune, farseerArmor, cdRune }
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}
		rescuer.lssRevive, rescuer.lssExtractionUntil = nil, 0
		Survive.Unit.AddWargearData(rescuer)
		ai2_sq.conscious = true
		run_unit(rescuer, 1, "idle")
		ai2_sq.pos, ai2_sq.conscious = make_pos(65, 0), false
		host_sq.pos, host_sq.conscious = make_pos(-15, 0), true
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.90, nil
		rescuer.sgroup.energy = 60
		world_enemies = { make_squad(951, p_enemy, make_pos(73, 0), 1, true), make_squad(952, p_enemy, make_pos(74, 0), 1, true) }
		run_unit(rescuer, 4.2, "combat")
		local step1 = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then step1 = c end end
		local step1BodyDist = step1 and harness.distance_xz(step1.target, ai2_sq.pos) or 999
		local step1EnemyDist = step1 and harness.distance_xz(step1.target, make_pos(73, 0)) or 0
		startRecharge()
		rescuerSq.pos, rescuerSq.activeCmd, rescuer.lssExtractionUntil = step1.target, nil, 0
		run_unit(rescuer, 4.2, "combat")
		local step2 = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then step2 = c end end
		local step2EnemyDist = step2 and harness.distance_xz(step2.target, make_pos(73, 0)) or 0
		startRecharge()

		-- D9
		ai2_sq.pos, ai2_sq.conscious = make_pos(50, 0), false
		host_sq.pos, host_sq.conscious = make_pos(-40, 0), true
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.65, nil
		rescuer.lssLastSafePos, rescuer.lssExtractionUntil = nil, 0
		world_enemies = { make_squad(953, p_enemy, make_pos(6, 0), 1, true), make_squad(954, p_enemy, make_pos(7, 0), 1, true) }
		run_unit(rescuer, 5, "combat")
		local kiteTp = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 201 then kiteTp = c end end
		local d9Dist = kiteTp and harness.distance_xz(kiteTp.target, make_pos(6, 0)) or 0

		allure.step("Verify D5-D9 group rescue, fast blink, 2-step Cegorach rescue, and kite-lure", function()
			allure.check("D5: group-teleports threatened rescuer + downed ally >= 24m",
				rescueCmd ~= nil and scartype(rescueCmd.target) == ST_SCARPOS and d5Dist >= 24)
			allure.check("D6: breaks CPR under threat to group-extract >= 24m",
				channelExtract ~= nil and reviveClearedOnExtract and d6Dist >= 24)
			allure.check("D7: fast blink within 11m of clear distant downed ally",
				blinkBody ~= nil and d7Dist <= 11)
			allure.check("D8 Step 1: 4.0s CD safe-edge blink near contested body",
				step1 ~= nil and step1BodyDist <= 11 and step1EnemyDist >= 7)
			allure.check("D8 Step 2: 4.0s CD group-extract >= 24m from enemies",
				step2 ~= nil and step2EnemyDist >= 24)
			allure.check("D9: kite-lure teleport >= 30m away from attackers",
				kiteTp ~= nil and d9Dist >= 30)
		end)
	end)
end)

-- Case 24: Defect #5 (Mobility Heroes) — Chaos Raptor, Tau intrinsic jetpack & Necron Phase Shifter
allure.case("mobility_heroes_raptor_tau_and_phase_shifter", {
	name = "Chaos Raptor, Tau Commander, and Necron Phase Shifter balance escape and rescue mobility",
	description = "Non-Farseer mobility heroes adapt their movement abilities to their cooldown budgets: Chaos Raptors (`218`) and Tau Commanders (`222` via `ls_tau_load_meter`) jump to safety when outnumbered/low-HP or toward clear distant downed allies, whereas long-cooldown Necron Phase Shifter (`129`, 75s CD) is conserved during safe corpse travel and spent only on critical survival escapes.\n\nThis test verifies that:\n\n1. `armor_undivided_mobile` registers `raptors\\jump_player` (`218`), escapes within `39m` when outnumbered at `0.50` HP, and jumps toward a clear distant downed ally;\n2. Tau `commander_hero` (`ls_tau_load_meter == 4`) receives intrinsic `jump_light` (`222`), never burns it offensively at full HP, escapes at `0.40` HP, and jumps toward a clear distant downed ally;\n3. Necron Phase Shifter (`129`) is conserved during clear-body travel and aborts a revive walk to fire on critical `0.25` HP danger.\n\n**Technical terms:**\n\n1. `raptors\\jump_player` (`218`) — Chaos Raptor mobility jump ability.\n2. `jump_light` (`222`) / `ls_tau_load_meter` — intrinsic Tau Commander jetpack variant selected by load meter.\n3. `nec_phase_shifter` (`129`) — 75s cooldown Necron survival teleport (`rescueOk = false`).",
	epic = "AI Companion & Clone Tactics",
	feature = "Eldar & Mobility Hero Escape Tactics",
	story = "Raptor, Tau jetpack, and Necron Phase Shifter mobility policies",
	layer = "integration",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_tactics_state()
	local rescuer, rescuerSq = create_rescuer(true)
	Survive.players = {
		{ player = p_host, hero = host_u },
		{ player = p_ai1, hero = rescuer },
		{ player = p_ai2, hero = ai2_u },
	}

	local savedSquadBp = _G.Squad_GetBlueprintName
	local savedGetSimVar = _G.Squad_GetSimVariable

	local function startRecharge()
		for _, ab in ipairs(rescuer.data.abilities or {}) do
			Survive.Requirement.Check(rescuer, nil, ab.requirements)
		end
	end

	allure.step("Verify Chaos Raptor jump_player escape and clear-body rescue jump", function()
		local raptorWg = "wargear\\wargear\\core\\race_chaos\\armor\\survive\\champ\\armor_undivided_mobile"
		rescuer.sgroup.equipped = { raptorWg }
		rescuer.lssHasTeleportRune, rescuer.lssExtractionUntil = nil, 0
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}
		Survive.Unit.AddWargearData(rescuer)
		Survive.Requirement.Check(rescuer, nil, rescuer.data.abilities[1].requirements)
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.50, nil
		ai2_sq.pos, ai2_sq.conscious = make_pos(-30, 0), true
		host_sq.pos, host_sq.conscious = make_pos(-30, 0), true
		world_enemies = crowd(6, 3)
		run_unit(rescuer, 10, "combat")
		local raptorEsc = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 218 then raptorEsc = c end end
		startRecharge()

		ai2_sq.pos, ai2_sq.conscious = make_pos(60, 0), false
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.85, nil
		host_sq.pos, host_sq.conscious = make_pos(0, 0), true
		world_enemies = { make_squad(960, p_enemy, make_pos(-40, 0), 1, true) }
		run_unit(rescuer, 10, "combat")
		local raptorResc = nil
		for _, c in ipairs(cmd_log) do if c.cmd == "ability" and c.abilityId == 218 then raptorResc = c end end

		allure.step("Verify Raptor wargear rule, escape jump, and rescue jump", function()
			allure.check("armor_undivided_mobile registers jump_player (218)",
				wg[raptorWg] ~= nil and wg[raptorWg].abilities[1].blueprint == 218)
			allure.check("outnumbered Raptor escapes <= 39m",
				raptorEsc ~= nil and harness.distance_xz(rescuerSq.pos, raptorEsc.target) <= 39)
			allure.check("Raptor jumps toward clear distant downed ally <= 39m",
				raptorResc ~= nil and raptorResc.target.x > 0 and harness.distance_xz(rescuerSq.pos, raptorResc.target) <= 39)
		end)
	end)

	allure.step("Verify Tau Commander intrinsic jetpack (jump_light = 222)", function()
		_G.Squad_GetBlueprintName = function(s) return s == rescuerSq and "sbps\\core\\race_tau\\survive\\commander_hero" or "other" end
		_G.familyManager = { sim_variable = { ls_tau_load_meter = 77 } }
		_G.Squad_GetSimVariable = function(sq, vid) return (sq == rescuerSq and vid == 77) and 4 or 0 end
		rescuer.sgroup.equipped, rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = {}, {}, {}, {}
		ai2_sq.conscious = true
		Survive.Unit.AddWargearData(rescuer)
		local hasTauLight = false
		for _, ab in ipairs(rescuer.data.abilities) do
			if ab.blueprint == 222 then hasTauLight = true end
			Survive.Requirement.Check(rescuer, nil, ab.requirements)
		end

		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 1.0, nil
		world_enemies = { make_squad(961, p_enemy, make_pos(20, 0), 1, true) }
		run_unit(rescuer, 10, "combat")
		local fullHpNoJet = true
		for _, c in ipairs(cmd_log) do if c.abilityId == 222 then fullHpNoJet = false end end

		host_sq.pos = make_pos(-50, 0)
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.40, nil
		world_enemies = { make_squad(962, p_enemy, make_pos(6, 0), 1, true) }
		run_unit(rescuer, 10, "combat")
		local tauEscCmd = cmd_log[1]
		startRecharge()

		ai2_sq.pos, ai2_sq.conscious = make_pos(55, 0), false
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.85, nil
		world_enemies = { make_squad(963, p_enemy, make_pos(-40, 0), 1, true) }
		run_unit(rescuer, 10, "combat")
		local tauRescCmd = cmd_log[1]

		allure.step("Verify Tau intrinsic rule, full-HP restraint, low-HP escape, and rescue jump", function()
			allure.check_eq("commander_hero receives jump_light (222)", hasTauLight, true)
			allure.check_eq("full-HP Tau does not burn jetpack offensively", fullHpNoJet, true)
			allure.check("low-HP Tau escapes with ability 222", tauEscCmd ~= nil and tauEscCmd.abilityId == 222)
			allure.check("Tau jumps toward clear distant downed ally",
				tauRescCmd ~= nil and tauRescCmd.abilityId == 222 and tauRescCmd.target.x > 0)
		end)
	end)

	allure.step("Verify Necron Phase Shifter (129) conservation vs critical survival escape", function()
		_G.Squad_GetBlueprintName = savedSquadBp
		local phaseAb = {
			blueprint = 129,
			lssDefensive = true,
			target = { name = "FindSafeEscapePosition", distance = 50 },
			requirements = { { name = "RechargeTime", min = 75, max = 75 } },
		}
		rescuer.sgroup.equipped, rescuer.lssHasTeleportRune = {}, nil
		rescuer.data.abilities, rescuer.recharge, rescuer.requirementData = { phaseAb }, {}, {}
		Survive.Requirement.Check(rescuer, nil, phaseAb.requirements)
		world_time = world_time + 80
		ai2_sq.pos, ai2_sq.conscious = make_pos(55, 0), false
		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.85, nil
		world_enemies = { make_squad(964, p_enemy, make_pos(-40, 0), 1, true) }
		run_unit(rescuer, 1, "combat")
		local conservedForCorpse = true
		for _, c in ipairs(cmd_log) do if c.abilityId == 129 then conservedForCorpse = false end end

		rescuerSq.pos, rescuerSq.hp, rescuerSq.activeCmd = make_pos(0, 0), 0.25, nil
		host_sq.pos = make_pos(-40, 0)
		world_enemies = { make_squad(965, p_enemy, make_pos(6, 0), 1, true) }
		run_unit(rescuer, 1, "combat")
		local criticalEscCmd = cmd_log[1]

		allure.step("Verify Phase Shifter conserved on corpse travel and used at 0.25 HP", function()
			allure.check_eq("Phase Shifter (129) conserved during clear-body travel", conservedForCorpse, true)
			allure.check("Phase Shifter fires at 0.25 HP and clears lssRevive",
				criticalEscCmd ~= nil and criticalEscCmd.abilityId == 129 and rescuer.lssRevive == nil)
		end)
	end)

	_G.Squad_GetBlueprintName = savedSquadBp
	_G.Squad_GetSimVariable = savedGetSimVar
end)

print("ai_companion_tactics_lua_test: ALL PASSED")
