# Source lists for the unified Last Stand runtime.
set(lss_lobby_player_validation_sources src/adapters/dow2/match_admission/lobby_player_validation.cpp)
set(lss_lobby_start_eligibility_sources src/adapters/dow2/match_admission/lobby_start_eligibility.cpp)
set(lss_lobby_host_registration_sources src/adapters/dow2/match_admission/lobby_host_registration.cpp)
option(LSS_LOCAL_PLAY_ONLY "Build standalone Last Stand for local matches only" OFF)
set(lss_vanilla_online_identity_sources
    src/adapters/dow2/network/online_compatibility_identity.cpp
    src/adapters/dow2/network/online_compatibility_identity.h)
set(lss_open_party_sync_sources
    src/core/network/party_sync_protocol.cpp
    src/core/network/party_sync_protocol.h
    src/core/network/lobby_invite_ipc_protocol.h
    src/core/network/lobby_invite_ipc_client.cpp
    src/adapters/dow2/network/lobby_invite_ipc_server.cpp
    src/adapters/dow2/network/lobby_invite_ipc_server.h
    src/adapters/dow2/network/open_party_sync.cpp
    src/adapters/dow2/network/open_party_sync.h
    src/adapters/dow2/ui/controls/native_message_box.cpp
    src/adapters/dow2/ui/controls/native_message_box.h)
set(lss_loading_companion_rows_sources
    src/adapters/dow2/ui/loading/loading_companion_rows.cpp src/adapters/dow2/ui/loading/native_host_profile_identity.cpp)
set(lss_lobby_hero_race_lookup_sources src/adapters/dow2/ui/lobby/party/lobby_hero_race_lookup.cpp)
set(lss_match_participant_identity_sources
    src/adapters/dow2/match/match_participant_identity.cpp src/adapters/dow2/match/match_participant_identity_thunks.S
    src/core/match/match_runtime.cpp src/core/match/match_runtime.h)
set(lss_lobby_start_slots_sources src/adapters/dow2/match_admission/lobby_start_slots.cpp)
set(lss_lobby_party_presentation_sources
    src/adapters/dow2/ui/lobby/party/lobby_party_presentation.cpp
    src/adapters/dow2/ui/lobby/party/lobby_party_resources.h
    src/adapters/dow2/ui/lobby/party/host_lobby_profile_presentation.h)
