#include "tests/support/allure_test_helpers.h"
#include "tests/support/lua_allure_host.h"

#include <ostream>
#include <string>
#include <vector>

namespace {

struct LuaCaseSpec {
    const char* suiteTag;
    const char* scriptPath;
    const char* caseId;
    const char* inputArgPath;
};

void PrintTo(const LuaCaseSpec& spec, std::ostream* os) {
    *os << spec.suiteTag << "_" << spec.caseId;
}

class LuaMissionAllureSuite : public ::testing::TestWithParam<LuaCaseSpec> {};

TEST_P(LuaMissionAllureSuite, RunLuaScenario) {
    const LuaCaseSpec& spec = GetParam();
    allure::test()
        .hiddenParameter("lua_script", spec.scriptPath)
        .hiddenParameter("lua_case_id", spec.caseId);

    std::vector<std::string> args;
    if (spec.inputArgPath != nullptr && *spec.inputArgPath != '\0') {
        args.push_back(lss::test::ResolvePublicPath(spec.inputArgPath));
    }

    const lss::test::LuaRunResult result =
        lss::test::RunLuaSuiteCase(spec.scriptPath, spec.caseId, args);
    EXPECT_TRUE(result.passed) << result.errorMessage;
}

const std::vector<LuaCaseSpec>& AllLuaCases() {
    static const std::vector<LuaCaseSpec> kCases = {
        // 1. Configured host receiver (10 cases)
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "random_companion_level_gear_filtering", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "host_only_ordinal_gating", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "configured_payload_decoder_boundaries", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "host_solo_and_ai_mode_loadout_override", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "host_spawn_setup_reauthorization_and_companion_coexistence", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "local_host_chapter_paint_routing", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "two_human_lockstep_host_and_guest_routing", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "three_human_host_and_guests_routing", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "three_human_authored_palette_ownership", "scripts/game_inputs/templates/configured_receiver.scar.in"},
        {"Receiver", "tests/packaging/configured_host_receiver_test.lua", "authored_human_palette_decoder_boundaries", "scripts/game_inputs/templates/configured_receiver.scar.in"},

        // 2. Final Stand mission overlay (9 cases)
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "solo_host_only_party_and_xp_block", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "solo_farseer_ready_and_back_loadouts", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "custom_and_random_companion_slot_fallback", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "frozen_random_non_stock_companion_kits", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "two_human_ai_open_perspectives_and_end_hook", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "three_human_ai_open_perspectives", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "twin_captains_authored_palette_ownership", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "malformed_companion_plan_rejections", "assets/final_stand/scar/final_stand_companion_loadout.scar"},
        {"Overlay", "tests/lua/test_final_stand_mission_overlay.lua", "final_stand_native_passthrough", "assets/final_stand/scar/final_stand_companion_loadout.scar"},

        // 3. Final Stand Ork tank & vehicle scenarios (16 cases)
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "match_start_helpers_and_fallbacks", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "looted_tank_spawn_and_death_listener", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "looted_tank_autonomous_target_priority", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "tank_move_interrupt_and_resume", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "boomshot_interrupt_and_resume", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "tank_regroup_owner_defense_and_lost_target", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "scenario_safe_lookups_from_python", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "chimera_and_deff_dread_autonomous_vehicles", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "ranger_protector_spawn_and_cleanup", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "cadre_and_spore_mine_protector_behaviors", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "squad_color_and_coop_retreat_positions", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "bounce_fireball_caster_ownership", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "necron_ancient_awakening_lifecycle", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "guard_retinue_stance_switching", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "unique_revivable_protector_guards", ""},
        {"OrkTank", "tests/lua/test_final_stand_ork_tank.lua", "nightbringer_and_allied_fow_sharing", ""},

        // 4. AI companion tactics (24 cases)
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "wargear_table_patches_and_validation", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "behavior_injection_and_toggle_init", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "revive_commitment_and_lethal_abort", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "multi_ai_distinct_revive_claims", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "victory_point_capture_and_defense_priority", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "defensive_heal_priority_and_low_hp_jump_block", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "between_waves_regroup_toward_human", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "combat_dispatch_revive_and_retreat_recovery", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "vp_capture_lifecycle_and_mass_confusion_gates", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "support_aware_jump_and_protection_priority", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "teleportation_rune_ally_extraction_matrix", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "init_behavior_malformed_list_resilience", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "native_ability_target_routing_and_range_gates", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "shared_wargear_cost_and_toggle_energy_gates", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "guard_retreat_targeting_and_awakening_safe_window", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "heavy_aoe_friendly_fire_core_guard", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "warlock_empower_weapon_ff_guard", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "necron_wall_escape_smash_and_awakened_gates", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "archive_donor_wargear_dispatch", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "allied_fow_sharing_and_dead_squad_pruning", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "unique_protector_ai_summon_gates", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "mekboy_kaboom_ff_guard_repair_and_smart_rules", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "eldar_fs_teleport_rune_rescue_and_escape", ""},
        {"Tactics", "tests/lua/test_ai_companion_tactics.lua", "mobility_heroes_raptor_tau_and_phase_shifter", ""},

        // 5. Doppelganger and wave clones (9 cases)
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "wave_clone_tactics_and_defensive_heal", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "wave_clone_revive_isolation_and_vp_hunt", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "sorcerer_doppelganger_of_wave_clone", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "nonhero_and_vehicle_doppelganger_guards", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "doppelganger_fallback_nil_guards_and_enhanced_attributes", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "doppelganger_anti_loop_and_target_scoring", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "sorcerer_simvar_and_champion_doppelganger_variants", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "cloned_nightbringer_timeout_wargear", ""},
        {"Doppelganger", "tests/lua/test_doppelganger_and_clones.lua", "doppelganger_lss_vs_lssfs_wargear_parity", ""},

        // 6. Ability mechanics and targeting (18 cases)
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "consume_minions_and_chaos_fissures", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "bounce_fireball_and_retreat_positions", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "mass_confusion_and_confuse_target", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "retreat_behind_gate_team_isolation", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "dead_hero_camera_and_capture_fallback", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "rbf_summon_minions_native_tab_lifecycle", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "global_ability_grants_block_enemy_clones", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "limited_squad_coop_player_isolation", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "swap_pair_gating_techmarine_and_apothecary", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "swap_pair_gating_ig_ork_chaos_and_tau", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "necron_phylactery_siphon_mindshackle_and_orb", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "targeting_exclusions_and_empty_world_boundary", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "protector_moving_probe_sgroup_reuse", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "protector_and_dreadnought_spawn_rollback_and_limits", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "rev_protector_and_mortis_spawn_lifecycle", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "ork_teleport_leaky_armor_and_vehicle_move_grants", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "chaos_fissures_lss_vs_lssfs_cadence", ""},
        {"Abilities", "tests/lua/test_ability_mechanics.lua", "find_ally_vehicle_egroup_reuse_and_limited_death_nil", ""},
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    LuaMissionAllure,
    LuaMissionAllureSuite,
    ::testing::ValuesIn(AllLuaCases()),
    ::testing::PrintToStringParamName());

} // namespace
