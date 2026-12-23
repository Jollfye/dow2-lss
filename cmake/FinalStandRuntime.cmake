# Build the Final Stand add-on runtime against its pinned roster and mount profile.
lss_require_pinned_header("${LSS_FINAL_STAND_ROSTER_DIR}" final_stand_roster.generated.h
    7ED1D217616A5072B1E838B017F4D0670710882A96791654571624B24D31E1BF)
lss_require_pinned_header("${LSS_FINAL_STAND_ROSTER_DIR}" final_stand_debrief_portraits.generated.h
    2AF03787BDF59B34E9437DDFC45BF94F735701C3325C5B8E2779985A6B28D510)
lss_require_pinned_header("${LSS_FINAL_STAND_ROSTER_DIR}" final_stand_random_pool.generated.h
    F1A4D12277106B5CFA7B65F97961E2E20BABB6A45BC0C80E62ECE5163D803632)
lss_require_pinned_header("${LSS_FINAL_STAND_ROSTER_DIR}" final_stand_host_equipment.generated.h
    9F2DBCA2F1623C1A4F5CDFD9EBCB640E7EEA17973AF68D5E7472D17DD85E30F1)
lss_require_pinned_header("${LSS_FINAL_STAND_ROSTER_DIR}" final_stand_mission_lua.generated.h
    22D34858D21E92F4C2E7061F31AFD7D7A06550C492AC0862EAFA6A4D22D56B21)
set(mount_profile "${CMAKE_CURRENT_SOURCE_DIR}/packaging/config/final_stand_mount_profile.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${mount_profile}")
file(READ "${mount_profile}" mount_pins)
foreach(artifact IN ITEMS game_executable profiler last_stand_patch original_descriptor
                          direct_descriptor direct_config addon_archive local_addon_archive)
    string(JSON "${artifact}_bytes" GET "${mount_pins}" "${artifact}" bytes)
    string(JSON "${artifact}_hash" GET "${mount_pins}" "${artifact}" sha256)
endforeach()
string(JSON data_file_count LENGTH "${mount_pins}" data_files)
math(EXPR last_data_file "${data_file_count} - 1")
set(mount_data_file_entries "")
foreach(index RANGE ${last_data_file})
    string(JSON path MEMBER "${mount_pins}" data_files ${index})
    string(JSON bytes GET "${mount_pins}" data_files "${path}" bytes)
    string(JSON hash GET "${mount_pins}" data_files "${path}" sha256)
    string(APPEND mount_data_file_entries "    {L\"${path}\", {${bytes}u, \"${hash}\"}},\n")
endforeach()
foreach(field IN ITEMS path bytes sha256)
    string(JSON "local_content_${field}" GET "${mount_pins}" local_scenarios archive "${field}")
endforeach()
string(JSON local_routes GET "${mount_pins}" local_scenarios routes)
string(JSON local_route_count LENGTH "${local_routes}")
math(EXPR last_local_route "${local_route_count} - 1")
set(local_scenario_entries "")
foreach(route_index RANGE ${last_local_route})
    string(JSON route_name MEMBER "${local_routes}" ${route_index})
    string(JSON route GET "${local_routes}" "${route_name}")
    string(JSON lobby_key GET "${route}" lobby_map)
    string(JSON scenario_key GET "${route}" scenario)
    string(APPEND local_scenario_entries "    {\"${lobby_key}\", \"${scenario_key}\"},\n")