set(lss_loading_companion_progress_sources src/adapters/dow2/ui/loading/loading_companion_progress.cpp)
set(lss_loading_prompt_acknowledger_sources src/adapters/dow2/ui/loading/loading_prompt_acknowledger.cpp)
set(lss_companion_loadout_display_sources src/adapters/dow2/ui/lobby/party/companion_loadout_display.cpp)
set(lss_match_mission_bridge_sources src/adapters/dow2/match/match_mission_bridge.cpp)
set(lss_last_stand_interface_sources
    src/adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.cpp
    src/adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.h
    src/adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.cpp
    src/adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h
    src/adapters/dow2/match/native_last_stand_progression.cpp src/adapters/dow2/match/native_last_stand_progression.h
    src/adapters/dow2/runtime/services/native_last_stand_profile_save.cpp src/adapters/dow2/runtime/services/native_last_stand_profile_save.h
    src/adapters/dow2/ui/hero_selection/callbacks/hero_callback_binding.cpp
    src/adapters/dow2/ui/hero_selection/callbacks/hero_callback_binding.h
    src/variants/lss/hero_selection/preview/lss_hero_preview.cpp
    src/variants/lss/hero_selection/roster/lss_hero_roster.cpp
    src/variants/lss/hero_selection/host/lss_host_hero_editor.cpp
    src/variants/lss/hero_selection/companion/lss_companion_hero_editor.cpp
    src/variants/lss/hero_selection/companion/native_companion_draft.cpp
    src/variants/lss/hero_selection/host/native_host_stock_snapshot.cpp
    src/variants/lss/lobby/controls/native_lobby_localization.cpp
    src/variants/lss/lobby/controls/lss_lobby_callbacks.cpp
    src/variants/lss/lobby/party/native_lobby_loadout.cpp
    src/variants/lss/lobby/lifecycle/native_lobby_lifecycle.cpp
    src/variants/lss/lobby/start/native_local_start_paint.cpp
    src/variants/lss/lobby/start/native_local_match_map.cpp
    src/variants/lss/lobby/start/native_local_start.cpp
    src/variants/lss/lobby/party/native_companion_lobby_level.cpp
    src/variants/lss/lobby/party/native_companion_defaults.cpp
    src/variants/lss/lobby/controls/lss_lobby_pump.cpp
    src/variants/lss/lobby/party/native_lobby_preview.cpp
    src/variants/lss/lobby/start/native_lobby_countdown_chat.cpp
    src/variants/lss/match/native_match_hud.cpp
    src/variants/lss/match/native_game_stop.cpp
    src/variants/lss/wargear/catalog/native_wargear_catalogue.cpp
    src/variants/lss/wargear/catalog/native_wargear_record.cpp
    src/variants/lss/wargear/catalog/native_wargear_level.cpp
    src/variants/lss/wargear/presentation/native_wargear_presentation.cpp
    src/variants/lss/wargear/presentation/native_wargear_operations.cpp
    src/adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.cpp src/adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h
    src/adapters/dow2/ui/results/native_last_stand_debrief.cpp src/adapters/dow2/ui/results/native_last_stand_debrief.h
    src/variants/lss/results/native_local_debrief.cpp
    src/variants/lss/results/native_local_debrief.h
    src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.cpp src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h
    src/adapters/dow2/ui/lobby/controls/last_stand_lobby_callbacks.cpp src/adapters/dow2/ui/lobby/controls/last_stand_lobby_callbacks.h
    src/adapters/dow2/ui/lobby/controls/last_stand_lobby_view.cpp src/adapters/dow2/ui/lobby/controls/last_stand_lobby_view.h
    src/ui/lobby/guest_lobby_projection.cpp src/ui/lobby/guest_lobby_projection.h
    src/adapters/dow2/ui/lobby/lobby_sync_controller.cpp src/adapters/dow2/ui/lobby/lobby_sync_controller.h
    src/adapters/dow2/ui/wargear/detached_inventory_movie.cpp src/adapters/dow2/ui/wargear/detached_inventory_movie.h
    src/adapters/dow2/ui/wargear/native_last_stand_inventory.cpp src/adapters/dow2/ui/wargear/native_last_stand_inventory.h
    src/adapters/dow2/ui/wargear/native_last_stand_loadout.cpp src/adapters/dow2/ui/wargear/native_last_stand_loadout.h
    src/adapters/dow2/ui/wargear/native_last_stand_wargear.cpp src/adapters/dow2/ui/wargear/native_last_stand_wargear.h
    src/adapters/dow2/runtime/game_image/native_last_stand_manager.h
    src/variants/lss/runtime/hooks/native_last_stand_installation.cpp
    src/variants/lss/runtime/hooks/native_last_stand_tick.cpp
    src/variants/lss/runtime/game_image/native_runtime_access.cpp
    src/variants/lss/runtime/native_settings.cpp
    src/variants/lss/runtime/game_image/native_game_image.cpp
    src/variants/lss/runtime/game_image/native_game_image.h
    src/variants/lss/runtime/hooks/native_last_stand_bindings.cpp
    src/variants/lss/hero_selection/preview/lss_hero_preview.h
    src/variants/lss/hero_selection/roster/lss_hero_roster.h
    src/variants/lss/hero_selection/host/lss_host_hero_editor.h
    src/variants/lss/hero_selection/companion/lss_companion_hero_editor.h
    src/variants/lss/hero_selection/host/native_host_hero_access.h
    src/variants/lss/hero_selection/companion/native_companion_draft.h
    src/variants/lss/hero_selection/host/native_host_stock_snapshot.h
    src/variants/lss/lobby/controls/native_lobby_localization.h
    src/variants/lss/lobby/controls/lss_lobby_callbacks.h
    src/variants/lss/lobby/party/native_lobby_loadout.h
    src/variants/lss/lobby/lifecycle/native_lobby_lifecycle.h
    src/variants/lss/lobby/start/native_local_start_paint.h
    src/variants/lss/lobby/start/native_local_match_map.h
    src/variants/lss/lobby/start/native_local_start.h
    src/variants/lss/lobby/party/native_companion_lobby_level.h
    src/variants/lss/lobby/party/native_companion_defaults.h
    src/variants/lss/lobby/party/native_companion_defaults_state.h
    src/variants/lss/lobby/controls/lss_lobby_pump.h
    src/variants/lss/lobby/party/native_lobby_preview.h
    src/variants/lss/lobby/start/native_lobby_countdown_chat.h
    src/variants/lss/match/native_match_hud.h
    src/variants/lss/match/native_game_stop.h
    src/variants/lss/runtime/hooks/native_last_stand_installation.h
    src/variants/lss/runtime/hooks/native_last_stand_tick.h
    src/variants/lss/runtime/game_image/native_runtime_access.h
    src/variants/lss/runtime/native_settings.h
    src/variants/lss/wargear/catalog/native_wargear_catalogue.h
    src/variants/lss/wargear/catalog/native_wargear_record.h
    src/variants/lss/wargear/catalog/native_wargear_level.h
    src/variants/lss/wargear/presentation/native_wargear_presentation.h
    src/variants/lss/wargear/presentation/native_wargear_operations.h
    src/variants/lss/wargear/sessions/detached_inventory_editor.cpp
    src/variants/lss/wargear/sessions/detached_inventory_editor.h
    src/variants/lss/wargear/sessions/native_host_loadout.cpp
    src/variants/lss/wargear/sessions/native_host_loadout.h
    src/variants/lss/wargear/sessions/native_host_inventory_session.cpp
    src/variants/lss/wargear/sessions/native_host_inventory_session.h
    src/variants/lss/wargear/sessions/native_companion_inventory_session.cpp
    src/variants/lss/wargear/sessions/native_companion_inventory_session.h
    src/variants/lss/runtime/game_image/native_read_failure.h
    src/variants/lss/hero_selection/host/host_native_editor.h
    src/variants/lss/hero_selection/host/host_native_editor_identity.h
    src/utils/windows_thread_status_scope.h
    src/adapters/dow2/ui/controls/native_fscommand_replay.h
    src/adapters/dow2/ui/controls/native_stub_page_allocator.cpp src/adapters/dow2/ui/controls/native_stub_page_allocator.h
    src/ui/lobby/lobby_mode_selection.cpp src/ui/lobby/lobby_mode_selection.h
    src/ui/lobby/lobby_invite_ui_state.cpp src/ui/lobby/lobby_invite_ui_state.h
    src/core/network/lobby_invite_link.cpp src/core/network/lobby_invite_link.h
    src/storage/config/lobby_invite_base_url.cpp src/storage/config/lobby_invite_base_url.h
    src/adapters/dow2/ui/lobby/controls/companion_slot_controls.cpp src/adapters/dow2/ui/lobby/controls/companion_slot_controls.h
    src/ui/lobby/lobby_text_catalog.cpp src/ui/lobby/lobby_text_catalog.h
    src/ui/lobby/companion_lobby_loadout_presentation.cpp src/ui/lobby/companion_lobby_loadout_presentation.h
    src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.cpp src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h
    src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.cpp src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.h
    src/adapters/dow2/ui/hero_selection/roster/native_hero_roster.cpp src/adapters/dow2/ui/hero_selection/roster/native_hero_roster.h
    src/adapters/dow2/ui/lobby/start/local_match_map_selection.cpp src/adapters/dow2/ui/lobby/start/local_match_map_selection.h
    src/adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.cpp src/adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.h
    src/adapters/dow2/ui/lobby/start/lobby_local_start_countdown.cpp src/adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h
    src/core/session/session_coordinator.cpp src/core/session/session_publisher.cpp
    src/core/session/profiles/frozen_host_profile.h src/core/session/profiles/host_profile_projection.h
    src/core/session/profiles/companion_settings_projection.cpp src/core/session/profiles/companion_settings_projection.h
    src/core/session/profiles/companion_level_settings.cpp src/core/session/profiles/companion_level_settings.h
    src/core/session/session_publisher.h src/core/editor/editor_draft.cpp
    src/core/editor/companion_ready_settings.cpp src/core/editor/companion_ready_settings.h
    src/core/editor/hero_gear_edit.cpp src/core/editor/hero_gear_edit.h
    src/core/editor/host_editor_draft.cpp src/core/editor/host_editor_draft.h
    src/core/model/rules/last_stand_settings.h src/core/model/rules/settings_values.h
    src/core/model/wargear/level_gear_normalization.h
    src/adapters/dow2/ui/controls/level_control_bridge.cpp
    src/storage/config/config_service.cpp src/storage/config/settings_codec.cpp src/utils/windows_sha256.cpp
    src/storage/save/last_stand_profile_save.cpp src/storage/save/last_stand_profile_save.h
    src/core/editor/editor_draft.h
    src/adapters/dow2/ui/controls/level_control_bridge.h src/ui/controls/level_control_labels.h src/adapters/dow2/ui/controls/native_control_types.h
    src/core/model/rules/session_rules.cpp src/core/model/wargear/gear_catalog.cpp src/core/model/wargear/gear_catalog.h
    src/core/model/wargear/twin_linked_preview.cpp src/core/model/wargear/twin_linked_preview.h
    src/core/model/heroes/companion_profile.cpp src/core/model/heroes/companion_profile.h
    src/core/model/heroes/hero_identity.cpp src/core/model/heroes/hero_identity.h)
set(lss_game_state_sources
    src/adapters/dow2/game_state/game_state.cpp src/adapters/dow2/game_state/logger.cpp
    src/adapters/dow2/game_state/hook_support.cpp src/adapters/dow2/game_state/hook_support.h
    src/adapters/dow2/game_state/validate_gate/validate_entry.S src/adapters/dow2/game_state/validate_gate/validate_hook.cpp
    src/adapters/dow2/game_state/snapshot.cpp src/adapters/dow2/runtime/game_image/last_stand_game_build_identity.cpp)
set(lss_runtime_host_sources
    src/variants/lss/runtime/dll_entry.cpp src/variants/lss/runtime/last_stand_runtime.cpp
    src/adapters/dow2/runtime/services/background_focus_guard.cpp
    src/adapters/dow2/runtime/services/background_focus_guard.h
    src/adapters/dow2/runtime/services/hud_scale_guard.cpp
    src/adapters/dow2/runtime/services/hud_scale_guard.h
    src/adapters/dow2/runtime/services/diagnostics_sink.cpp src/adapters/dow2/runtime/services/companion_loadout_resources.cpp
    src/adapters/dow2/match_admission/lobby_validate_caller_context.cpp)
