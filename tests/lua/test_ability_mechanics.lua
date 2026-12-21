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

local ability_runtime_path = root_dir .. "/assets/shared/scar/ability_runtime.scar"
local ability_targeting_path = root_dir .. "/assets/shared/scar/ability_targeting.scar"
local mission_runtime_path = root_dir .. "/assets/final_stand/scar/final_stand_mission_runtime.scar"
local tactics_path = root_dir .. "/assets/shared/scar/ai_companion_tactics.scar"

harness.init_scar_constants({ filter_keep = 1, filter_remove = 2 })
harness.install_scartype()

local make_pos = harness.make_pos
local world_time = 20.0
harness.install_basic_world(function() return world_time end)

local base_world_rand = _G.World_GetRand
function _G.World_GetRand(a, b)
	assert(type(a) == "number" and type(b) == "number" and a <= b, "invalid World_GetRand bounds")
	return base_world_rand(a, b)
end

local cmd_log = {}
local camera_targets = {}
local granted_abilities = {}
local opened_gates = {}
local search_destroy_fallback_calls = 0

local valid_abilities = {}
local next_ab_id = 1000
local function reg_ab(bp)
	if valid_abilities[bp] == nil then
		next_ab_id = next_ab_id + 1
		valid_abilities[bp] = next_ab_id
	end
	return valid_abilities[bp]
end

local all_ability_paths = {
	"ability\\core\\race_chaos\\survive\\chaos_fissures_scar",
	"ability\\core\\race_chaos\\survive\\fireball_bounce",
	"ability\\core\\race_eldar\\survive\\confuse_scar",
	"ability\\core\\race_chaos\\survive\\consume_narcissist",
	"ability\\core\\race_chaos\\survive\\consume_doppelganger",
	"ability\\core\\race_chaos\\survive\\tzeentch\\warpfire_nofavour",
	"ability\\core\\race_chaos\\survive\\tzeentch\\warpfire",
	"ability\\core\\race_chaos\\survive\\khorne\\buff_bolter",
	"ability\\core\\race_chaos\\survive\\khorne\\khorne_bolter",
	"ability\\core\\race_chaos\\survive\\penetrating_shot",
	"ability\\core\\race_chaos\\survive\\penetrating_shot_khorne",
	"ability\\core\\race_chaos\\orb_power",
	"ability\\core\\race_chaos\\orb_power_khorne",
	"ability\\core\\race_chaos\\survive\\slaanesh\\lash_of_submission",
	"ability\\core\\race_chaos\\survive\\life_drain_hero",
	"ability\\core\\race_chaos\\life_drain_hero",
	"ability\\core\\race_chaos\\survive\\summon_doppelganger",
	"ability\\core\\race_chaos\\survive\\summon_doppelganger_advanced_workaround",
	"ability\\core\\race_chaos\\survive\\summon_doppelganger_slaanesh",
	"ability\\core\\race_chaos\\survive\\summon_doppelganger_khorne",
	"ability\\core\\race_marine\\survive\\drop_pod_dreadnought",
	"ability\\core\\race_marine\\survive\\drop_pod_dreadnought_mortis",
	"ability\\core\\race_marine\\dread_heal",
	"ability\\core\\race_marine\\orbital_bombardment",
	"ability\\core\\race_marine\\survive\\techmarine\\orbital_bombardment_no_range",
	"ability\\core\\race_marine\\heal_short_range",
	"ability\\core\\race_marine\\heal_apothecary",
	"ability\\core\\race_marine\\ressurection",
	"ability\\core\\race_marine\\survive\\apothecary\\ressurection_apothecary",
	"ability\\core\\race_marine\\survive\\stimpack",
	"ability\\core\\race_marine\\survive\\apothecary\\stimpack_apothecary",
	"ability\\core\\race_marine\\survive\\weaponskill\\stun_grenade",
	"ability\\core\\race_marine\\survive\\weaponskill\\plasma_grenade",
	"ability\\core\\race_marine\\survive\\apothecary\\ls_combi_dot_aoe_toxingrenade",
	"ability\\core\\race_marine\\survive\\techmarine\\ls_combi_debuff_aoe_empgrenade",
	"ability\\core\\race_marine\\jump",
	"ability\\core\\race_marine\\jump_upgraded",
	"ability\\core\\race_marine\\survive\\teleport_mk3",
	"ability\\core\\race_marine\\survive\\teleport_mk3_upgraded",
	"ability\\core\\race_marine\\survive\\techmarine\\repair",
	"ability\\core\\race_eldar\\survive\\summon_wraithlord_melee",
	"ability\\core\\race_eldar\\survive\\summon_wraithlord_ranged",
	"ability\\core\\race_eldar\\entangle",
	"ability\\core\\race_eldar\\new\\spiritseer\\heal",
	"ability\\core\\race_eldar\\survive\\eld_damage_aoe_destructor",
	"ability\\core\\race_imperial_guard\\survive\\basilisk_barrage",
	"ability\\core\\race_imperial_guard\\survive\\basilisk_barrage_up",
	"ability\\core\\race_imperial_guard\\survive\\valk_bunker",
	"ability\\core\\race_imperial_guard\\survive\\valk_bunker_up",
	"ability\\core\\race_imperial_guard\\survive\\drop_turret_heavy_bolter",
	"ability\\core\\race_imperial_guard\\survive\\drop_turret_multilaser",
	"ability\\core\\race_imperial_guard\\survive\\drop_turret_missile",
	"ability\\core\\race_imperial_guard\\survive\\valk_reinforce",
	"ability\\core\\race_imperial_guard\\survive\\increase_damage_single_target",
	"ability\\core\\race_imperial_guard\\survive\\taunt_target",
	"ability\\core\\race_imperial_guard\\survive\\repair_vehicle",
	"ability\\core\\race_imperial_guard\\survive\\global_valk_bombing_run",
	"ability\\core\\race_ork\\survive\\target_stab",
	"ability\\core\\race_ork\\prox_mine_debilitating",
	"ability\\core\\race_ork\\prox_mine_scatter",
	"ability\\core\\race_ork\\survive\\global_dakka_run",
	"ability\\core\\race_finalstand_warboss\\survive\\warboss_shockwave",
	"ability\\core\\race_tau\\survive\\jump",
	"ability\\core\\race_tau\\survive\\photon_grenade",
	"ability\\core\\race_tau\\survive\\photon_grenade_emp",
	"ability\\core\\race_tau\\survive\\drone_gun",
	"ability\\core\\race_tau\\survive\\drone_gun_protector",
	"ability\\core\\race_tau\\survive\\drone_marker",
	"ability\\core\\race_tau\\survive\\drone_marker_protector",
	"ability\\core\\race_tau\\survive\\drone_shield",
	"ability\\core\\race_tau\\survive\\drone_shield_protector",
	"ability\\core\\race_tau\\survive\\snare_mine",
	"ability\\core\\race_tau\\survive\\snare_mine_marker",
	"ability\\core\\race_tau\\survive\\aa_missile",
	"ability\\core\\race_tau\\survive\\frag_missile",
	"ability\\core\\race_tau\\survive\\skyray_barrage",
	"ability\\core\\race_tau\\survive\\mark_target",
	"ability\\core\\race_tau\\survive\\self_destruct_self",
	"ability\\core\\race_tyranid\\survive\\stun_smash",
	"ability\\core\\race_tyranid\\stun_smash",
	"ability\\core\\race_tyranid\\survive\\summon_hormagaunt",
	"ability\\core\\race_tyranid\\horrify",
	"ability\\core\\race_necron\\survive\\nec_phylactory",
	"ability\\core\\race_necron\\survive\\nec_area_siphon_heal",
	"ability\\core\\race_necron\\survive\\nec_mindshackle_scarabs",
	"ability\\core\\race_necron\\survive\\nec_resurrection_orb",
	"ability\\core\\race_necron\\survive\\nec_solar_flare",
	"ability\\core\\race_necron\\survive\\upgrade\\summon_warriors",
	"ability\\core\\race_necron\\survive\\summon_warriors",
	"ability\\core\\race_necron\\survive\\wep_aoe_toggle",
	"ability\\core\\race_necron\\survive\\awoken\\wep_aoe_toggle",
	"ability\\core\\race_necron\\survive\\awoken\\nightmare",
	"ability\\core\\race_ork\\survive\\scar_teleport",
	"ability\\core\\race_ork\\survive\\leaky_mine",
	"ability\\core\\race_ork\\survive\\tank_move_to_location",
	"ability\\core\\race_ork\\survive\\tank_cast_boomshot",
	"ability\\core\\race_imperial_guard\\survive\\chimera_move_to_location",
}
for _, bp in ipairs(all_ability_paths) do reg_ab(bp) end

local p_host = { _scartype = ST_PLAYER, id = 1, team = 0, human = true }
local p_ai1 = { _scartype = ST_PLAYER, id = 2, team = 0, human = false }
local p_ai2 = { _scartype = ST_PLAYER, id = 3, team = 0, human = false }
local p_ally_npc = { _scartype = ST_PLAYER, id = 4, team = 0, human = false }
local p_enemy = { _scartype = ST_PLAYER, id = 5, team = 1, human = false }
local p_jerk = { _scartype = ST_PLAYER, id = 6, team = 2, human = false }
local world_players = { p_host, p_ai1, p_ai2, p_ally_npc, p_enemy, p_jerk }
local world_squads = {}
local world_entities = {}

function _G.World_GetPlayerCount() return #world_players end
function _G.World_GetPlayerAt(i) return world_players[i] end
function _G.Misc_IsHumanPlayer(p) return p ~= nil and p.human == true end
function _G.Player_GetTeam(p) return p ~= nil and p.team or 0 end
function _G.Player_GetID(p) return p ~= nil and p.id or -1 end
function _G.Player_GetTeamColourName(p) return "colour_" .. tostring(Player_GetID(p)) end
function _G.Player_GrantAbility(p, abId)
	local pid = Player_GetID(p)
	granted_abilities[pid] = granted_abilities[pid] or {}
	table.insert(granted_abilities[pid], abId)
end
function _G.Util_GetAbilityID(bp) return assert(valid_abilities[bp], "missing ability: " .. tostring(bp)) end
function _G.Util_GetUpgradeID(bp) return bp end
function _G.Misc_GetAbilityEnergyCost() return 10 end

local function make_squad(id, player, pos, hp, conscious, bp, types)
	local sq = {
		_scartype = ST_SQUAD,
		id = id,
		player = player,
		pos = pos or make_pos(0, 0),
		hp = hp or 1.0,
		hpMax = 1000,
		conscious = (conscious ~= false),
		bp = bp or "sbps\\core\\generic_unit",
		activeCmd = SQUADSTATEID_Idle,
		moving = false,
		upgrades = {},
	}
	local ent = {
		_scartype = ST_ENTITY,
		id = id * 100 + 1,
		squad = sq,
		player = player,
		simvars = {},
		types = types or { unit = true, infantry = true },
	}
	sq.entities = { ent }
	return sq
end

local function make_sgroup(name, ...)
	return { _scartype = ST_SGROUP, name = name, squads = { ... } }
end

local function make_egroup(name, ...)
	return { _scartype = ST_EGROUP, name = name, entities = { ... } }
end

local created_sgroups = {}
local function record_sgroup(sg)
	table.insert(created_sgroups, sg)
	return sg
end
function _G.SGroup_Create(name) return record_sgroup(make_sgroup(name or "")) end
local named_sgroups = {}
function _G.SGroup_CreateIfNotFound(name)
	if named_sgroups[name] == nil then
		named_sgroups[name] = record_sgroup(make_sgroup(name))
	end
	return named_sgroups[name]
end
function _G.SGroup_CreateReplaceIfFound(name)
	local sg = SGroup_CreateIfNotFound(name)
	sg.squads = {}
	return sg
end
function _G.SGroup_FromName(name) return named_sgroups[name] end
function _G.SGroup_Clear(sg) sg.squads = {} end
function _G.SGroup_Add(sg, sq) table.insert(sg.squads, sq) end
function _G.SGroup_Remove(sg, sq)
	for i = #sg.squads, 1, -1 do if sg.squads[i] == sq then table.remove(sg.squads, i) end end