endforeach()
set(mount_headers "${CMAKE_CURRENT_BINARY_DIR}/generated/final-stand")
file(CONFIGURE OUTPUT "${mount_headers}/final_stand_mount_identity.h" CONTENT [=[
struct MountFileIdentity {
    unsigned bytes;
    const char* sha256;
};

struct FinalStandDataFile {
    const wchar_t* path;
    MountFileIdentity identity;
};

struct LocalScenario {
    const char* lobbyMapKey;
    const char* scenarioKey;
};

constexpr MountFileIdentity kGameExecutable = {
    @game_executable_bytes@u, "@game_executable_hash@"};
constexpr MountFileIdentity kProfiler = {
    @profiler_bytes@u, "@profiler_hash@"};
constexpr MountFileIdentity kLastStandPatch = {
    @last_stand_patch_bytes@u, "@last_stand_patch_hash@"};
constexpr MountFileIdentity kOriginalDescriptor = {
    @original_descriptor_bytes@u, "@original_descriptor_hash@"};
constexpr MountFileIdentity kDirectDescriptor = {
    @direct_descriptor_bytes@u, "@direct_descriptor_hash@"};
constexpr MountFileIdentity kDirectConfig = {
    @direct_config_bytes@u, "@direct_config_hash@"};
constexpr MountFileIdentity kAddonArchive = {
    @addon_archive_bytes@u, "@addon_archive_hash@"};
constexpr MountFileIdentity kLocalAddonArchive = {
    @local_addon_archive_bytes@u, "@local_addon_archive_hash@"};
constexpr FinalStandDataFile kFinalStandDataFiles[] = {
@mount_data_file_entries@};
constexpr FinalStandDataFile kLocalScenarioArchive = {
    L"@local_content_path@", {@local_content_bytes@u, "@local_content_sha256@"}};
constexpr LocalScenario kLocalScenarios[] = {
@local_scenario_entries@};
]=] @ONLY)
lss_add_native(LSSFS DLL unified
    SOURCES src/core/match/match_runtime.cpp
        src/core/model/rules/session_rules.cpp
        src/variants/lssfs/runtime/final_stand_host.cpp
        src/variants/lssfs/runtime/final_stand_profile.cpp
        src/variants/lssfs/runtime/final_stand_texture_mip_guard.cpp
        src/variants/lssfs/hero_selection/progression/final_stand_hero_progress.cpp
        src/variants/lssfs/hero_selection/final_stand_hero_editor.cpp
        src/variants/lssfs/hero_selection/callbacks/final_stand_hero_callbacks.cpp
        src/variants/lssfs/hero_selection/companion/final_stand_companion_hero_editor.cpp
        src/variants/lssfs/hero_selection/host/final_stand_host_level_editor.cpp
        src/variants/lssfs/wargear/final_stand_host_equipment.cpp
        src/variants/lssfs/wargear/final_stand_host_inventory_editor.cpp
        src/variants/lssfs/wargear/final_stand_wargear_icons.cpp
        src/variants/lssfs/hero_selection/preview/final_stand_host_preview.cpp
        src/variants/lssfs/lobby/controls/final_stand_lobby_callbacks.cpp
        src/variants/lssfs/match/host/final_stand_local_game_info.cpp
        src/variants/lssfs/loading/final_stand_loading_party.cpp
        src/variants/lssfs/match/host/final_stand_local_host.cpp
        src/variants/lssfs/match/host/final_stand_open_admission.cpp
        src/variants/lssfs/lobby/final_stand_local_lobby.cpp
        src/variants/lssfs/lobby/final_stand_local_lobby_view.cpp
        src/variants/lssfs/match/mission/final_stand_local_progression.cpp
        src/variants/lssfs/results/final_stand_debrief_party.cpp
        src/variants/lssfs/lobby/start/final_stand_local_start.cpp
        src/variants/lssfs/match/mission/final_stand_mission_lua.cpp
        src/variants/lssfs/match/mission/final_stand_match_hud.cpp
        src/variants/lssfs/match/mission/final_stand_summon_portraits.cpp
        src/variants/lssfs/match/host/final_stand_native_map_stage.cpp
        src/variants/lssfs/match/host/final_stand_scenario_start.cpp
        src/variants/lssfs/wargear/final_stand_party_wargear.cpp
        src/adapters/dow2/ui/loading/loading_companion_rows.cpp
        src/adapters/dow2/ui/loading/native_host_profile_identity.cpp
        src/adapters/dow2/match/native_last_stand_progression.cpp
        src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.cpp
        src/ui/lobby/lobby_mode_selection.cpp
        src/adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.cpp
        src/adapters/dow2/ui/results/native_last_stand_debrief.cpp
        src/adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.cpp
        src/adapters/dow2/ui/wargear/detached_inventory_movie.cpp
        src/adapters/dow2/ui/wargear/native_last_stand_inventory.cpp
        src/adapters/dow2/ui/lobby/controls/last_stand_lobby_callbacks.cpp
        src/adapters/dow2/ui/lobby/controls/last_stand_lobby_view.cpp
        src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.cpp
        src/adapters/dow2/ui/lobby/party/native_lobby_wargear_hover.cpp
        src/adapters/dow2/ui/wargear/native_last_stand_loadout.cpp
        src/adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.cpp
        src/adapters/dow2/ui/wargear/native_last_stand_wargear.cpp
        src/adapters/dow2/ui/hero_selection/roster/native_hero_roster.cpp
        src/variants/lssfs/runtime/final_stand_settings.cpp
        src/core/model/heroes/hero_identity.cpp
        src/core/model/wargear/twin_linked_preview.cpp
        src/core/network/party_sync_protocol.cpp
        src/core/network/lobby_invite_link.cpp
        src/core/network/lobby_invite_ipc_client.cpp
        src/storage/config/lobby_invite_base_url.cpp
        src/ui/lobby/guest_lobby_projection.cpp
        src/ui/lobby/lobby_invite_ui_state.cpp
        src/ui/lobby/lobby_text_catalog.cpp
        src/adapters/dow2/network/lobby_invite_ipc_server.cpp
        src/adapters/dow2/network/open_party_sync.cpp
        src/adapters/dow2/ui/controls/native_message_box.cpp
        src/adapters/dow2/ui/lobby/lobby_sync_controller.cpp
        src/adapters/dow2/network/online_compatibility_identity.cpp
        src/adapters/dow2/runtime/services/background_focus_guard.cpp
        src/adapters/dow2/runtime/services/hud_scale_guard.cpp
        src/utils/windows_sha256.cpp
    OPTIONS -D_WIN32_WINNT=0x0600 -DLSS_UNIFIED_RUNTIME -DLSS_FINAL_STAND_RUNTIME
        -ffunction-sections -fdata-sections
    LINK_OPTIONS -Wl,--kill-at -Wl,--gc-sections
    INCLUDE_DIRECTORIES "${LSS_FINAL_STAND_ROSTER_DIR}" "${mount_headers}" "${LSS_GAME_PROFILE_DIR}"
    LIBRARIES kernel32 shell32 advapi32 user32 z)
