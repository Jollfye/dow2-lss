# One runtime owns the Last Stand integration.
include("${CMAKE_CURRENT_LIST_DIR}/UnifiedResources.cmake")
enable_language(RC)

set(lss_unified_module_sources
    ${lss_lobby_player_validation_sources} ${lss_lobby_start_eligibility_sources}
    ${lss_lobby_host_registration_sources} ${lss_vanilla_online_identity_sources}
    ${lss_open_party_sync_sources}
    ${lss_loading_companion_rows_sources}
    ${lss_lobby_hero_race_lookup_sources} ${lss_lobby_start_slots_sources}
    ${lss_lobby_party_presentation_sources} ${lss_loading_companion_progress_sources}
    ${lss_loading_prompt_acknowledger_sources} ${lss_companion_loadout_display_sources}
    ${lss_match_mission_bridge_sources} ${lss_last_stand_interface_sources}
    ${lss_runtime_host_sources})
if(LSS_LOCAL_PLAY_ONLY)
    list(REMOVE_ITEM lss_unified_module_sources ${lss_vanilla_online_identity_sources}
         ${lss_open_party_sync_sources})
endif()

# Preserve source-specific flags for the LSS objects that require them.
foreach(source IN LISTS lss_unified_module_sources)
    foreach(option IN LISTS lss_module_specific_flags)
        set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS
            "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,LSS>:${option}>")
    endforeach()
endforeach()
foreach(source IN LISTS lss_match_participant_identity_sources)
    foreach(option IN LISTS lss_scenario_specific_flags)
        set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS
            "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,LSS>:${option}>")
    endforeach()
endforeach()
foreach(source IN LISTS lss_game_state_sources)
    foreach(option IN LISTS lss_game_state_specific_flags)
        set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS
            "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,LSS>:${option}>")
    endforeach()
endforeach()
set_property(SOURCE src/adapters/dow2/match_admission/lobby_player_validation.cpp APPEND PROPERTY COMPILE_OPTIONS
    "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,LSS>:${lss_validation_live_define}>")

lss_add_native(LSS DLL unified
    SOURCES ${lss_unified_module_sources} ${lss_match_participant_identity_sources} ${lss_game_state_sources}
    INCLUDE_DIRECTORIES "${LSS_GAME_PROFILE_DIR}" "${LSS_LOADOUT_HEADER_DIR}" "${LSS_ROSTER_DIR}"
    LINK_OPTIONS -Wl,--kill-at -Wl,--enable-stdcall-fixup
    LIBRARIES kernel32 user32 advapi32)
target_compile_definitions(LSS PRIVATE LSS_UNIFIED_RUNTIME LSS_USE_GENERATED_INVITE_URLS=1)
if(LSS_LOCAL_PLAY_ONLY)
    target_compile_definitions(LSS PRIVATE LSS_LOCAL_PLAY_ONLY)
endif()
if(LSS_ENABLE_DEVELOPMENT_PROFILE)
    target_compile_definitions(LSS PRIVATE LSS_ENABLE_DEVELOPMENT_PROFILE)
endif()
lss_add_unified_resources(LSS)
lss_add_runtime_identity(LSS lss_runtime_identity runtime)
set(lss_last_stand_launcher_sources src/launcher/launch/last_stand_play.cpp src/launcher/launch/game_launch_session.cpp
    ${lss_launcher_common_sources}
    src/bootstrap/injector/runtime_bootstrap.cpp src/bootstrap/injector/runtime_bootstrap.h
    src/bootstrap/verification/runtime_status.cpp
    src/bootstrap/injector/dll_injector.cpp src/bootstrap/injector/game_process_lookup.cpp
    src/storage/config/config_service.cpp src/storage/config/settings_codec.cpp
    src/core/model/wargear/gear_catalog.cpp src/core/model/heroes/hero_identity.cpp
    "${lss_runtime_identity_header}")
set(LSS_LAUNCHER_RESOURCE_DIR "" CACHE PATH "Prepared native launcher resources")
if(LSS_LAUNCHER_RESOURCE_DIR)
    lss_add_launcher(LssLauncher "${LSS_LAUNCHER_RESOURCE_DIR}"
        SOURCES ${lss_last_stand_launcher_sources}
        INCLUDE_DIRECTORIES "${lss_runtime_identity_dir}"
        DEPENDENCIES lss_runtime_identity)
endif()
message(STATUS "LSS: native verification is compile/PE32/static scope only.")