end
function _G.SGroup_CountSpawned(sg) return sg ~= nil and #sg.squads or 0 end
function _G.SGroup_GetSpawnedSquadAt(sg, i) return sg.squads[i] end
function _G.SGroup_GetRandomSpawnedSquad(sg) return sg.squads[1] end
function _G.SGroup_GetAvgHealth(sg) return (sg.squads[1] and sg.squads[1].hp) or 1.0 end
function _G.SGroup_GetEnergy() return 100.0 end
function _G.SGroup_IsMoving(sg) return sg.squads[1] and sg.squads[1].moving or false end
function _G.SGroup_IsDoingAbility() return false end
function _G.SGroup_IsDoingAttack() return false end
function _G.SGroup_DestroyAllSquads(sg) sg.squads = {} end
function _G.SGroup_GetEquippedWargearCount(sg) return (sg and sg.equipped and #sg.equipped) or 0 end
function _G.SGroup_GetEquippedWargear(sg, i) return sg and sg.equipped and sg.equipped[i] or nil end

local last_attacker_by_sg = {}
local attack_targets_by_sq = {}
function _G.SGroup_GetLastAttacker(sg, out)
	if last_attacker_by_sg[sg] ~= nil then SGroup_Add(out, last_attacker_by_sg[sg]) end
end
function _G.Squad_GetAttackTargets(sq, out)
	if attack_targets_by_sq[sq] ~= nil then SGroup_Add(out, attack_targets_by_sq[sq]) end
end

local named_egroups = {}
local created_egroups = {}
function _G.EGroup_Create(name)
	local eg = make_egroup(name or "")
	table.insert(created_egroups, eg)
	return eg
end
function _G.EGroup_CreateIfNotFound(name)
	if named_egroups[name] == nil then
		named_egroups[name] = make_egroup(name)
		table.insert(created_egroups, named_egroups[name])
	end
	return named_egroups[name]
end
function _G.EGroup_Clear(eg) eg.entities = {} end
function _G.EGroup_FromName(name) return named_egroups[name] end
function _G.EGroup_Add(eg, ent) table.insert(eg.entities, ent) end
function _G.EGroup_CountSpawned(eg) return eg ~= nil and #eg.entities or 0 end
function _G.EGroup_GetSpawnedEntityAt(eg, i) return eg.entities[i] end

function _G.Util_CreateGroup(name, sq)
	if scartype(sq) == ST_ENTITY then sq = sq.squad end
	if type(name) == "string" and name ~= "" then
		local sg = SGroup_CreateIfNotFound(name)
		SGroup_Clear(sg)
		if sq ~= nil then SGroup_Add(sg, sq) end
		return sg
	end
	return record_sgroup(make_sgroup(name, sq))
end
function _G.Util_GroupDelete(sg)
	if type(sg) == "table" then
		sg.deleted = true
		if type(sg.name) == "string" and named_sgroups[sg.name] == sg then
			named_sgroups[sg.name] = nil
		end
	end
end
local anim_log = {}
function _G.Util_SetAnimatorAction(sg, action)
	table.insert(anim_log, { sg = sg, action = action })
end
function _G.Util_GetRandomPosition(obj, dist)
	local p = Util_GetPosition(obj)
	return make_pos((p.x or 0) + 1, (p.z or 0) + 1)
end
function _G.Util_GetPosition(obj)
	if obj == nil then return make_pos(0, 0) end
	if obj._scartype == ST_SCARPOS then return obj end
	if obj._scartype == ST_SGROUP and obj.squads[1] then return obj.squads[1].pos end
	if obj._scartype == ST_ENTITY and obj.squad then return obj.squad.pos end
	return obj.pos or make_pos(0, 0)
end
function _G.SGroup_GetPosition(sg) return Util_GetPosition(sg) end
function _G.Util_GetPlayerOwner(obj)
	if obj == nil then return nil end
	if obj._scartype == ST_SGROUP and obj.squads[1] then return obj.squads[1].player end
	return obj.player
end
function _G.Util_GetTeam(sg) return Player_GetTeam(Util_GetPlayerOwner(sg)) end
function _G.Util_GetActiveSquadCommand(sg) return sg.squads[1] and sg.squads[1].activeCmd or SQUADSTATEID_Idle end
function _G.Squad_GetGameID(sq) return sq.id end
function _G.Squad_Count(sq) return sq ~= nil and #sq.entities or 0 end
function _G.Squad_EntityAt(sq, idx) return sq and sq.entities[(idx or 0) + 1] end
function _G.Squad_IsValid() return true end
function _G.Squad_IsAnyConscious(sq) return sq.conscious ~= false end
function _G.Squad_GetBlueprintName(sq) return sq.bp end
function _G.Squad_GetHealth(sq) return sq.hp * (sq.hpMax or 1000) end
function _G.Squad_GetHealthMax(sq) return sq.hpMax or 1000 end
function _G.Squad_HasUpgrade(sq, upg) return sq.upgrades and sq.upgrades[upg] == true or false end
function _G.Entity_GetGameID(e) return e.id end
function _G.Entity_IsValid() return true end
function _G.Entity_GetSquad(e) return e.squad end
function _G.Entity_IsOfType(e, t) return e ~= nil and e.types ~= nil and e.types[t] == true end
function _G.Entity_GetSimVariable(e, id) return (e and e.simvars and e.simvars[id]) or 0 end
function _G.Entity_GetHealth(e) return (e.hp or (e.squad and e.squad.hp) or 1.0) * 1000 end
function _G.Entity_GetHealthMax() return 1000 end

function _G.Player_GetSquads(p)
	local sg = make_sgroup("p_" .. tostring(Player_GetID(p)))
	for _, sq in ipairs(world_squads) do
		if sq.player == p then table.insert(sg.squads, sq) end
	end
	return sg
end
function _G.Team_GetAllSquadsNearMarker(team, sg, pos, dist)
	for _, sq in ipairs(world_squads) do
		if Player_GetTeam(sq.player) == team and World_DistancePointToPoint(pos, sq.pos) <= dist then
			table.insert(sg.squads, sq)
		end
	end
end
function _G.Team_GetAllEntitiesNearMarker(team, eg, pos, dist)
	for _, ent in ipairs(world_entities) do
		if Player_GetTeam(ent.player) == team and World_DistancePointToPoint(pos, Util_GetPosition(ent)) <= dist then
			table.insert(eg.entities, ent)
		end
	end
end

function _G.Camera_SetTarget(t, q) table.insert(camera_targets, t) end
function _G.Camera_MoveToDefaultAngle() end
function _G.Rule_AddOneShot(fn) table.insert(cmd_log, { cmd = "oneshot", fn = fn }) end
function _G.Util_CreateSquadsAtMarker(player, sg, bp, pos)
	table.insert(cmd_log, { cmd = "create_squad", player = player, bp = bp })
	sg.squads[1] = make_squad(9900, player, pos)
end
function _G.Cmd_Ability(sg, id, target, queued)
	table.insert(cmd_log, { cmd = "ability", sg = sg, abilityId = id, target = target, queued = queued })
end
function _G.Cmd_PlayerAbilityPos(player, id, pos)
	table.insert(cmd_log, { cmd = "player_ability_pos", player = player, abilityId = id, pos = pos })
end
function _G.Cmd_Move(sg, pos) table.insert(cmd_log, { cmd = "move", sg = sg, pos = pos }) end
function _G.Cmd_Attack(sg, target) table.insert(cmd_log, { cmd = "attack", sg = sg, target = target }) end
function _G.Cmd_AttackMove(sg, pos) table.insert(cmd_log, { cmd = "attackmove", sg = sg, pos = pos }) end
function _G.Cmd_StopSquads(sg) table.insert(cmd_log, { cmd = "stop", sg = sg }) end
function _G.Cmd_RetreatToLocation(sg, pos) table.insert(cmd_log, { cmd = "retreat", sg = sg, pos = pos }) end
function _G.Cmd_SquadAbilityPos(sg, id, pos, queued)
	table.insert(cmd_log, { cmd = "squad_ability_pos", sg = sg, abilityId = id, pos = pos, queued = queued })
end
function _G.Squad_Teleport(sq, pos)
	table.insert(cmd_log, { cmd = "teleport", sq = sq, pos = pos })
end
function _G.Cmd_SquadUpgrade() end
local attr_kills_log = {}
function _G.Survive_SetAttributeKills(owner, minion, enable)
	table.insert(attr_kills_log, { owner = owner, minion = minion, enable = enable })
end
function _G.Survive_SetAnimatorState() end

_G.familyManager = {
	sim_variable = {
		armor_enhancer = "armor_enhancer",
		narcissist = "narcissist",
		doppelganger_alive = "doppelganger_alive",
		ls_csm_tzeentch_stack = "ls_csm_tzeentch_stack",
		ls_csm_slaanesh_stack = "ls_csm_slaanesh_stack",
		ls_csm_khorne_stack = "ls_csm_khorne_stack",
		ls_csm_nurgle_stack = "ls_csm_nurgle_stack",
		nec_siphon_heal_active = "nec_siphon_heal_active",
		upgrade_menu = "upgrade_menu",
		weapon_enhancer_alpha = "weapon_enhancer_alpha",
		ls_comm_upgrade = "ls_comm_upgrade",
		ls_tau_cant_attack = "ls_tau_cant_attack",
		unit_is_stunned = "unit_is_stunned",
		dreadnought_alive = "dreadnought_alive",
		ls_mortis_alive = "ls_mortis_alive",
		ls_wraithlord_alive = "ls_wraithlord_alive",
		shield_drone_alive = "shield_drone_alive",
	},
}

_G.Clone = function(tbl)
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

local kill_listeners = {}
local base_unit = {}
function base_unit:New(player)
	local u = Clone(self)
	u.player = player
	u.team = Player_GetTeam(player)
	u.simVariables = {}
	return u
end
function base_unit:IncrementSimVariable(sv, delta)
	self.simVariables[sv] = (self.simVariables[sv] or 0) + (delta or 0)
end
function base_unit:GetSimVariable(sv)
	return self.simVariables[sv] or 0
end
local last_spawned_unit = nil
local minionTabs = {}
function _G.UI_AddMinionTab(child, parent, slot)
	assert(slot == -1)
	table.insert(minionTabs, { child = child, parent = parent })
end
function base_unit:Spawn(position, behaviors)
	local sq = make_squad(8800 + math.floor(world_time), self.player, position)
	self.sgroup = make_sgroup("spawned", sq)
	self.spawnedBehaviors = behaviors
	if self.tabParent then
		UI_AddMinionTab(sq, SGroup_GetSpawnedSquadAt(self.tabParent.sgroup, 1), -1)
	end
	last_spawned_unit = self
end
function base_unit:RegisterMinionNoTab(u)
	self.minionList = self.minionList or {}
	if type(u.data) == "table" and u.data.name ~= nil then
		self.minionList[u.data.name] = u
	end
	u.owner = self
end
function base_unit:RegisterMinion(u)
	self:RegisterMinionNoTab(u)
	u.tabParent = self
end
function base_unit:EquipWargear(items)
	self.equippedWargear = items
end
function base_unit:TeleportInAnimation() end
function base_unit:SetTeamColour() end

function _G.Action_SpawnLimitedSquad(caster, target, unitName, simVariable, limit, casterVar, noRespawn)
	_G.simVars = _G.simVars or {}
	local casterUnit = Survive.assets.entities[Entity_GetGameID(caster)]
	local unit = Survive.Unit:GetFromName(casterUnit.player, unitName)
	local count = simVars[simVariable] or 0
	if count >= limit then return false end
	simVars[simVariable] = count + 1
	unit:Spawn(Util_GetPosition(target), {})
	Survive_RegisterLimitedDeathEvent(casterUnit.sgroup, casterUnit, unit.sgroup, unit, simVariable, casterVar)
	return false
end

_G.ScoreBoard = { controlMultiplierPoints = {} }
_G.Survive = {
	data = {
		allyNPC = p_ally_npc,
		enemyNPC = p_enemy,
		jerkNPC = p_jerk,
		playerRelationshipTable = {
			[1] = p_ally_npc,
			[2] = p_ai1,
			[3] = p_ai2,
		},
		wargear = {
			["wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_phylactory"] = {
				abilities = { { name = "Phylactery", blueprint = reg_ab("ability\\core\\race_necron\\survive\\nec_phylactory"), abilityBehavior = "toggle" } },
				behaviors = { { name = "ToggleAbilities", abilityBehavior = "toggle" } },
			},
			["wargear\\wargear\\core\\race_tau\\accessories\\survive\\markerlight"] = {
				abilities = {
					{ name = "Mark Target", blueprint = reg_ab("ability\\core\\race_tau\\survive\\mark_target"), target = { name = "FindEnemy", distance = 50 }, requirements = {} },
					{ name = "Sky Ray Barrage", blueprint = reg_ab("ability\\core\\race_tau\\survive\\skyray_barrage"), abilityBehavior = "toggle", requirements = {} },
				},
				behaviors = { { name = "ToggleAbilities", abilityBehavior = "toggle" } },
			},
			["wargear\\wargear\\core\\race_tau\\armor\\survive\\crisis_xv8_default"] = {
				abilities = { { name = "Jump", blueprint = reg_ab("ability\\core\\race_tau\\survive\\jump"), target = { name = "FindEnemy", distance = 35 }, requirements = {} } },
			},
			["wargear\\wargear\\core\\race_imperial_guard\\accessories\\survive\\acc_repair"] = {
				abilities = { { name = "Repair", blueprint = reg_ab("ability\\core\\race_imperial_guard\\survive\\repair_vehicle"), target = { name = "FindAllyEntity", distance = 15 }, requirements = {} } },
			},
			["wargear\\wargear\\core\\race_tyranid\\armor\\survive\\maneuverable_carapace"] = {
				abilities = { { name = "Horrify", blueprint = reg_ab("ability\\core\\race_tyranid\\horrify"), target = { name = "FindEnemy", distance = 25 }, requirements = {} } },
			},
		},
	},
	assets = { entities = {} },
	players = {},
	EventHandler = {
		AddEntityKilledListener = function(_, fn, spec)
			table.insert(kill_listeners, { fn = fn, spec = spec })
		end,
	},
	Unit = base_unit,
	Player = { GetLocal = function() return _G.TEST_LOCAL_PLAYER end },
	Targeting = {},
	Requirement = {
		Check = function(_, _, reqs)
			if type(reqs) ~= "table" then return true end
			for _, r in ipairs(reqs) do
				if type(r) == "table" and r.name == "IsNearEnemy" then
					local found = false
					for _, sq in ipairs(world_squads) do
						if Player_GetTeam(sq.player) == 1 then found = true break end
					end
					if not found then return false end
				end
			end
			return true
		end,
	},
	Behavior = {
		Protector = {
			moving = function() error("stock Protector moving leaks empty-named sgroups") end,
		},
		AddBehavior = function(_, u, b)
			u.behaviorList = u.behaviorList or {}
			table.insert(u.behaviorList, b)
		end,
		CaptureThenDestroy = {
			idle = function() error("stock CaptureThenDestroy would call World_GetRand(1, 0)") end,
		},
		SearchAndDestroy = {
			idle = function() search_destroy_fallback_calls = search_destroy_fallback_calls + 1 end,
			combat = function() end,
		},
		FireAbilities = function() return false end,
		FireToggleAbilities = function() end,
	},
}
function Survive.Unit:GetFromName(p, name)
	local u = Survive.Unit:New(p)
	u.data = { name = name, behaviorList = {} }
	return u
end
function Survive.Unit:SetBehaviors(b) self.behaviorList = b end
function Survive.Unit:AddBehavior(b)
	self.behaviorList = self.behaviorList or {}
	table.insert(self.behaviorList, b)
end
function Survive.Unit:AddWargearData()
	self.data.abilities = {}
	self.data.behaviorList = self.data.behaviorList or {}
	local n = SGroup_GetEquippedWargearCount(self.sgroup)
	for i = 1, n do
		local wg = SGroup_GetEquippedWargear(self.sgroup, i)
		local entry = Survive.data.wargear[wg]
		if entry and entry.abilities then
			for _, ab in ipairs(entry.abilities) do
				table.insert(self.data.abilities, Clone(ab))
			end
		end
		if entry and entry.behaviors then
			for _, beh in ipairs(entry.behaviors) do
				table.insert(self.data.behaviorList, Clone(beh))
			end
		end
	end
end

function Survive.Targeting.FindAllAllies(self, params)
	local sg = make_sgroup("allies")
	local origin = Util_GetPosition(self.sgroup)
	local myTeam = Player_GetTeam(self.player)
	for _, sq in ipairs(world_squads) do
		if Player_GetTeam(sq.player) == myTeam and World_DistancePointToPoint(origin, sq.pos) <= (params.distance or 30) then
			table.insert(sg.squads, sq)
		end
	end
	return #sg.squads > 0 and sg or false
end
function Survive.Targeting.FindAlly(self, params)
	local sg = Survive.Targeting.FindAllAllies(self, params)
	if not sg then return false end
	if params and params.which == "Unconscious" then
		for _, sq in ipairs(sg.squads) do
			if not Squad_IsAnyConscious(sq) then return make_sgroup("unconc", sq) end
		end
		return false
	end
	return make_sgroup("ally", sg.squads[1])
end
function Survive.Targeting.GetAllNearbyEnemies(self, params)
	local sg = make_sgroup("enemies")
	local origin = Util_GetPosition(self.sgroup)
	local myTeam = Player_GetTeam(self.player)
	for _, sq in ipairs(world_squads) do
		if Player_GetTeam(sq.player) ~= myTeam and World_DistancePointToPoint(origin, sq.pos) <= (params.distance or 40) then
			table.insert(sg.squads, sq)
		end
	end
	return #sg.squads > 0 and sg or false
end
function Survive.Targeting.FindEnemy(self, params)
	local sg = Survive.Targeting.GetAllNearbyEnemies(self, params)
	return sg and make_sgroup("enemy", sg.squads[1]) or false
end
function Survive.Targeting.SelfRandomOffset(self) return Util_GetPosition(self.sgroup) end
function Survive.Targeting.FindNearestEnemyInWorld() return false end

-- Load shared SCAR modules (standalone LSS mode initially)
assert(loadfile(ability_runtime_path))()
assert(loadfile(ability_targeting_path))()
assert(loadfile(tactics_path))()

local fs_runtime_loaded = false
local fs_created_rule = nil
local function ensure_fs_mission_runtime()
	if fs_runtime_loaded then return end
	fs_runtime_loaded = true
	_G.LssFsMissionOverlayInstalled = true
	_G.GE_SquadCreated = 17
	function _G.Rule_Exists(fn) return fs_created_rule == fn end
	function _G.Rule_AddEvent(fn, event)
		assert(event == GE_SquadCreated and not fs_created_rule)
		fs_created_rule = fn
	end
	Survive.StartPlayers = function() return "started" end
	assert(loadfile(mission_runtime_path))()
end

local function summarize_cmd(entry)
	if type(entry) ~= "table" then return nil end
	return {
		cmd = entry.cmd,
		playerId = entry.player and Player_GetID(entry.player) or nil,
		abilityId = entry.abilityId,
		firstSquadPlayerId = (entry.sg and entry.sg.squads and entry.sg.squads[1] and Player_GetID(entry.sg.squads[1].player)) or nil,
		targetSquadId = (entry.target and entry.target.squads and entry.target.squads[1] and entry.target.squads[1].id) or nil,
		pos = entry.pos and { x = entry.pos.x, z = entry.pos.z } or nil,
	}
end

local function summarize_cmd_log(log)
	local out = {}
	for _, entry in ipairs(log or {}) do
		table.insert(out, summarize_cmd(entry))
	end
	return out
end

local function make_ai_hero(id, bp, equipped, hp)
	local sq = make_squad(id, p_ai1, make_pos(0, 0), hp or 0.90, true, bp)
	local sg = make_sgroup("ai_" .. tostring(id), sq)
	sg.equipped = equipped
	local u = Survive.Unit:New(p_ai1)
	u.sgroup = sg
	u.data = { name = "AI Companion 1", wargear = equipped, behaviorList = {} }
	u.behavior = { stateWaitTime = 0 }
	u.lssIsCompanion = true
	Survive.Unit.SetBehaviors(u, {})
	Survive.Unit.AddWargearData(u)
	return u, sq
end

local function reset_world(use_fs)
	world_time = 20.0
	cmd_log = {}
	camera_targets = {}
	granted_abilities = {}
	opened_gates = {}
	search_destroy_fallback_calls = 0
	world_squads = {}
	world_entities = {}
	created_sgroups = {}
	named_sgroups = {}
	last_attacker_by_sg = {}
	attack_targets_by_sq = {}
	named_egroups = {}
	created_egroups = {}
	anim_log = {}
	attr_kills_log = {}
	kill_listeners = {}
	minionTabs = {}
	last_spawned_unit = nil
	_G.simVars = {}
	_G.CommanderRetreat = nil
	_G.TEST_LOCAL_PLAYER = nil
	_G.WaveManager = { RegisterUnit = function() end }
	ScoreBoard.controlMuliplier = nil
	ScoreBoard.controlMultiplierPoints = {}
	Survive.assets.entities = {}
	Survive.players = {}
	if use_fs then
		ensure_fs_mission_runtime()
		_G.LssFsMissionOverlayInstalled = true
		_G.LssFsMissionRuntimeInstalled = true
	else
		_G.LssFsMissionOverlayInstalled = nil
		_G.LssFsMissionRuntimeInstalled = nil
	end
end

allure.case("consume_minions_and_chaos_fissures", {
	name = "ConsumeMinions respects LSS/LSSFS scope and ChaosFissures resolves squad caster",
	description = [[Consuming minions and triggering passive Chaos Fissures must always resolve the Chaos Sorcerer caster rather than reading an enemy target, while Final Stand restricts consumption to summoned doppelgangers.

This test verifies that:

1. standalone LSS `Survive_ConsumeMinions` consumes all caster minions even when given an `ST_SQUAD` caster and an enemy target;
2. LSSFS mode restricts `Survive_ConsumeMinions` to `summonedDoppelganger` minions and safely ignores `nil` inputs;
3. `Survive_ChaosFissures` resolves an `ST_SQUAD` caster and casts on the Sorcerer's player rather than the enemy target.

**Technical terms:**

1. `ST_SQUAD` — SCAR object type handled by entity/unit resolvers alongside `ST_ENTITY`.
2. `summonedDoppelganger` — minion flag filtering which units LSSFS `Survive_ConsumeMinions` sacrifices.
3. `Survive_ChaosFissures` — periodic passive cast scheduled per caster unit.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Ability Runtime & Co-op Isolation",
	story = "Caster resolution and mode-scoped minion consumption",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(false)
	local sorcSq = make_squad(10, p_ai1, make_pos(0, 0), 0.5, true, "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero")
	local killedMinionCount = 0
	local sorcUnit = {
		player = p_ai1,
		team = 0,
		sgroup = make_sgroup("sorc", sorcSq),
		minionList = {
			dopp = { summonedDoppelganger = true, sgroup = make_sgroup("d1", make_squad(11, p_ai1)), Kill = function() killedMinionCount = killedMinionCount + 1 end },
			other = { summonedDoppelganger = false, sgroup = make_sgroup("m1", make_squad(12, p_ai1)), Kill = function() killedMinionCount = killedMinionCount + 1 end },
		},
	}
	Survive.assets.entities[sorcSq.entities[1].id] = sorcUnit
	local wrongTargetSq = make_squad(99, p_enemy, make_pos(5, 0))

	allure.step("Invoke Survive_ConsumeMinions in LSS, LSSFS, and nil modes", function()
		Survive_ConsumeMinions(sorcSq, wrongTargetSq)
		local lssKilled = killedMinionCount

		_G.LssFsMissionOverlayInstalled = true
		killedMinionCount = 0
		Survive_ConsumeMinions(sorcSq, wrongTargetSq)
		local lssfsKilled = killedMinionCount
		local nilRes = Survive_ConsumeMinions(nil, nil)
		_G.LssFsMissionOverlayInstalled = nil

		allure.attach_json("ConsumeMinions kill counts", harness.to_json({
			lssKilled = lssKilled,
			lssfsKilled = lssfsKilled,
			nilReturn = nilRes,
		}))
		allure.step("Verify minion consumption counts and nil safety", function()
			allure.check_eq("Standalone LSS consumes both minions", lssKilled, 2)
			allure.check_eq("LSSFS consumes only summonedDoppelganger", lssfsKilled, 1)
			allure.check_eq("Nil ConsumeMinions returns false safely", nilRes, false)
		end)
	end)

	allure.step("Invoke Survive_ChaosFissures with ST_SQUAD caster and enemy target", function()
		_G.LssFsMissionOverlayInstalled = true
		cmd_log = {}
		world_time = 20.0
		Survive_ChaosFissures(sorcSq, wrongTargetSq)
		world_time = 23.0
		Survive_ChaosFissures(sorcSq, wrongTargetSq)
		_G.LssFsMissionOverlayInstalled = nil

		allure.attach_json("ChaosFissures cast log", harness.to_json(summarize_cmd_log(cmd_log)))
		allure.step("Verify ChaosFissures casts on Sorcerer player", function()
			allure.check_eq("Single fissure cast emitted", #cmd_log, 1)
			allure.check_eq("Command is player_ability_pos", cmd_log[1].cmd, "player_ability_pos")
			allure.check_eq("Cast belongs to p_ai1 caster", cmd_log[1].player, p_ai1)
		end)
	end)
end)

allure.case("bounce_fireball_and_retreat_positions", {
	name = "BounceFireball cleans up temporary SGroup and IG retreat keeps per-player coordinates",
	description = [[Chaos Sorcerer's bouncing fireball must spawn under the caster's player and delete its temporary squad group on cleanup, while Imperial Guard Commander retreat coordinates must remain isolated per co-op player slot.

This test verifies that:

1. standalone LSS `Survive_BounceFireball` spawns under the caster's player and deletes its temporary SGroup when the cleanup callback runs;
2. `Action_RetreatToPosition` preserves independent `position_player_1` and `position_player_2` coordinates.

**Technical terms:**

1. `Survive_BounceFireball` — SCAR spell helper creating an invisible fireball squad and scheduling cleanup.
2. `CommanderRetreat` — per-player table storing retreat beacons keyed by `commander_is_player_*` upgrades.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Ability Runtime & Co-op Isolation",
	story = "BounceFireball temporary group cleanup and IG co-op retreat state",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(false)

	allure.step("Verify Survive_BounceFireball caster attribution and cleanup SGroup deletion", function()
		cmd_log = {}
		created_sgroups = {}
		Survive_BounceFireball(make_squad(15, p_ai2, make_pos(4, 4)), make_pos(8, 8))
		local createCmd = cmd_log[1]
		local bounceCleanup = cmd_log[#cmd_log]
		local deletedBefore = created_sgroups[1] and created_sgroups[1].deleted
		bounceCleanup.fn()
		local deletedAfter = created_sgroups[1] and created_sgroups[1].deleted

		allure.attach_json("BounceFireball commands and temp SGroup state", harness.to_json({
			commands = summarize_cmd_log(cmd_log),
			tempGroupCount = #created_sgroups,
			deletedBeforeCleanup = deletedBefore == true,
			deletedAfterCleanup = deletedAfter == true,
		}))
		allure.step("Verify spawn player and temporary SGroup deletion", function()
			allure.check_eq("First command creates fireball squad", createCmd.cmd, "create_squad")
			allure.check_eq("Fireball squad belongs to p_ai2 caster", createCmd.player, p_ai2)
			allure.check_eq("Exactly 1 temporary SGroup created", #created_sgroups, 1)
			allure.check("Temporary SGroup is not deleted before callback", deletedBefore ~= true)
			allure.check_eq("Final scheduled command is oneshot cleanup", bounceCleanup.cmd, "oneshot")
			allure.check_eq("Cleanup deletes temporary SGroup", deletedAfter, true)
		end)
	end)

	allure.step("Verify Action_RetreatToPosition isolates player 1 and player 2 coordinates", function()
		local igSq1 = make_squad(16, p_host, make_pos(1, 0))
		igSq1.upgrades["upgrade\\core\\race_imperial_guard\\survive\\commander_is_player_1"] = true
		local igSq2 = make_squad(17, p_ai1, make_pos(2, 0))
		igSq2.upgrades["upgrade\\core\\race_imperial_guard\\survive\\commander_is_player_2"] = true
		Action_RetreatToPosition(igSq1, make_pos(10, 0))
		Action_RetreatToPosition(igSq2, make_pos(20, 0))

		allure.attach_json("CommanderRetreat coordinate state", harness.to_json({
			player1X = CommanderRetreat.position_player_1.x,
			player2X = CommanderRetreat.position_player_2.x,
		}))
		allure.step("Verify per-player retreat positions", function()
			allure.check_eq("Player 1 retreat x is 10", CommanderRetreat.position_player_1.x, 10)
			allure.check_eq("Player 2 retreat x is 20", CommanderRetreat.position_player_2.x, 20)
		end)
	end)
end)

allure.case("mass_confusion_and_confuse_target", {
	name = "MassConfusion and ConfuseTarget orient by caster team, guard nils, and clean up temp groups",
	description = [[Confusion spells must affect opposing units relative to whoever casts them—meaning an enemy wave clone confuses players rather than fellow enemies—while single-target confusion safely rejects unregistered squads and cleans up kill-attribution guard groups after 10 seconds.

This test verifies that:

1. allied `Survive_MassConfusion` targets enemy squads, while enemy wave-clone `Survive_MassConfusion` targets the allied team;
2. `Survive_ConfuseTarget` safely returns `false` on unregistered entities;
3. valid `Survive_ConfuseTarget` enables kill attribution on apply, schedules a 10-second reset callback to clear attribution, and deletes both temporary `lss_conf_*` guard groups.

**Technical terms:**

1. `Survive_MassConfusion` — team-relative confusion spell selecting opposing players' squads.
2. `Survive_ConfuseTarget` — single-target confusion handler managing `Survive_SetAttributeKills` and `lss_conf_*` guard groups.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Ability Runtime & Co-op Isolation",
	story = "Team-relative confusion targeting and kill-attribution cleanup",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(false)
	local alliedSq = make_squad(20, p_host, make_pos(0, 0))
	local enemySq1 = make_squad(21, p_enemy, make_pos(10, 0))
	local enemySq2 = make_squad(22, p_enemy, make_pos(12, 0))
	world_squads = { alliedSq, enemySq1, enemySq2 }
	Survive.assets.entities[alliedSq.entities[1].id] = { player = p_host, team = 0, sgroup = make_sgroup("u20", alliedSq) }
	Survive.assets.entities[enemySq1.entities[1].id] = { player = p_enemy, team = 1, sgroup = make_sgroup("u21", enemySq1) }

	allure.step("Verify team-relative MassConfusion and unregistered ConfuseTarget safety", function()
		cmd_log = {}
		Survive_MassConfusion(alliedSq.entities[1], nil)
		local alliedCast = cmd_log[#cmd_log]

		cmd_log = {}
		Survive_MassConfusion(enemySq1.entities[1], nil)
		local enemyCast = cmd_log[#cmd_log]

		local unregRes = Survive_ConfuseTarget(nil, make_squad(999, p_enemy))

		allure.attach_json("MassConfusion and unregistered ConfuseTarget results", harness.to_json({
			alliedCastTargetPlayer = alliedCast and alliedCast.sg.squads[1].player.id or nil,
			enemyCastTargetPlayer = enemyCast and enemyCast.sg.squads[1].player.id or nil,
			unregisteredReturn = unregRes,
		}))
		allure.step("Verify opposing-team target selection and unregistered guard", function()
			allure.check("Allied MassConfusion targets enemy squad", alliedCast.cmd == "ability" and alliedCast.sg.squads[1].player == p_enemy)
			allure.check("Enemy clone MassConfusion targets allied host squad", enemyCast.cmd == "ability" and enemyCast.sg.squads[1].player == p_host)
			allure.check_eq("ConfuseTarget on unregistered entity returns false", unregRes, false)
		end)
	end)

	allure.step("Verify ConfuseTarget kill-attribution reset callback and guard SGroup cleanup", function()
		created_sgroups = {}
		cmd_log = {}
		attr_kills_log = {}
		Survive_ConfuseTarget(alliedSq.entities[1], enemySq1)
		local applyEnable = attr_kills_log[1] and attr_kills_log[1].enable

		local resetOneShot = nil
		for _, entry in ipairs(cmd_log) do
			if entry.cmd == "oneshot" and type(entry.fn) == "function" then
				resetOneShot = entry.fn
			end
		end
		if resetOneShot ~= nil then resetOneShot() end

		local confGuardNames = {}
		local allDeleted = true
		for _, sg in ipairs(created_sgroups) do
			if type(sg.name) == "string" and string.find(sg.name, "lss_conf_", 1, true) ~= nil then
				table.insert(confGuardNames, { name = sg.name, deleted = sg.deleted == true })
				if sg.deleted ~= true then allDeleted = false end
			end
		end

		allure.attach_json("ConfuseTarget kill attribution and guard cleanup", harness.to_json({
			applyEnable = applyEnable,
			resetEnable = attr_kills_log[2] and attr_kills_log[2].enable,
			confGuardGroups = confGuardNames,
		}))
		allure.step("Verify attribution lifecycle and deleted guard groups", function()
			allure.check_eq("Kill attribution enabled on apply", #attr_kills_log >= 1 and applyEnable, true)
			allure.check("10-second reset callback scheduled", resetOneShot ~= nil)
			allure.check_eq("Kill attribution cleared after 10-second callback", #attr_kills_log == 2 and attr_kills_log[2].enable, false)
			allure.check_eq("Exactly 2 temporary guard groups created", #confGuardNames, 2)
			allure.check("All lss_conf_* guard groups deleted after reset", allDeleted)
		end)
	end)
end)

allure.case("retreat_behind_gate_team_isolation", {
	name = "RetreatBehindGate keeps feared player heroes out of enemy spawn gates",
	description = [[Fear effects that force squads to retreat must only route enemy wave units behind enemy spawn gates, never pulling a player hero into or opening an enemy spawn gate.

This test verifies that:

1. a feared player hero retreats locally without opening enemy wave gates;
2. an enemy wave squad without a dedicated `spawnGate` retreats to the wave entry gate and opens it via the scheduled callback.

**Technical terms:**

1. `Survive_RetreatBehindGate` — fear-retreat handler inspecting `WaveManager.waves` entries for hostile wave squads.
2. `spawnGate` — optional per-unit spawn gate overridden by `WaveManager` entry gates for enemy wave squads.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Ability Runtime & Co-op Isolation",
	story = "Fear-retreat gate isolation between players and enemy waves",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(false)
	local alliedSq = make_squad(20, p_host, make_pos(0, 0))
	local enemySq1 = make_squad(21, p_enemy, make_pos(10, 0))
	Survive.assets.entities[alliedSq.entities[1].id] = { player = p_host, team = 0, sgroup = make_sgroup("u20", alliedSq) }
	Survive.assets.entities[enemySq1.entities[1].id] = { player = p_enemy, team = 1, sgroup = make_sgroup("u21", enemySq1) }

	_G.WaveManager = {
		currentWave = 16,
		waves = { [16] = { entries = { { marker = make_pos(99, 99), gate = { Open = function() table.insert(opened_gates, "enemy_gate") end } } } } },
	}

	allure.step("Trigger Survive_RetreatBehindGate on player hero and enemy wave squad", function()
		opened_gates = {}
		cmd_log = {}
		Survive_RetreatBehindGate(enemySq1.entities[1], alliedSq)
		local heroRetreatCmd = cmd_log[1]
		local gatesAfterHero = #opened_gates

		Survive_RetreatBehindGate(alliedSq.entities[1], enemySq1)
		local enemyGateOpenCallback = cmd_log[#cmd_log - 1].fn
		local enemyRetreatCmd = cmd_log[#cmd_log]
		enemyGateOpenCallback()

		allure.attach_json("Gate retreat command and gate open state", harness.to_json({
			gatesAfterHero = gatesAfterHero,
			heroRetreatX = heroRetreatCmd and heroRetreatCmd.pos.x or nil,
			enemyRetreatX = enemyRetreatCmd and enemyRetreatCmd.pos.x or nil,
			openedGates = opened_gates,
		}))
		allure.step("Verify player gate safety and enemy wave gate retreat", function()
			allure.check_eq("Player retreat opens 0 enemy gates", gatesAfterHero, 0)
			allure.check("Player hero retreats locally (x < 50)", heroRetreatCmd.cmd == "retreat" and heroRetreatCmd.pos.x < 50)
			allure.check("Enemy wave squad retreats to wave gate (x == 99)", enemyRetreatCmd.cmd == "retreat" and enemyRetreatCmd.pos.x == 99)
			allure.check("Scheduled callback opens enemy_gate", #opened_gates == 1 and opened_gates[1] == "enemy_gate")
		end)
	end)
end)

allure.case("dead_hero_camera_and_capture_fallback", {
	name = "Dead hero camera focus is ignored and CaptureThenDestroy falls back when zero VPs exist",
	description = [[Moving the local camera on ability impact must do nothing if the local player's hero is dead, and AI squads using CaptureThenDestroy must fall back cleanly to SearchAndDestroy when no friendly Victory Points exist.

This test verifies that:

1. `Survive_MoveLocalCameraToTarget` returns `false` with zero camera moves when `localPlayer.hero.sgroup` is empty;
2. `Survive.Behavior.CaptureThenDestroy["idle"]` avoids stock `World_GetRand(1, 0)` crashes and delegates to `SearchAndDestroy["idle"]` when `controlMultiplierPoints` has no friendly points.

**Technical terms:**

1. `Survive_MoveLocalCameraToTarget` — local camera focus helper guarded by hero spawn count.
2. `CaptureThenDestroy` — SCAR wave behavior wrapped to guard empty `controlMultiplierPoints`.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Ability Runtime & Co-op Isolation",
	story = "Dead-hero camera safety and empty Victory Point fallback",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(false)
	local alliedSq = make_squad(20, p_host, make_pos(0, 0))
	local sorcSq = make_squad(10, p_ai1, make_pos(0, 0), 0.5, true, "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero")

	allure.step("Verify MoveLocalCameraToTarget with dead local hero and CaptureThenDestroy with zero VPs", function()
		_G.TEST_LOCAL_PLAYER = { hero = { sgroup = make_sgroup("dead_hero") } }
		camera_targets = {}
		local camRes = Survive_MoveLocalCameraToTarget(alliedSq, alliedSq)
		local camCount = #camera_targets
		_G.TEST_LOCAL_PLAYER = nil

		search_destroy_fallback_calls = 0
		ScoreBoard.controlMuliplier = { multiplier = 2 }
		ScoreBoard.controlMultiplierPoints = {}
		Survive.Behavior.CaptureThenDestroy["idle"]({ player = p_ai1, sgroup = make_sgroup("c", sorcSq) }, {})

		allure.attach_json("Camera and CaptureThenDestroy fallback checks", harness.to_json({
			cameraReturn = camRes,
			cameraTargetsCount = camCount,
			searchDestroyFallbackCalls = search_destroy_fallback_calls,
		}))
		allure.step("Verify safe no-op camera and SearchAndDestroy fallback", function()
			allure.check("MoveLocalCameraToTarget returns false with zero camera moves", camRes == false and camCount == 0)
			allure.check_eq("CaptureThenDestroy falls back to SearchAndDestroy once", search_destroy_fallback_calls, 1)
		end)
	end)
end)

allure.case("rbf_summon_minions_native_tab_lifecycle", {
	name = "RBF-spawned Nightbringer attaches native owner tab and clears expired summon state",
	description = [[An RBF-spawned Nightbringer pet in Final Stand uses the same native squad-created UI tab hook as SCAR-spawned pets, attaching only to its rightful Overlord owner and allowing subsequent summons to attach cleanly after the prior summon expires.

This test verifies that:

1. non-owner allies, enemy waves, and a Sorcerer's cloned copy do not attach to the Necron Overlord;
2. the Overlord's own Nightbringer attaches one native minion tab;
3. after the first Nightbringer expires (`Squad_IsValid` becomes false), a second Nightbringer attaches cleanly with no stale SCAR lock.

**Technical terms:**

1. `GE_SquadCreated` — SCAR event hook inspected by `final_stand_mission_runtime.scar` for RBF-spawned summons.
2. `UI_AddMinionTab` — native UI hook binding a minion squad to its owner hero squad.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Final Stand Mission Runtime Hooks",
	story = "RBF-spawned Nightbringer minion tab attachment and expiration cleanup",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local party, isValid, addTab, hasLocal = Survive.players, Squad_IsValid, UI_AddMinionTab, _G.Game_HasLocalPlayer
	local hero = make_squad(71, p_host, nil, nil, true, "sbps\\core\\race_necron\\survive\\necron_overlord_hero")
	local other = make_squad(72, p_ai1, nil, nil, true, "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero")
	local blueprint = "sbps\\core\\race_necron\\survive\\necron_nightbringer"
	local pet = make_squad(73, p_host, nil, nil, true, blueprint)
	Survive.players = {
		{ id = p_host.id, group = make_sgroup("owner", hero) },
		{ id = p_ai1.id, group = make_sgroup("other", other) },
	}
	local tabs = {}
	function _G.Game_HasLocalPlayer() return true end
	function _G.UI_AddMinionTab(child, parent, slot)
		assert(parent == hero and slot == -1)
		tabs[#tabs + 1] = child
	end

	allure.step("Invoke StartPlayers and simulate GE_SquadCreated events across non-owners, owner pet, and respawn", function()
		local start1 = Survive.StartPlayers()
		local start2 = Survive.StartPlayers()
		fs_created_rule(other)
		fs_created_rule(make_squad(74, p_enemy, nil, nil, true, blueprint))
		fs_created_rule(make_squad(75, p_ai1, nil, nil, true, blueprint))
		local tabsAfterNonOwners = #tabs

		fs_created_rule(pet)
		local tabsAfterFirstPet = #tabs
		local firstTab = tabs[1]

		_G.Squad_IsValid = function(id) return id ~= pet.id end
		fs_created_rule(pet)
		local second = make_squad(76, p_host, nil, nil, true, blueprint)
		fs_created_rule(second)
		local tabsAfterSecondPet = #tabs
		local secondTab = tabs[2]

		Survive.players, _G.Squad_IsValid, _G.UI_AddMinionTab, _G.Game_HasLocalPlayer = party, isValid, addTab, hasLocal

		allure.attach_json("RBF Nightbringer tab lifecycle", harness.to_json({
			start1 = start1,
			start2 = start2,
			tabsAfterNonOwners = tabsAfterNonOwners,
			tabsAfterFirstPet = tabsAfterFirstPet,
			tabsAfterSecondPet = tabsAfterSecondPet,
			firstTabId = firstTab and firstTab.id or nil,
			secondTabId = secondTab and secondTab.id or nil,
		}))
		allure.step("Verify native tab isolation and re-attachment after expiry", function()
			allure.check("Survive.StartPlayers remains idempotent", start1 == "started" and start2 == "started")
			allure.check_eq("Non-owners and Sorcerer copy attach 0 tabs to Overlord", tabsAfterNonOwners, 0)
			allure.check("First owner Nightbringer attaches tab 1", tabsAfterFirstPet == 1 and firstTab == pet)
			allure.check("Expired summon allows second Nightbringer to attach tab 2", tabsAfterSecondPet == 2 and secondTab == second)
		end)
	end)
end)

allure.case("global_ability_grants_block_enemy_clones", {
	name = "Global ability grants block enemy wave clones and grant players 1 through 3 for allies",
	description = [[When an allied player uses an accessory that grants a global commander ability such as Nightmare, Dakka Run, or Valkyrie Run, all three player slots receive the ability; enemy wave clones using the same accessory must never grant global abilities to human players.

This test verifies that:

1. `Action_AddNightmareToPlayers`, `Action_AddDakkaRunToPlayers`, and `Action_AddValkyrieRunToPlayers` grant nothing when triggered by an enemy clone;
2. an allied caster grants global abilities to players 1, 2, and 3.

**Technical terms:**

1. `Player_GrantAbility` — engine hook adding a global commander ability to a player slot.
2. `Action_AddNightmareToPlayers` / `Action_AddDakkaRunToPlayers` / `Action_AddValkyrieRunToPlayers` — SCAR global ability grant wrappers.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Final Stand Mission Runtime Hooks",
	story = "Global ability grant isolation against enemy clones",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local alliedSq = make_squad(20, p_host, make_pos(0, 0))
	local enemySq1 = make_squad(21, p_enemy, make_pos(10, 0))

	allure.step("Invoke global ability grants for enemy clone and allied caster", function()
		granted_abilities = {}
		Action_AddNightmareToPlayers(enemySq1.entities[1], nil)
		Action_AddDakkaRunToPlayers(enemySq1.entities[1], nil)
		Action_AddValkyrieRunToPlayers(enemySq1.entities[1], nil)
		local enemyGrantedP1 = granted_abilities[1]

		Action_AddNightmareToPlayers(alliedSq.entities[1], nil)
		local p1Granted = granted_abilities[1] ~= nil
		local p2Granted = granted_abilities[2] ~= nil
		local p3Granted = granted_abilities[3] ~= nil

		allure.attach_json("Global ability grant counts", harness.to_json({
			enemyAttemptGrantedP1 = enemyGrantedP1 ~= nil,
			alliedGrantedPlayers = { p1 = p1Granted, p2 = p2Granted, p3 = p3Granted },
		}))
		allure.step("Verify enemy clone blockage and allied grants", function()
			allure.check("Enemy wave clone grants no abilities to human host", enemyGrantedP1 == nil)
			allure.check("Allied caster grants global ability to players 1, 2, and 3", p1Granted and p2Granted and p3Granted)
		end)
	end)
end)

allure.case("limited_squad_coop_player_isolation", {
	name = "Limited squad and protector spawns isolate co-op caps and tab rules per owner",
	description = [[In co-op matches, limited summons must enforce caps per player rather than sharing one global cap across players, and allied protectors must attach unit tabs even when marked noTab while hostile or effect units skip tab attachment.

This test verifies that:

1. `Action_SpawnLimitedSquad` tracks independent player-scoped keys (`shared_cap::p1` and `shared_cap::p2`) with separate child tabs and decrements only Player 1's counter on death;
2. `Action_SpawnProtectorUnitForPlayer` attaches tabs for allied `* Protector` units (overriding `noTab`), while skipping tabs for hostile casters and non-protector `"Effect"` units.

**Technical terms:**

1. `Action_SpawnLimitedSquad` — cap-limited minion spawner keyed per player ID.
2. `Action_SpawnProtectorUnitForPlayer` — protector spawner evaluating `Protector$` naming and team alignment for `UI_AddMinionTab`.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Protector & Summon Lifecycle",
	story = "Per-player limited squad caps and protector tab parity",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local p1Ent = make_squad(30, p_host, make_pos(0, 0)).entities[1]
	local p2Ent = make_squad(31, p_ai1, make_pos(5, 0)).entities[1]
	Survive.assets.entities[p1Ent.id] = Survive.Unit:New(p_host)
	Survive.assets.entities[p1Ent.id].sgroup = make_sgroup("p1sg", p1Ent.squad)
	Survive.assets.entities[p2Ent.id] = Survive.Unit:New(p_ai1)
	Survive.assets.entities[p2Ent.id].sgroup = make_sgroup("p2sg", p2Ent.squad)

	allure.step("Verify Action_SpawnLimitedSquad co-op per-player isolation and death decrement", function()
		_G.simVars = {}
		kill_listeners = {}
		minionTabs = {}
		Action_SpawnLimitedSquad(p1Ent, make_pos(1, 0), "UnitA", "shared_cap", 1, false, false)
		local p1CapAfterSpawn = simVars["shared_cap::p1"]
		Action_SpawnLimitedSquad(p2Ent, make_pos(6, 0), "UnitA", "shared_cap", 1, false, false)
		local p2CapAfterSpawn = simVars["shared_cap::p2"]
		local tabCount = #minionTabs
		local tab1Parent = minionTabs[1] and minionTabs[1].parent
		local tab2Parent = minionTabs[2] and minionTabs[2].parent
		local tab1Child = minionTabs[1] and minionTabs[1].child
		local tab2Child = minionTabs[2] and minionTabs[2].child

		kill_listeners[1].fn()
		local p1CapAfterDeath = simVars["shared_cap::p1"]

		allure.attach_json("Limited squad co-op cap tracking", harness.to_json({
			p1CapAfterSpawn = p1CapAfterSpawn,
			p2CapAfterSpawn = p2CapAfterSpawn,
			tabCount = tabCount,
			distinctChildTabs = (tab1Child ~= tab2Child),
			p1CapAfterDeath = p1CapAfterDeath,
		}))
		allure.step("Verify per-player counters, tabs, and death listener cleanup", function()
			allure.check_eq("Player 1 cap tracked under shared_cap::p1", p1CapAfterSpawn, 1)
			allure.check_eq("Player 2 retains independent shared_cap::p2 cap", p2CapAfterSpawn, 1)
			allure.check("Both limited squads attach to their respective parents", tabCount == 2 and tab1Parent == p1Ent.squad and tab2Parent == p2Ent.squad)
			allure.check("Limited squads retain distinct child tabs", tab1Child ~= tab2Child)
			allure.check_eq("Player 1 death listener decrements shared_cap::p1 to 0", p1CapAfterDeath, 0)
		end)
	end)

	allure.step("Verify Action_SpawnProtectorUnitForPlayer tab attachment across ally, hostile, and Effect cases", function()
		local hostile = make_squad(32, p_enemy, make_pos(2, 0)).entities[1]
		Survive.assets.entities[hostile.id] = Survive.Unit:New(p_enemy)
		Survive.assets.entities[hostile.id].sgroup = make_sgroup("hostile", hostile.squad)
		local rows = {
			{ p1Ent, "Looted Tank Protector", true },
			{ p2Ent, "Termagaunt Protector", true },
			{ hostile, "Looted Tank Protector", false },
			{ p1Ent, "Effect", false },
		}
		local results = {}
		for _, row in ipairs(rows) do
			minionTabs = {}
			Action_SpawnProtectorUnitForPlayer(row[1], make_pos(1, 0), row[2], "one_pet", 0, 0, false, true)
			cmd_log[#cmd_log].fn()
			local expectedOwner = Survive.assets.entities[row[1].id]
			table.insert(results, {
				unitName = row[2],
				expectedTab = row[3],
				tabCount = #minionTabs,
				ownerMatches = (last_spawned_unit.owner == expectedOwner),
			})
			allure.step("Verify tab outcome for " .. row[2], function()
				allure.check_eq("Owner matches caster unit", last_spawned_unit.owner, expectedOwner)
				allure.check_eq("Minion tab count matches expected", #minionTabs, row[3] and 1 or 0)
				if row[3] then
					allure.check("Tab binds spawned child to caster squad",
						minionTabs[1].parent == row[1].squad and minionTabs[1].child == last_spawned_unit.sgroup.squads[1])
				end
			end)
		end
		allure.attach_json("Protector tab matrix", harness.to_json(results))
	end)
end)

allure.case("swap_pair_gating_techmarine_and_apothecary", {
	name = "Space Marine Techmarine and Apothecary enforce wargear swap-pair and heal targeting",
	description = [[Space Marine AI builds swap core abilities depending on equipped armor and accessories: Techmarine armor switches orbital bombardment and dreadnought drop pods to Techmarine variants while targeting damaged vehicles, whereas Apothecary builds heal injured infantry and skip vehicles.

This test verifies that:

1. Techmarine (`power_balanced`) never casts base `orbital_bombardment` or `drop_pod_dreadnought`;
2. `FindAllyVehicle` selects a damaged allied Dreadnought (both as entity group for repair and as squad group for `dread_heal`) while ignoring damaged infantry;
3. Apothecary (`medical_kit` + `power_health_regenerative`) skips the damaged Dreadnought and casts `heal_apothecary` on injured infantry.

**Technical terms:**

1. `FindAllyVehicle` — SCAR targeter selecting damaged friendly vehicles/turrets with optional `returnEntity` and `blueprintContains` filters.
2. `heal_apothecary` — swapped healing ability unlocked by `power_health_regenerative`.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Target Filtering & Exclusions",
	story = "Space Marine Techmarine and Apothecary wargear gating",
	layer = "integration",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local enemyInf = make_squad(500, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\inf", { unit = true, infantry = true })
	local smU, smSq = make_ai_hero(60, "sbps\\core\\race_marine\\survive\\tactical_marine_hero", {
		"wargear\\wargear\\core\\race_marine\\armor\\survive\\power_balanced",
		"wargear\\wargear\\core\\race_marine\\accessories\\survive\\orbital_bombardment",
		"wargear\\wargear\\core\\race_marine\\accessories\\survive\\dreadnought_drop_pod",
	}, 0.85)
	local smDread = make_squad(61, p_host, make_pos(5, 0), 0.50, true, "sbps\\core\\race_marine\\dreadnought_protector", { unit = true, vehicle = true })
	local allyInfDmg = make_squad(62, p_host, make_pos(5, 0), 0.40, true, "sbps\\core\\ally_inf", { unit = true, infantry = true })

	allure.step("Verify Techmarine swap-pair cast and FindAllyVehicle selection", function()
		world_squads = { smSq, smDread, allyInfDmg, enemyInf }
		cmd_log = {}
		local smFired = Survive.Behavior.FireAbilities(smU, {})
		local castId = cmd_log[1] and cmd_log[1].abilityId or nil
		local isTechmarineVariant = (
			castId == valid_abilities["ability\\core\\race_marine\\survive\\techmarine\\orbital_bombardment_no_range"] or
			castId == valid_abilities["ability\\core\\race_marine\\survive\\drop_pod_dreadnought_mortis"] or
			castId == valid_abilities["ability\\core\\race_marine\\survive\\techmarine\\repair"] or
			castId == valid_abilities["ability\\core\\race_marine\\survive\\drop_turret_heavy_bolter"]
		)
		local vehEg = Survive.Targeting.FindAllyVehicle(smU, { distance = 30, returnEntity = true, includeBuildings = true })
		local dreadSg = Survive.Targeting.FindAllyVehicle(smU, { distance = 30, excludeHero = true, blueprintContains = "dreadnought" })

		allure.attach_json("Techmarine cast and vehicle target checks", harness.to_json({
			smFired = smFired,
			castAbilityId = castId,
			isTechmarineVariant = isTechmarineVariant,
			vehEntityMatch = (vehEg ~= false and vehEg._scartype == ST_EGROUP and vehEg.entities[1] == smDread.entities[1]),
			dreadSquadMatch = (dreadSg ~= false and dreadSg.squads[1] == smDread),
		}))
		allure.step("Verify Techmarine ability variant and Dreadnought targeting", function()
			allure.check_eq("Techmarine FireAbilities succeeds", smFired, true)
			allure.check("Techmarine never casts base non-techmarine variant", isTechmarineVariant)
			allure.check("FindAllyVehicle returns damaged Dreadnought entity group",
				vehEg ~= false and vehEg._scartype == ST_EGROUP and vehEg.entities[1] == smDread.entities[1])
			allure.check("FindAllyVehicle with blueprintContains selects Dreadnought squad",
				dreadSg ~= false and dreadSg.squads[1] == smDread)
		end)
	end)

	allure.step("Verify Apothecary medical_kit heals injured infantry and skips damaged vehicle", function()
		local apothU, apothSq = make_ai_hero(65, "sbps\\core\\race_marine\\survive\\tactical_marine_hero", {
			"wargear\\wargear\\core\\race_marine\\armor\\survive\\power_health_regenerative",
			"wargear\\wargear\\core\\race_marine\\accessories\\survive\\medical_kit",
		}, 0.90)
		world_squads = { apothSq, smDread, allyInfDmg, enemyInf }
		cmd_log = {}
		local apothFired = Survive.Behavior.FireAbilities(apothU, {})
		allure.attach_json("Apothecary heal target log", harness.to_json({
			apothFired = apothFired,
			commands = summarize_cmd_log(cmd_log),
		}))
		allure.step("Verify heal_apothecary cast on injured infantry", function()
			allure.check_eq("Apothecary FireAbilities succeeds", apothFired, true)
			allure.check_eq("Cast ability is heal_apothecary", cmd_log[1].abilityId, valid_abilities["ability\\core\\race_marine\\heal_apothecary"])
			allure.check_eq("Heal targets injured infantry squad", cmd_log[1].target.squads[1], allyInfDmg)
		end)
	end)
end)

allure.case("swap_pair_gating_ig_ork_chaos_and_tau", {
	name = "IG, Ork, Chaos, and Tau heroes gate wargear abilities by swap pairs and simvars",
	description = [[Across Imperial Guard, Ork, Chaos, and Tau heroes, AI companions must obey wargear swap pairs, alternating turret phases, doppelganger consumption prerequisites, and simulator-variable locks so removed or locked abilities never waste turns.

This test verifies that:

1. Imperial Guard `acc_increase_damage` buffs a non-self ally and `turret_multilaser` alternates from phase 0 (`drop_turret_multilaser`) to phase 1 (`drop_turret_missile`);
2. Ork `choppa_n_basha` targets a nearby enemy with `target_stab`;
3. Chaos `consume` selects `consume_narcissist` when `narcissist=1`, stays blocked without a live doppelganger when `narcissist=0`, and casts `consume_doppelganger` when a live doppelganger exists, while `mark_of_tzeentch` upgrades `warpfire_nofavour` to `warpfire`;
4. Tau `markerlight` retains no empty `ToggleAbilities` entry and `xv85_command` + `xv89_armored` + `ls_tau_cant_attack=1` casts `photon_grenade_emp`, skipping `jump` and `aa_missile`.

**Technical terms:**

1. `lssAlternatePhase` — alternating cast counter switching `turret_multilaser` between multilaser and missile drops.
2. `narcissist` — Chaos Sorcerer simvar selecting self-consume over doppelganger-consume.
3. `ls_tau_cant_attack` — Tau simvar suppressing attack-tagged missiles while permitting utility grenades.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Target Filtering & Exclusions",
	story = "Cross-faction wargear swap-pair and simvar gating",
	layer = "integration",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local enemyInf = make_squad(500, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\inf", { unit = true, infantry = true })
	local allyInfDmg = make_squad(62, p_host, make_pos(5, 0), 0.40, true, "sbps\\core\\ally_inf", { unit = true, infantry = true })

	allure.step("Verify Imperial Guard ally buff and alternating turret phases", function()
		local igU, igSq = make_ai_hero(70, "sbps\\core\\race_imperial_guard\\survive\\ig_commander_hero", {
			"wargear\\wargear\\core\\race_imperial_guard\\accessories\\survive\\acc_increase_damage",
			"wargear\\wargear\\core\\race_imperial_guard\\accessories\\survive\\turret_multilaser",
		}, 0.90)
		for _, a in ipairs(igU.data.abilities) do
			if a.blueprint == valid_abilities["ability\\core\\race_imperial_guard\\survive\\taunt_target"] then a.lssSimVarMin = { nonexistent = 1 } end
			if string.find(a.name, "turret", 1, true) then a.lssSimVarMin = { nonexistent = 1 } end
		end
		world_squads = { igSq, allyInfDmg, enemyInf }
		cmd_log = {}
		local buffOk = Survive.Behavior.FireAbilities(igU, {})
		local buffCmd = cmd_log[1]

		local igTurU, igTurSq = make_ai_hero(71, "sbps\\core\\race_imperial_guard\\survive\\ig_commander_hero", {
			"wargear\\wargear\\core\\race_imperial_guard\\accessories\\survive\\turret_multilaser",
		}, 0.90)
		world_squads = { igTurSq, enemyInf }
		cmd_log = {}
		local tur0Ok = Survive.Behavior.FireAbilities(igTurU, {})
		local tur0Cmd = cmd_log[1]
		cmd_log = {}
		igTurU.data.abilities[1].requirements = {}
		local tur1Ok = Survive.Behavior.FireAbilities(igTurU, {})
		local tur1Cmd = cmd_log[1]

		allure.attach_json("IG buff and turret phase casts", harness.to_json({
			buffAbilityId = buffCmd and buffCmd.abilityId or nil,
			buffTargetId = buffCmd and buffCmd.target.squads[1].id or nil,
			turretPhase0Id = tur0Cmd and tur0Cmd.abilityId or nil,
			turretPhase1Id = tur1Cmd and tur1Cmd.abilityId or nil,
		}))
		allure.step("Verify IG non-self buff and turret alternation", function()
			allure.check("acc_increase_damage buffs non-self ally",
				buffOk and buffCmd.abilityId == valid_abilities["ability\\core\\race_imperial_guard\\survive\\increase_damage_single_target"] and buffCmd.target.squads[1] == allyInfDmg)
			allure.check("First turret cast drops multilaser",
				tur0Ok and tur0Cmd.abilityId == valid_abilities["ability\\core\\race_imperial_guard\\survive\\drop_turret_multilaser"])
			allure.check("Second turret cast alternates to missile turret",
				tur1Ok and tur1Cmd.abilityId == valid_abilities["ability\\core\\race_imperial_guard\\survive\\drop_turret_missile"])
		end)
	end)

	allure.step("Verify Ork target_stab, Chaos consume/Tzeentch swaps, and Tau xv85/xv89 gating", function()
		local orkU, orkSq = make_ai_hero(75, "sbps\\core\\race_ork\\survive\\mekboy_hero", {
			"wargear\\wargear\\core\\race_ork\\weapon_melee\\survive\\choppa_n_basha",
		}, 0.90)
		world_squads = { orkSq, enemyInf }
		cmd_log = {}
		local orkOk = Survive.Behavior.FireAbilities(orkU, {})
		local orkCmd = cmd_log[1]

		local chU, chSq = make_ai_hero(80, "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero", {
			"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\consume",
		}, 0.60)
		chSq.entities[1].simvars["narcissist"] = 1
		world_squads = { chSq, enemyInf }
		cmd_log = {}
		local narcOk = Survive.Behavior.FireAbilities(chU, {})
		local narcCmd = cmd_log[1]

		chSq.entities[1].simvars["narcissist"] = 0
		cmd_log = {}
		local noDoppOk = Survive.Behavior.FireAbilities(chU, {})

		chU.minionList = { d = { summonedDoppelganger = true, sgroup = make_sgroup("live_dopp", make_squad(81, p_ai1)) } }
		chU.data.abilities[2].requirements = {}
		cmd_log = {}
		local doppOk = Survive.Behavior.FireAbilities(chU, {})
		local doppCmd = cmd_log[1]

		local csmU, csmSq = make_ai_hero(82, "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero", {
			"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\champion\\tzeentch_greater_sorcery",
			"wargear\\wargear\\core\\race_chaos\\accessories\\survive\\champion\\mark_of_tzeentch",
		}, 0.90)
		world_squads = { csmSq, enemyInf }
		cmd_log = {}
		local tzeentchOk = Survive.Behavior.FireAbilities(csmU, {})
		local tzeentchCmd = cmd_log[1]

		local markerToggleCleared = (Survive.data.wargear["wargear\\wargear\\core\\race_tau\\accessories\\survive\\markerlight"].behaviors[1] == nil)
		local tauU, tauSq = make_ai_hero(85, "sbps\\core\\race_tau\\survive\\commander_hero", {
			"wargear\\wargear\\core\\race_tau\\accessories\\survive\\missiles_antiarmor",
			"wargear\\wargear\\core\\race_tau\\accessories\\survive\\new\\photon_caster",
			"wargear\\wargear\\core\\race_tau\\armor\\survive\\crisis_xv8_default",
			"wargear\\wargear\\core\\race_tau\\armor\\survive\\new\\crisis_xv85_command",
			"wargear\\wargear\\core\\race_tau\\armor\\survive\\crisis_xv89_armored",
		}, 0.90)
		tauSq.entities[1].simvars["ls_tau_cant_attack"] = 1
		cmd_log = {}
		local tauOk = Survive.Behavior.FireAbilities(tauU, {})
		local tauCmd = cmd_log[1]

		allure.attach_json("Ork, Chaos, and Tau swap-pair outcomes", harness.to_json({
			orkTargetStab = orkCmd and orkCmd.abilityId or nil,
			chaosNarcissist = narcCmd and narcCmd.abilityId or nil,
			chaosNoDoppBlocked = (noDoppOk == false),
			chaosConsumeDopp = doppCmd and doppCmd.abilityId or nil,
			chaosTzeentchWarpfire = tzeentchCmd and tzeentchCmd.abilityId or nil,
			tauMarkerlightCleared = markerToggleCleared,
			tauPhotonEmp = tauCmd and tauCmd.abilityId or nil,
		}))
		allure.step("Verify Ork, Chaos, and Tau swap-pair invariants", function()
			allure.check("Ork target_stab targets nearby enemy",
				orkOk and orkCmd.abilityId == valid_abilities["ability\\core\\race_ork\\survive\\target_stab"] and orkCmd.target ~= nil and orkCmd.target.squads[1] == enemyInf)
			allure.check("Chaos narcissist=1 casts consume_narcissist",
				narcOk and narcCmd.abilityId == valid_abilities["ability\\core\\race_chaos\\survive\\consume_narcissist"])
			allure.check_eq("Chaos consume_doppelganger stays blocked without live doppelganger", noDoppOk, false)
			allure.check("Chaos consume_doppelganger casts with live doppelganger",
				doppOk and doppCmd.abilityId == valid_abilities["ability\\core\\race_chaos\\survive\\consume_doppelganger"])
			allure.check("mark_of_tzeentch casts warpfire instead of warpfire_nofavour",
				tzeentchOk and tzeentchCmd.abilityId == valid_abilities["ability\\core\\race_chaos\\survive\\tzeentch\\warpfire"])
			allure.check("Tau markerlight retains no empty ToggleAbilities behavior", markerToggleCleared)
			allure.check("Tau xv85+xv89 with ls_tau_cant_attack=1 casts photon_grenade_emp",
				tauOk and tauCmd.abilityId == valid_abilities["ability\\core\\race_tau\\survive\\photon_grenade_emp"])
		end)
	end)
end)

allure.case("necron_phylactery_siphon_mindshackle_and_orb", {
	name = "Necron Overlord enforces Siphon Heal hysteresis, summon cycling, and Resurrection Orb targeting",
	description = [[Necron Overlord AI must strip passive Phylactery toggles, engage Siphon Heal at low HP while locking out Mindshackle Scarabs (but keeping Summon Warriors upgrade exempt), disengage Siphon Heal cleanly upon recovery, cycle Summon Warriors phases, and aim Resurrection Orb at fallen allies.

This test verifies that:

1. passive `nec_phylactory` is stripped from the AI toggle table;
2. at 0.65 HP Siphon Heal toggles ON (`nec_siphon_heal_active = 1`), locking Mindshackle while `upgrade/summon_warriors` phase 0 remains exempt;
3. at 0.90 HP Siphon Heal toggles OFF, unlocking Mindshackle against non-hero/non-superheavy infantry, and the second summon cast cycles to `summon_warriors`;
4. `FindResurrectionOrbPosition` aims at the downed friendly hero's coordinates.

**Technical terms:**

1. `nec_siphon_heal_active` — entity simvar tracking Siphon Heal toggle state and gating Mindshackle.
2. `FindResurrectionOrbPosition` — Necron Resurrection Orb targeter locating downed allies.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Target Filtering & Exclusions",
	story = "Necron toggle hysteresis, summon cycling, and Resurrection Orb targeting",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local enemyInf = make_squad(500, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\inf", { unit = true, infantry = true })
	local enemyHero = make_squad(501, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\hero", { unit = true, hero = true })
	local enemySH = make_squad(503, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\baneblade", { unit = true, superheavy = true })

	local phylacteryCount = #Survive.data.wargear["wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_phylactory"].abilities
	local necU, necSq = make_ai_hero(90, "sbps\\core\\race_necron\\survive\\necron_overlord_hero", {
		"wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_area_siphon_heal",
		"wargear\\wargear\\core\\race_necron\\accessories\\survive\\nec_glyph_mindshackle",
		"wargear\\wargear\\core\\race_necron\\accessories\\survive\\summon_warriors",
	}, 0.65)
	local togBeh = nil
	for _, b in pairs(necU.behaviorList) do
		if b.name == "ToggleAbilities" then togBeh = b end
	end

	allure.step("Verify passive Phylactery strip and Siphon ON / Mindshackle lock / Summon phase 0", function()
		Survive.Behavior.ToggleAbilities.onInit(necU, togBeh)
		world_squads = { necSq, enemyInf }
		cmd_log = {}
		Survive.Behavior.FireToggleAbilities(necU, togBeh, "combat")
		local siphonOnCmd = cmd_log[1]
		local siphonOnCount = #cmd_log
		necSq.entities[1].simvars["nec_siphon_heal_active"] = 1

		cmd_log = {}
		local phase0Ok = Survive.Behavior.FireAbilities(necU, {})
		local phase0Cmd = cmd_log[1]

		allure.attach_json("Necron Siphon ON and summon phase 0", harness.to_json({
			phylacteryAbilityCount = phylacteryCount,
			siphonOnId = siphonOnCmd and siphonOnCmd.abilityId or nil,
			phase0Id = phase0Cmd and phase0Cmd.abilityId or nil,
		}))
		allure.step("Verify Phylactery strip, Siphon ON, and phase 0 exemption", function()
			allure.check_eq("Passive nec_phylactory stripped from toggle table", phylacteryCount, 0)
			allure.check("ToggleAbilities initialized", togBeh ~= nil)
			allure.check("Siphon Heal toggles ON at 0.65 HP",
				siphonOnCount == 1 and siphonOnCmd.abilityId == valid_abilities["ability\\core\\race_necron\\survive\\nec_area_siphon_heal"])
			allure.check("upgrade/summon_warriors phase 0 fires while Siphon locks Mindshackle",
				phase0Ok and phase0Cmd.abilityId == valid_abilities["ability\\core\\race_necron\\survive\\upgrade\\summon_warriors"])
		end)
	end)

	allure.step("Verify Siphon OFF hysteresis, Mindshackle unlock, summon phase 1, and Resurrection Orb", function()
		necSq.hp = 0.90
		cmd_log = {}
		Survive.Behavior.FireToggleAbilities(necU, togBeh, "combat")
		local siphonOffCount = #cmd_log
		local siphonOffCmd = cmd_log[1]
		local toggleStateAfterOff = necU[togBeh.toggleAbilities[1].id]
		necSq.entities[1].simvars["nec_siphon_heal_active"] = 0

		world_squads = { necSq, enemyHero, enemySH, enemyInf }
		cmd_log = {}
		local mindOk = Survive.Behavior.FireAbilities(necU, {})
		local mindCmd = cmd_log[1]

		necU.data.abilities[2].requirements = {}
		necSq.entities[1].simvars["nec_siphon_heal_active"] = 1
		cmd_log = {}
		local phase1Ok = Survive.Behavior.FireAbilities(necU, {})
		local phase1Cmd = cmd_log[1]

		local downedAlly = make_squad(95, p_host, make_pos(20, 20), 0.1, false)
		world_squads = { necSq, downedAlly, enemyInf }
		local orbPos = Survive.Targeting.FindResurrectionOrbPosition(necU, { distance = 45 })

		allure.attach_json("Necron recovery, Mindshackle, summon phase 1, and Orb position", harness.to_json({
			siphonOffId = siphonOffCmd and siphonOffCmd.abilityId or nil,
			toggleStateAfterOff = toggleStateAfterOff,
			mindshackleId = mindCmd and mindCmd.abilityId or nil,
			mindshackleTargetId = mindCmd and mindCmd.target.squads[1].id or nil,
			phase1Id = phase1Cmd and phase1Cmd.abilityId or nil,
			orbPos = orbPos and { x = orbPos.x, z = orbPos.z } or false,
		}))
		allure.step("Verify Siphon OFF, Mindshackle exclusions, summon phase 1, and Orb aim", function()
			allure.check("Siphon Heal toggles OFF cleanly at >= 0.88 HP",
				siphonOffCount == 1 and siphonOffCmd.abilityId == valid_abilities["ability\\core\\race_necron\\survive\\nec_area_siphon_heal"] and toggleStateAfterOff == false)
			allure.check("Mindshackle unlocks and targets infantry (excluding hero/superheavy)",
				mindOk and mindCmd.abilityId == valid_abilities["ability\\core\\race_necron\\survive\\nec_mindshackle_scarabs"] and mindCmd.target.squads[1] == enemyInf)
			allure.check("Summon Warriors cycles to phase 1 summon_warriors",
				phase1Ok and phase1Cmd.abilityId == valid_abilities["ability\\core\\race_necron\\survive\\summon_warriors"])
			allure.check("FindResurrectionOrbPosition aims at downed ally (20, 20)",
				orbPos ~= false and orbPos.x == 20 and orbPos.z == 20)
		end)
	end)
end)

allure.case("targeting_exclusions_and_empty_world_boundary", {
	name = "FindEnemyExcluding and FindAllyExcluding enforce type, energy, and empty-world boundaries",
	description = [[Exclusion targeters must filter out disallowed unit types, restrict required types such as non-carnifex vehicles for Haywire Grenades, select lowest-energy allies while skipping full-energy teammates or self, and return safely when no enemies exist in the arena.

This test verifies that:

1. an empty `world_squads` table causes `FindEnemyExcluding` to return `false` safely without errors;
2. `FindEnemyExcluding` skips hero/vehicle/turret/superheavy types and honors `requireTypes = {"vehicle"}` + `excludeTypes = {"carnifex"}`;
3. `FindAllyExcluding` (`which = "LowestEnergy"`, `maxEnergyAbs = 65`, `excludeSelf = true`) picks the low-energy ally and returns `false` when all allies exceed `maxEnergyAbs`.

**Technical terms:**

1. `FindEnemyExcluding` — SCAR targeter filtering nearby enemies by `requireTypes` and `excludeTypes`.
2. `FindAllyExcluding` — SCAR targeter supporting `LowestEnergy`, `maxEnergyAbs`, and `excludeSelf`.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Target Filtering & Exclusions",
	story = "Type exclusions, energy thresholds, and empty-world targeting boundary",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local necU, necSq = make_ai_hero(90, "sbps\\core\\race_necron\\survive\\necron_overlord_hero", {}, 0.90)
	local smU, smSq = make_ai_hero(60, "sbps\\core\\race_marine\\survive\\tactical_marine_hero", {}, 0.90)
	local enemyInf = make_squad(500, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\inf", { unit = true, infantry = true })
	local enemyHero = make_squad(501, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\hero", { unit = true, hero = true })
	local enemyVeh = make_squad(502, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\veh", { unit = true, vehicle = true })
	local enemySH = make_squad(503, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\baneblade", { unit = true, superheavy = true })
	local turretSq = make_squad(504, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\turret", { unit = true, turret = true })

	allure.step("Verify empty world_squads FindEnemyExcluding boundary", function()
		world_squads = {}
		local emptyTgt = Survive.Targeting.FindEnemyExcluding(necU, { distance = 25, excludeTypes = { "hero" } })
		allure.attach_json("Empty world FindEnemyExcluding result", harness.to_json({
			worldSquadCount = #world_squads,
			result = emptyTgt,
		}))
		allure.step("Verify empty world returns false cleanly", function()
			allure.check_eq("FindEnemyExcluding on empty world_squads returns false", emptyTgt, false)
		end)
	end)

	allure.step("Verify FindEnemyExcluding for horrify and entangle exclusions", function()
		world_squads = { enemyHero, enemyVeh, turretSq, enemyInf }
		local horrifyTgt = Survive.Targeting.FindEnemyExcluding(necU, { distance = 25, excludeTypes = { "turret", "vehicle", "hero" } })
		world_squads = { enemySH, enemyInf }
		local entangleTgt = Survive.Targeting.FindEnemyExcluding(necU, { distance = 25, excludeTypes = { "superheavy" } })

		allure.attach_json("Horrify and entangle target selections", harness.to_json({
			horrifyTargetId = horrifyTgt and horrifyTgt.squads[1].id or nil,
			entangleTargetId = entangleTgt and entangleTgt.squads[1].id or nil,
		}))
		allure.step("Verify horrify and entangle filter results", function()
			allure.check("Horrify skips hero/vehicle/turret and picks infantry", horrifyTgt ~= false and horrifyTgt.squads[1] == enemyInf)
			allure.check("Entangle excludes superheavy and picks infantry", entangleTgt ~= false and entangleTgt.squads[1] ~= enemySH and entangleTgt.squads[1] == enemyInf)
		end)
	end)

	allure.step("Verify Haywire requireTypes/excludeTypes and FindAllyExcluding LowestEnergy", function()
		local savedTypesFn = _G.Entity_IsOfType
		local savedEnergyFn = _G.Squad_GetEnergy
		local savedAlliesFn = Survive.Targeting.FindAllAllies
		local unitTypes = {}
		local sqEnergy = {}

		_G.Entity_IsOfType = function(ent, typeName)
			local sq = ent and ent.squad or ent
			return unitTypes[sq] and unitTypes[sq][typeName] == true or false
		end
		_G.Squad_GetEnergy = function(sq) return sqEnergy[sq] end

		local infSq = make_squad(901, p_enemy, make_pos(5, 0), 1.0, true)
		local carniSq = make_squad(902, p_enemy, make_pos(8, 0), 1.0, true)
		local vehSq = make_squad(903, p_enemy, make_pos(12, 0), 1.0, true)
		unitTypes[infSq] = { infantry = true }
		unitTypes[carniSq] = { vehicle = true, carnifex = true }
		unitTypes[vehSq] = { vehicle = true }
		world_squads = { smSq, infSq, carniSq, vehSq }
		local haywireTgt = Survive.Targeting.FindEnemyExcluding(smU, {
			distance = 25,
			requireTypes = { "vehicle" },
			excludeTypes = { "carnifex" },
		})

		local fullAlly = make_squad(904, p_ai1, make_pos(5, 0), 1.0, true)
		local lowAlly = make_squad(905, p_ai1, make_pos(8, 0), 1.0, true)
		sqEnergy[smSq] = 10
		sqEnergy[fullAlly] = 95
		sqEnergy[lowAlly] = 30
		Survive.Targeting.FindAllAllies = function()
			local g = make_sgroup("allies_tmp", smSq)
			SGroup_Add(g, fullAlly)
			SGroup_Add(g, lowAlly)
			return g
		end
		local energyTgt = Survive.Targeting.FindAllyExcluding(smU, {
			distance = 25,
			which = "LowestEnergy",
			maxEnergyAbs = 65,
			excludeSelf = true,
		})
		sqEnergy[lowAlly] = 80
		local energyNoneTgt = Survive.Targeting.FindAllyExcluding(smU, {
			distance = 25,
			which = "LowestEnergy",
			maxEnergyAbs = 65,
			excludeSelf = true,
		})

		_G.Entity_IsOfType = savedTypesFn
		_G.Squad_GetEnergy = savedEnergyFn
		Survive.Targeting.FindAllAllies = savedAlliesFn

		allure.attach_json("Haywire and LowestEnergy targeting outcomes", harness.to_json({
			haywireTargetId = haywireTgt and haywireTgt.squads[1].id or nil,
			lowEnergyTargetId = energyTgt and energyTgt.squads[1].id or nil,
			aboveThresholdResult = energyNoneTgt,
		}))
		allure.step("Verify Haywire and LowestEnergy constraints", function()
			allure.check("Haywire targets only non-carnifex vehicle",
				haywireTgt ~= false and SGroup_CountSpawned(haywireTgt) == 1 and SGroup_GetSpawnedSquadAt(haywireTgt, 1) == vehSq)
			allure.check("LowestEnergy skips self and high-energy ally to pick lowAlly",
				energyTgt ~= false and SGroup_CountSpawned(energyTgt) == 1 and SGroup_GetSpawnedSquadAt(energyTgt, 1) == lowAlly)
			allure.check_eq("LowestEnergy returns false when all allies exceed maxEnergyAbs", energyNoneTgt, false)
		end)
	end)
end)

allure.case("protector_moving_probe_sgroup_reuse", {
	name = "Protector moving behavior reuses single probe SGroup across ticks without leaking",
	description = [[Protector minions escorting a hero check the hero's last attacker and active attack targets every movement tick. To prevent engine SGroup exhaustion, the SCAR wrapper must allocate one reusable named probe SGroup and never leak new groups on subsequent ticks.

This test verifies that:

1. on the first `Protector["moving"]` tick, the protector attacks the friend's last attacker and allocates `lss_protector_probe` once;
2. when `last_attacker` clears, the protector falls back to the friend's active attack target while reusing the exact same probe group (`#created_sgroups == 1`).

**Technical terms:**

1. `lss_protector_probe` — reusable named SGroup created via `SGroup_CreateReplaceIfFound`.
2. `Survive.Behavior.Protector["moving"]` — SCAR override replacing the leaky stock behavior.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Protector & Summon Lifecycle",
	story = "Reusable SGroup probe in Protector moving behavior",
	layer = "module",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local enemyInf = make_squad(500, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\inf", { unit = true, infantry = true })
	local enemyVeh = make_squad(502, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\veh", { unit = true, vehicle = true })
	local friendSq = make_squad(600, p_host, make_pos(0, 0))
	local friendSg = make_sgroup("protector_friend_sg", friendSq)
	local protectorSelf = { player = p_host, sgroup = make_sgroup("protector_unit_sg", make_squad(601, p_host, make_pos(2, 0))) }

	allure.step("Run two Protector moving ticks with last attacker and attack-target fallback", function()
		last_attacker_by_sg[friendSg] = enemyInf
		attack_targets_by_sq[friendSq] = enemyVeh
		created_sgroups = {}
		cmd_log = {}
		local tick1Ok = Survive.Behavior.Protector["moving"](protectorSelf, { friend = friendSg })
		local tick1CmdCount = #cmd_log
		local tick1Cmd = cmd_log[1]
		local tick1TargetSq = tick1Cmd and tick1Cmd.target and tick1Cmd.target.squads[1] or nil
		local groupsAfterTick1 = #created_sgroups
		local probeName = created_sgroups[1] and created_sgroups[1].name or nil

		last_attacker_by_sg[friendSg] = nil
		cmd_log = {}
		local tick2Ok = Survive.Behavior.Protector["moving"](protectorSelf, { friend = friendSg })
		local tick2CmdCount = #cmd_log
		local tick2Cmd = cmd_log[1]
		local tick2TargetSq = tick2Cmd and tick2Cmd.target and tick2Cmd.target.squads[1] or nil
		local groupsAfterTick2 = #created_sgroups

		allure.attach_json("Protector moving probe allocation trace", harness.to_json({
			tick1TargetId = tick1TargetSq and tick1TargetSq.id or nil,
			tick2TargetId = tick2TargetSq and tick2TargetSq.id or nil,
			groupsAfterTick1 = groupsAfterTick1,
			groupsAfterTick2 = groupsAfterTick2,
			probeName = probeName,
		}))
		allure.step("Verify target priority and zero-leak SGroup reuse", function()
			allure.check_eq("First tick returns true", tick1Ok, true)
			allure.check("First tick attacks last attacker", tick1CmdCount == 1 and tick1Cmd.cmd == "attack" and tick1TargetSq == enemyInf)
			allure.check("First tick allocates lss_protector_probe once", groupsAfterTick1 == 1 and probeName == "lss_protector_probe")
			allure.check_eq("Second tick returns true", tick2Ok, true)
			allure.check("Second tick falls back to friend's active attack target", tick2CmdCount == 1 and tick2Cmd.cmd == "attack" and tick2TargetSq == enemyVeh)
			allure.check_eq("Repeated ticks reuse probe without creating new groups", groupsAfterTick2, 1)
		end)
	end)
end)

allure.case("protector_and_dreadnought_spawn_rollback_and_limits", {
	name = "Protector and Dreadnought spawners guard invalid casters, enforce duplicate cap, and roll back aborted spawns",
	description = [[Delayed protector and Dreadnought spawns must reject invalid casters, refuse duplicate spawns when `noRespawn` is active and the simvar limit is reached, preserve standalone `minion_nimbus` parity, and roll back active simvar counters if the caster dies before the delay finishes.

This test verifies that:

1. nil and unregistered casters return `false` safely for both `Action_SpawnProtectorUnitForPlayer` and `Action_SpawnDreadnoughtForPlayer`;
2. `Action_SpawnProtectorUnitForPlayer` refuses duplicate spawning (`simVar >= 1` with `noRespawn = true`), keeping `shield_drone_alive == 1` with zero scheduled callbacks;
3. an aborted delayed protector or Dreadnought spawn rolls back its simvar counter to `0`, while standalone LSS equips `minion_nimbus` and a live Dreadnought registers `dread_nocrash` and decrements on death.

**Technical terms:**

1. `noRespawn` — flag enforcing `simVar < 1` before queuing a delayed protector spawn.
2. `dread_nocrash` — Final Stand entity/squad group tracking summoned walkers.
3. `minion_nimbus` — standalone LSS protector wargear omitted in LSSFS.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Protector & Summon Lifecycle",
	story = "Protector duplicate-limit refusal, rollback, and Dreadnought lifecycle",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local casterSq = make_squad(610, p_host, make_pos(3, 3))
	local casterHero = Survive.Unit:New(p_host)
	casterHero.sgroup = make_sgroup("caster610", casterSq)
	Survive.assets.entities[casterSq.entities[1].id] = casterHero

	allure.step("Verify nil and unregistered caster guards", function()
		local nilProt = Action_SpawnProtectorUnitForPlayer(nil, make_pos(0, 0), "Shield Drone", "shield_drone_alive", 0, 35)
		local unregProt = Action_SpawnProtectorUnitForPlayer(make_squad(9999, p_host).entities[1], make_pos(0, 0), "Shield Drone", "shield_drone_alive", 0, 35)
		local nilDread = Action_SpawnDreadnoughtForPlayer(nil, make_pos(0, 0), p_host)

		allure.attach_json("Invalid caster guard returns", harness.to_json({
			nilProt = nilProt,
			unregProt = unregProt,
			nilDread = nilDread,
		}))
		allure.step("Verify invalid casters are safely rejected", function()
			allure.check_eq("Protector rejects nil caster", nilProt, false)
			allure.check_eq("Protector rejects unregistered caster", unregProt, false)
			allure.check_eq("Dreadnought rejects nil caster", nilDread, false)
		end)
	end)

	allure.step("Verify duplicate-limit refusal when simVar >= 1 and aborted delayed protector rollback", function()
		created_sgroups = {}
		cmd_log = {}
		Action_SpawnProtectorUnitForPlayer(casterSq.entities[1], make_pos(6, 6), "Shield Drone", "shield_drone_alive", 2, 35, true, false)
		local groupsOnSpawn = #created_sgroups
		local simVarQueued = casterHero:GetSimVariable("shield_drone_alive")

		local dupCmdsBefore = #cmd_log
		local dupGroupsBefore = #created_sgroups
		local dupRes = Action_SpawnProtectorUnitForPlayer(casterSq.entities[1], make_pos(6, 6), "Shield Drone", "shield_drone_alive", 2, 35, true, false)
		local simVarAfterDup = casterHero:GetSimVariable("shield_drone_alive")
		local dupAddedCmds = #cmd_log - dupCmdsBefore
		local dupAddedGroups = #created_sgroups - dupGroupsBefore

		casterHero.sgroup.squads = {}
		cmd_log[#cmd_log].fn()
		local simVarAfterAbort = casterHero:GetSimVariable("shield_drone_alive")

		allure.attach_json("Protector duplicate limit and abort rollback", harness.to_json({
			groupsOnSpawn = groupsOnSpawn,
			simVarQueued = simVarQueued,
			duplicateReturn = dupRes,
			simVarAfterDuplicate = simVarAfterDup,
			duplicateAddedCallbacks = dupAddedCmds,
			duplicateAddedGroups = dupAddedGroups,
			simVarAfterAbort = simVarAfterAbort,
		}))
		allure.step("Verify duplicate-limit refusal and aborted spawn rollback", function()
			allure.check_eq("Protector spawn reuses caster sgroup with zero new groups", groupsOnSpawn, 0)
			allure.check_eq("Queued protector increments shield_drone_alive to 1", simVarQueued, 1)
			allure.check_eq("Duplicate spawn with simVar >= 1 returns false", dupRes, false)
			allure.check_eq("Duplicate refusal keeps shield_drone_alive at 1", simVarAfterDup, 1)
			allure.check_eq("Duplicate refusal schedules 0 new callbacks", dupAddedCmds, 0)
			allure.check_eq("Duplicate refusal creates 0 new groups", dupAddedGroups, 0)
			allure.check_eq("Aborted delayed spawn rolls back shield_drone_alive to 0", simVarAfterAbort, 0)
		end)
	end)

	allure.step("Verify standalone LSS minion_nimbus parity and Dreadnought rollback/death lifecycle", function()
		casterHero.sgroup.squads = { casterSq }
		_G.LssFsMissionOverlayInstalled = nil
		_G.LssFsMissionRuntimeInstalled = nil
		cmd_log = {}
		Action_SpawnProtectorUnitForPlayer(casterSq.entities[1], make_pos(6, 6), "Shield Drone", "shield_drone_alive", 0, 35, false, false)
		cmd_log[#cmd_log].fn()
		local lssEquipped = last_spawned_unit and last_spawned_unit.equippedWargear and last_spawned_unit.equippedWargear[1] or nil
		_G.LssFsMissionOverlayInstalled = true
		_G.LssFsMissionRuntimeInstalled = true

		created_sgroups = {}
		cmd_log = {}
		kill_listeners = {}
		casterHero.sgroup.squads = {}
		Action_SpawnDreadnoughtForPlayer(casterSq.entities[1], make_pos(8, 8), p_ally_npc)
		local dreadGroupsOnQueue = #created_sgroups
		local dreadQueuedVar = casterHero:GetSimVariable("dreadnought_alive")
		cmd_log[#cmd_log].fn()
		local dreadRolledBackVar = casterHero:GetSimVariable("dreadnought_alive")

		casterHero.sgroup.squads = { casterSq }
		cmd_log = {}
		kill_listeners = {}
		Action_SpawnDreadnoughtForPlayer(casterSq.entities[1], make_pos(8, 8), p_ally_npc)
		cmd_log[#cmd_log].fn()
		local dreadActiveVar = casterHero:GetSimVariable("dreadnought_alive")
		local dreadNoCrashCount = EGroup_CountSpawned(EGroup_FromName("dread_nocrash"))
		kill_listeners[#kill_listeners].fn()
		local dreadAfterDeathVar = casterHero:GetSimVariable("dreadnought_alive")

		allure.attach_json("LSS minion_nimbus and Dreadnought lifecycle", harness.to_json({
			lssEquipped = lssEquipped,
			dreadQueuedVar = dreadQueuedVar,
			dreadRolledBackVar = dreadRolledBackVar,
			dreadActiveVar = dreadActiveVar,
			dreadNoCrashCount = dreadNoCrashCount,
			dreadAfterDeathVar = dreadAfterDeathVar,
		}))
		allure.step("Verify LSS minion_nimbus equip and Dreadnought simvar tracking", function()
			allure.check("Standalone LSS protector equips minion_nimbus",
				lssEquipped ~= nil and string.find(lssEquipped, "minion_nimbus", 1, true) ~= nil)
			allure.check("Dreadnought spawn creates 0 leaked groups and increments dreadnought_alive",
				dreadGroupsOnQueue == 0 and dreadQueuedVar == 1)
			allure.check_eq("Aborted Dreadnought spawn rolls back dreadnought_alive to 0", dreadRolledBackVar, 0)
			allure.check("Active Dreadnought tracks dreadnought_alive == 1 and populates dread_nocrash",
				dreadActiveVar == 1 and dreadNoCrashCount >= 1)
			allure.check_eq("Dreadnought death listener decrements dreadnought_alive to 0", dreadAfterDeathVar, 0)
		end)
	end)
end)

allure.case("rev_protector_and_mortis_spawn_lifecycle", {
	name = "Wraithlord and Mortis Dreadnought spawners track isolated simvars and handle death/abort",
	description = [[Eldar Wraithlord protectors (`Action_SpawnRevProtectorUnitForPlayer`) and Space Marine Mortis Dreadnoughts (`Action_SpawnMortisForPlayer`) must track their own simulation variables (`ls_wraithlord_alive` and `ls_mortis_alive`) without colliding with `dreadnought_alive`, and roll back cleanly when cancelled.

This test verifies that:

1. `Action_SpawnRevProtectorUnitForPlayer` rejects nil casters, registers the squad in `dread_nocrash`, decrements `ls_wraithlord_alive` via `Survive_RegisterMinionDeathEvent`, and rolls back on abort;
2. `Action_SpawnMortisForPlayer` tracks `ls_mortis_alive` independently of `dreadnought_alive`, decrements on entity death, and rolls back on abort.

**Technical terms:**

1. `ls_wraithlord_alive` — simvar counting active summoned Wraithlords.
2. `ls_mortis_alive` — simvar counting active Mortis Dreadnoughts separately from `dreadnought_alive`.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Protector & Summon Lifecycle",
	story = "Wraithlord and Mortis Dreadnought isolated simvar lifecycles",
	layer = "integration",
	owner = "lss-mission",
	severity = "critical",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local casterSq = make_squad(610, p_host, make_pos(3, 3))
	local casterHero = Survive.Unit:New(p_host)
	casterHero.sgroup = make_sgroup("caster610", casterSq)
	Survive.assets.entities[casterSq.entities[1].id] = casterHero

	allure.step("Verify Action_SpawnRevProtectorUnitForPlayer lifecycle and abort rollback", function()
		local nilRev = Action_SpawnRevProtectorUnitForPlayer(nil, make_pos(0, 0), "Wraithlord Melee", "ls_wraithlord_alive", 0, 35)
		created_sgroups = {}
		cmd_log = {}
		kill_listeners = {}
		Action_SpawnRevProtectorUnitForPlayer(casterSq.entities[1], make_pos(9, 9), "Wraithlord Melee", "ls_wraithlord_alive", 0, 35, true)
		local groupsCreated = #created_sgroups
		cmd_log[#cmd_log].fn()
		local activeVar = casterHero:GetSimVariable("ls_wraithlord_alive")
		local noCrashCount = SGroup_CountSpawned(SGroup_FromName("dread_nocrash"))
		local listenerCount = #kill_listeners
		last_spawned_unit.sgroup.squads = {}
		kill_listeners[1].fn()
		local afterDeathVar = casterHero:GetSimVariable("ls_wraithlord_alive")

		casterHero.sgroup.squads = {}
		cmd_log = {}
		Action_SpawnRevProtectorUnitForPlayer(casterSq.entities[1], make_pos(9, 9), "Wraithlord Melee", "ls_wraithlord_alive", 1, 35, false)
		cmd_log[#cmd_log].fn()
		local afterAbortVar = casterHero:GetSimVariable("ls_wraithlord_alive")
		casterHero.sgroup.squads = { casterSq }

		allure.attach_json("RevProtector Wraithlord lifecycle", harness.to_json({
			nilReturn = nilRev,
			groupsCreated = groupsCreated,
			activeVar = activeVar,
			noCrashCount = noCrashCount,
			listenerCount = listenerCount,
			afterDeathVar = afterDeathVar,
			afterAbortVar = afterAbortVar,
		}))
		allure.step("Verify Wraithlord tracking, dread_nocrash entry, and rollback", function()
			allure.check_eq("Nil caster rejected", nilRev, false)
			allure.check_eq("Zero extra groups created", groupsCreated, 0)
			allure.check_eq("Active Wraithlord sets ls_wraithlord_alive == 1", activeVar, 1)
			allure.check("RevProtector records squad in dread_nocrash", noCrashCount >= 1)
			allure.check_eq("Minion death listener registered", listenerCount, 1)
			allure.check_eq("Wraithlord death decrements ls_wraithlord_alive to 0", afterDeathVar, 0)
			allure.check_eq("Aborted RevProtector spawn rolls back ls_wraithlord_alive to 0", afterAbortVar, 0)
		end)
	end)

	allure.step("Verify Action_SpawnMortisForPlayer tracks ls_mortis_alive without corrupting dreadnought_alive", function()
		casterHero.simVariables["dreadnought_alive"] = 1
		cmd_log = {}
		kill_listeners = {}
		Action_SpawnMortisForPlayer(casterSq.entities[1], make_pos(11, 11), p_ally_npc)
		local mortisQueuedVar = casterHero:GetSimVariable("ls_mortis_alive")
		cmd_log[#cmd_log].fn()
		local mortisListeners = #kill_listeners
		kill_listeners[1].fn()
		local mortisAfterDeath = casterHero:GetSimVariable("ls_mortis_alive")
		local dreadStillActive = casterHero:GetSimVariable("dreadnought_alive")

		casterHero.sgroup.squads = {}
		cmd_log = {}
		Action_SpawnMortisForPlayer(casterSq.entities[1], make_pos(11, 11), p_ally_npc)
		cmd_log[#cmd_log].fn()
		local mortisAfterAbort = casterHero:GetSimVariable("ls_mortis_alive")

		allure.attach_json("Mortis Dreadnought simvar isolation", harness.to_json({
			mortisQueuedVar = mortisQueuedVar,
			mortisListeners = mortisListeners,
			mortisAfterDeath = mortisAfterDeath,
			dreadStillActive = dreadStillActive,
			mortisAfterAbort = mortisAfterAbort,
		}))
		allure.step("Verify isolated ls_mortis_alive tracking and rollback", function()
			allure.check_eq("Mortis spawn sets ls_mortis_alive == 1", mortisQueuedVar, 1)
			allure.check_eq("Mortis kill listener registered", mortisListeners, 1)
			allure.check_eq("Mortis death decrements ls_mortis_alive to 0", mortisAfterDeath, 0)
			allure.check_eq("dreadnought_alive remains untouched at 1", dreadStillActive, 1)
			allure.check_eq("Aborted Mortis spawn rolls back ls_mortis_alive to 0", mortisAfterAbort, 0)
		end)
	end)
end)

allure.case("ork_teleport_leaky_armor_and_vehicle_move_grants", {
	name = "Ork Leaky Armor, Random Teleport, entity-to-caster teleport, and vehicle move grants enforce guards",
	description = [[Ork teleportation and mine-drop actions must safely handle nil targets and dead squads while deleting temporary groups, and player vehicle control abilities (Tank and Chimera move commands) must never be granted to enemy clones.

This test verifies that:

1. `Action_LeakyArmor` ignores nil casters, issues `leaky_mine`, and deletes its temporary SGroup;
2. `Action_RandomOrkTeleport` ignores nil casters, plays the leave animation, skips the arrive animation if the squad dies before 0.3s, and deletes its temporary SGroup;
3. `Action_TeleportEntitySquadToCaster` ignores nil targets and teleports a valid target entity's squad to the caster;
4. `Action_AddTankMoveAbility` and `Action_AddChimeraMoveAbility` skip enemy clones while granting 3 abilities to the allied host.

**Technical terms:**

1. `Action_LeakyArmor` — Ork mine drop helper creating and deleting a temporary SGroup.
2. `Action_RandomOrkTeleport` — Ork random-position jump with `teleport_leave` / `teleport_arrive` animator hooks.
3. `Action_AddTankMoveAbility` / `Action_AddChimeraMoveAbility` — player vehicle control ability grant helpers.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Final Stand Mission Runtime Hooks",
	story = "Ork utility actions, entity teleport, and vehicle ability grants",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local casterSq = make_squad(610, p_host, make_pos(3, 3))
	local enemySq1 = make_squad(21, p_enemy, make_pos(10, 0))
	local tpSquad = make_squad(620, p_host, make_pos(14, 14))

	allure.step("Verify Action_LeakyArmor nil guard and temporary SGroup cleanup", function()
		local nilLeaky = Action_LeakyArmor(nil, nil)
		created_sgroups = {}
		cmd_log = {}
		Action_LeakyArmor(casterSq.entities[1], nil)
		allure.attach_json("LeakyArmor cast and cleanup", harness.to_json({
			nilReturn = nilLeaky,
			commands = summarize_cmd_log(cmd_log),
			groupCount = #created_sgroups,
			groupDeleted = created_sgroups[1] and created_sgroups[1].deleted == true,
		}))
		allure.step("Verify LeakyArmor cast and group deletion", function()
			allure.check_eq("Action_LeakyArmor(nil) returns false", nilLeaky, false)
			allure.check("Issues squad_ability_pos for leaky_mine",
				#cmd_log == 1 and cmd_log[1].cmd == "squad_ability_pos" and cmd_log[1].abilityId == valid_abilities["ability\\core\\race_ork\\survive\\leaky_mine"])
			allure.check("Deletes temporary SGroup immediately", #created_sgroups == 1 and created_sgroups[1].deleted == true)
		end)
	end)

	allure.step("Verify Action_RandomOrkTeleport dead-squad arrive skip and group cleanup", function()
		local nilTp = Action_RandomOrkTeleport(nil, nil)
		created_sgroups = {}
		cmd_log = {}
		anim_log = {}
		Action_RandomOrkTeleport(tpSquad, nil)
		local tpGroup = created_sgroups[1]
		local groupCount = #created_sgroups
		local leaveAnim = anim_log[1] and anim_log[1].action or nil
		local cmdKinds = {
			cmd_log[1] and cmd_log[1].cmd,
			cmd_log[2] and cmd_log[2].cmd,
			cmd_log[3] and cmd_log[3].cmd,
		}
		tpGroup.squads = {}
		cmd_log[2].fn()
		local animCountAfterDeadArrive = #anim_log
		cmd_log[3].fn()
		local groupDeleted = tpGroup.deleted == true

		allure.attach_json("RandomOrkTeleport lifecycle", harness.to_json({
			nilReturn = nilTp,
			groupCount = groupCount,
			leaveAnim = leaveAnim,
			cmdKinds = cmdKinds,
			animCountAfterDeadArrive = animCountAfterDeadArrive,
			groupDeleted = groupDeleted,
		}))
		allure.step("Verify Ork teleport animation guard and cleanup", function()
			allure.check_eq("Action_RandomOrkTeleport(nil) returns false", nilTp, false)
			allure.check("Allocates 1 temporary SGroup", groupCount == 1 and tpGroup ~= nil)
			allure.check_eq("Plays teleport_leave animation", leaveAnim, "Abilities\\Ork\\teleport_leave")
			allure.check("Queues squad_ability_pos followed by 2 oneshots",
				#cmd_log == 3 and cmdKinds[1] == "squad_ability_pos" and cmdKinds[2] == "oneshot" and cmdKinds[3] == "oneshot")
			allure.check_eq("Arrive animation skipped when squad is dead", animCountAfterDeadArrive, 1)
			allure.check_eq("Cleanup deletes temporary SGroup", groupDeleted, true)
		end)
	end)

	allure.step("Verify Action_TeleportEntitySquadToCaster and vehicle move ability grant isolation", function()
		local nilEntTp = Action_TeleportEntitySquadToCaster(casterSq.entities[1], nil)
		cmd_log = {}
		Action_TeleportEntitySquadToCaster(casterSq.entities[1], tpSquad.entities[1])
		local tpCmd = cmd_log[1]

		granted_abilities = {}
		Action_AddTankMoveAbility(enemySq1.entities[1], nil)
		Action_AddChimeraMoveAbility(enemySq1.entities[1], nil)
		local enemyGrants = granted_abilities[Player_GetID(p_enemy)]

		Action_AddTankMoveAbility(casterSq.entities[1], nil)
		Action_AddChimeraMoveAbility(casterSq.entities[1], nil)
		local hostGrantCount = #(granted_abilities[Player_GetID(p_host)] or {})

		allure.attach_json("Entity teleport and vehicle ability grants", harness.to_json({
			nilTargetReturn = nilEntTp,
			teleportSquadId = tpCmd and tpCmd.sq and tpCmd.sq.id or nil,
			enemyGrantsPresent = (enemyGrants ~= nil),
			hostGrantCount = hostGrantCount,
		}))
		allure.step("Verify entity teleport and host-only vehicle move grants", function()
			allure.check_eq("Action_TeleportEntitySquadToCaster ignores nil target", nilEntTp, false)
			allure.check("Teleports valid target entity's squad", #cmd_log == 1 and tpCmd.cmd == "teleport" and tpCmd.sq == tpSquad)
			allure.check("Enemy clones receive zero Tank/Chimera move grants", enemyGrants == nil)
			allure.check_eq("Allied host receives 3 Tank/Chimera move abilities", hostGrantCount, 3)
		end)
	end)
end)

allure.case("chaos_fissures_lss_vs_lssfs_cadence", {
	name = "ChaosFissures uses 6-14s interval in standalone LSS versus 1-3s in Final Stand",
	description = [[Chaos Fissures fires far more frequently in Final Stand (1 to 3 seconds) than in standalone LSS (6 to 14 seconds).

This test verifies that when Final Stand runtime flags are cleared, `Survive_ChaosFissures` schedules the `+6` second window, holds fire at `+3` seconds, and casts once `+7` seconds have elapsed.

**Technical terms:**

1. `chaosFissureTime` — per-unit timestamp holding the next Chaos Fissures trigger time.
2. `LssFsMissionOverlayInstalled` / `LssFsMissionRuntimeInstalled` — flags switching between LSS (6..14s) and LSSFS (1..3s) cadence.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Ability Runtime & Co-op Isolation",
	story = "Standalone LSS vs LSSFS Chaos Fissures cadence",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(false)
	local sorcSq = make_squad(10, p_ai1, make_pos(0, 0), 0.5, true, "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero")
	local sorcUnit = { player = p_ai1, team = 0, sgroup = make_sgroup("sorc", sorcSq) }
	Survive.assets.entities[sorcSq.entities[1].id] = sorcUnit
	local wrongTargetSq = make_squad(99, p_enemy, make_pos(5, 0))

	allure.step("Advance world_time across +0s, +3s, and +7s in standalone LSS mode", function()
		cmd_log = {}
		world_time = 20.0
		Survive_ChaosFissures(sorcSq, wrongTargetSq)
		local scheduledTime = sorcUnit.chaosFissureTime

		world_time = 23.0
		Survive_ChaosFissures(sorcSq, wrongTargetSq)
		local cmdsAt23 = #cmd_log

		world_time = 27.0
		Survive_ChaosFissures(sorcSq, wrongTargetSq)
		local cmdsAt27 = #cmd_log
		local castCmd = cmd_log[1]

		allure.attach_json("ChaosFissures LSS cadence trace", harness.to_json({
			scheduledTime = scheduledTime,
			cmdsAt23s = cmdsAt23,
			cmdsAt27s = cmdsAt27,
			castCmd = summarize_cmd(castCmd),
		}))
		allure.step("Verify 6-second LSS cadence behavior", function()
			allure.check_eq("Scheduled trigger time is 26.0 (20 + 6)", scheduledTime, 26.0)
			allure.check_eq("Does not fire early at 23.0s", cmdsAt23, 0)
			allure.check("Fires player_ability_pos at 27.0s", cmdsAt27 == 1 and castCmd.cmd == "player_ability_pos")
		end)
	end)
end)

allure.case("find_ally_vehicle_egroup_reuse_and_limited_death_nil", {
	name = "FindAllyVehicle reuses per-unit EGroup across ticks and limited death listener tolerates nil caster",
	description = [[Repeated AI ticks calling `FindAllyVehicle` with `returnEntity = true` must reuse the same per-unit named entity group rather than allocating new engine EGroups each tick, while `Survive_RegisterLimitedDeathEvent` must safely skip UI tab binding when given a `nil` caster unit.

This test verifies that:

1. two consecutive `FindAllyVehicle(returnEntity = true)` calls return the identical `EGroup` with 1 entity and 0 newly created anonymous groups;
2. `Survive_RegisterLimitedDeathEvent` with a `nil` `casterUnit` completes without errors and attaches 0 minion tabs.

**Technical terms:**

1. `EGroup_CreateIfNotFound` — named EGroup allocator reused across `FindAllyVehicle` evaluations.
2. `Survive_RegisterLimitedDeathEvent` — death-listener helper guarded against nil `casterUnit`.]],
	epic = "Match Execution & SCAR Runtime",
	feature = "Protector & Summon Lifecycle",
	story = "Entity-group reuse and nil-caster death listener safety",
	layer = "module",
	owner = "lss-mission",
	severity = "normal",
	language = "lua",
	tags = { "lua", "scar" },
}, function()
	reset_world(true)
	local smU, smSq = make_ai_hero(60, "sbps\\core\\race_marine\\survive\\tactical_marine_hero", {}, 0.90)
	local smDread = make_squad(61, p_host, make_pos(5, 0), 0.50, true, "sbps\\core\\race_marine\\dreadnought_protector", { unit = true, vehicle = true })
	local enemyInf = make_squad(500, p_enemy, make_pos(6, 0), 0.9, true, "sbps\\inf", { unit = true, infantry = true })

	allure.step("Verify FindAllyVehicle EGroup reuse across consecutive ticks", function()
		world_squads = { smSq, smDread, enemyInf }
		created_egroups = {}
		local vehEg1 = Survive.Targeting.FindAllyVehicle(smU, { distance = 30, returnEntity = true })
		local countAfter1 = #created_egroups
		created_egroups = {}
		local vehEg2 = Survive.Targeting.FindAllyVehicle(smU, { distance = 30, returnEntity = true })
		local countAfter2 = #created_egroups

		allure.attach_json("FindAllyVehicle EGroup reuse", harness.to_json({
			sameEgroupReturned = (vehEg1 == vehEg2),
			entityCount = vehEg2 and #vehEg2.entities or 0,
			groupsCreatedTick1 = countAfter1,
			groupsCreatedTick2 = countAfter2,
		}))
		allure.step("Verify EGroup identity and zero extra allocations on repeat tick", function()
			allure.check("Returns non-false identical EGroup across ticks", vehEg1 ~= false and vehEg1 == vehEg2)
			allure.check_eq("EGroup contains 1 entity", #vehEg2.entities, 1)
			allure.check_eq("Repeat tick creates 0 new EGroups", countAfter2, 0)
		end)
	end)

	allure.step("Verify Survive_RegisterLimitedDeathEvent tolerates nil casterUnit", function()
		minionTabs = {}
		local p1Sq = make_squad(30, p_host, make_pos(0, 0))
		local enemySq1 = make_squad(21, p_enemy, make_pos(10, 0))
		local nilCasterSg = make_sgroup("nil_caster_sg", p1Sq)
		local nilMinionSg = make_sgroup("nil_minion_sg", enemySq1)
		Survive_RegisterLimitedDeathEvent(nilCasterSg, nil, nilMinionSg, nil, "nil_cap", false)
		allure.attach_json("Nil casterUnit limited death listener result", harness.to_json({
			minionTabCount = #minionTabs,
		}))
		allure.step("Verify zero minion tabs attached", function()
			allure.check_eq("Nil casterUnit skips UI_AddMinionTab safely", #minionTabs, 0)
		end)
	end)
end)

print("ability_mechanics_lua_test: ALL PASSED")