target_compile_definitions(LSSFS PRIVATE LSS_USE_GENERATED_INVITE_URLS=1)
if(LSS_ENABLE_DEVELOPMENT_PROFILE)
    target_compile_definitions(LSSFS PRIVATE LSS_ENABLE_DEVELOPMENT_PROFILE)
endif()
lss_add_runtime_identity(LSSFS lss_fs_runtime_identity final-stand-runtime)
set(lss_final_stand_launcher_sources src/launcher/launch/final_stand_play.cpp ${lss_launcher_common_sources}
    src/variants/lssfs/runtime/final_stand_profile.cpp "${lss_fs_runtime_identity_header}")
set(LSSFS_LAUNCHER_RESOURCE_DIR "" CACHE PATH "Prepared Final Stand launcher resources")
if(LSSFS_LAUNCHER_RESOURCE_DIR)
    lss_add_launcher(LssFsLauncher "${LSSFS_LAUNCHER_RESOURCE_DIR}"
        ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/final_stand/launcher/lssfs_icon.ico"
        BANNER "${CMAKE_CURRENT_SOURCE_DIR}/assets/final_stand/launcher/lssfs_banner.png"
        SOURCES ${lss_final_stand_launcher_sources}
        OPTIONS -DLSS_LAUNCHER_FINAL_STAND=1
        INCLUDE_DIRECTORIES "${mount_headers}" "${lss_fs_runtime_identity_dir}"
        DEPENDENCIES lss_fs_runtime_identity)
endif()
