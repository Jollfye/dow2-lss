cmake_minimum_required(VERSION 3.21)
# Native-only graph: no asset, package, installation or runtime acceptance target.
option(LSS_TESTS_ONLY "Configure current public regressions without game-derived product inputs" OFF)
option(LSSFS_ONLY "Build the separate Final Stand player and runtime" OFF)
option(LSS_ENABLE_NATIVE_LINT_CONTEXT "Enable the explicitly prepared native lint context" OFF)
set(LSS_GAME_PROFILE_DIR "" CACHE PATH "Directory containing the caller-generated engine profile headers")
set(LSS_LOADOUT_HEADER_DIR "" CACHE PATH "Directory containing caller-generated configured_loadout_scar.h")
set(LSS_COMPANION_ART_TABLE "" CACHE FILEPATH "Explicit local companion art table")
set(LSS_COMPANION_CELL_TABLE "" CACHE FILEPATH "Explicit local companion cell table")
set(LSS_FINAL_STAND_ROSTER_DIR "" CACHE PATH "Directory containing caller-generated Final Stand roster header")
include(cmake/NativeInputs.cmake)
if(LSSFS_ONLY AND NOT LSS_FINAL_STAND_ROSTER_DIR)
    message(FATAL_ERROR "LSSFS_ROSTER_REQUIRED: set LSS_FINAL_STAND_ROSTER_DIR to the generated Final Stand roster directory.")
endif()
if(NOT LSS_TESTS_ONLY)
    lss_require_last_stand_inputs("${LSS_GAME_PROFILE_DIR}" "${LSS_LOADOUT_HEADER_DIR}")
endif()
set(LSS_ROSTER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/out/generated-inputs/lss-roster" CACHE PATH "Directory containing caller-generated Retribution roster header")
project(LSSNative LANGUAGES CXX ASM)
if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    message(FATAL_ERROR "LSS requires Windows i686 MinGW-w64 GCC; use the mingw-x86 preset.")
endif()
execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
    OUTPUT_VARIABLE lss_machine OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE lss_machine_result)
if(NOT lss_machine_result EQUAL 0 OR NOT lss_machine MATCHES "^i686-w64-mingw32")
    message(FATAL_ERROR "Expected i686-w64-mingw32 GCC; got '${lss_machine}'.")
endif()
get_filename_component(lss_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(LSS_OBJDUMP NAMES i686-w64-mingw32-objdump objdump
    HINTS "${lss_compiler_dir}" NO_DEFAULT_PATH REQUIRED)
set(lss_fs_mount_profile "${CMAKE_CURRENT_SOURCE_DIR}/packaging/config/final_stand_mount_profile.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${lss_fs_mount_profile}")
file(READ "${lss_fs_mount_profile}" lss_fs_mount_profile_json)
string(JSON lss_fs_mod_version GET "${lss_fs_mount_profile_json}" "mod_version")
if(NOT lss_fs_mod_version MATCHES "^[0-9A-Za-z._-]+$")
    message(FATAL_ERROR "Invalid Final Stand mod_version in final_stand_mount_profile.json: '${lss_fs_mod_version}'")
endif()
set(lss_version_header_dir "${CMAKE_BINARY_DIR}/generated/version")
file(CONFIGURE OUTPUT "${lss_version_header_dir}/final_stand_version.generated.h" CONTENT
[=[#ifndef LSS_FINAL_STAND_VERSION_GENERATED_H
#define LSS_FINAL_STAND_VERSION_GENERATED_H
#define LSS_PINNED_FINAL_STAND_VERSION "@lss_fs_mod_version@"
#define LSS_PINNED_FINAL_STAND_VERSION_W L"@lss_fs_mod_version@"
#endif // LSS_FINAL_STAND_VERSION_GENERATED_H
]=] @ONLY)
set(LSS_INVITE_BASE_URL "https://jollfye.github.io/dow2-lss/join/lss" CACHE STRING "Default public HTTPS invite bounce URL for LSS")
set(LSSFS_INVITE_BASE_URL "https://jollfye.github.io/dow2-lss/join/lssfs" CACHE STRING "Default public HTTPS invite bounce URL for LSSFS")
foreach(lss_invite_var IN ITEMS LSS_INVITE_BASE_URL LSSFS_INVITE_BASE_URL)
    if("${${lss_invite_var}}" MATCHES "[\"\r\n\\\\]")
        message(FATAL_ERROR "Unsafe characters in ${lss_invite_var}: '${${lss_invite_var}}'")
    endif()
endforeach()
file(CONFIGURE OUTPUT "${lss_version_header_dir}/lss_invite_urls.generated.h" CONTENT
[=[#ifndef LSS_INVITE_URLS_GENERATED_H
#define LSS_INVITE_URLS_GENERATED_H
#ifndef LSS_INVITE_BASE_URL
#define LSS_INVITE_BASE_URL "@LSS_INVITE_BASE_URL@"
#endif
#ifndef LSSFS_INVITE_BASE_URL
#define LSSFS_INVITE_BASE_URL "@LSSFS_INVITE_BASE_URL@"
#endif
#endif // LSS_INVITE_URLS_GENERATED_H
]=] @ONLY)
include_directories("${lss_version_header_dir}")
# Preserve build.ps1's explicit options, without implicit -O3/NDEBUG/-g or
# CMake's default Windows libraries changing the target-specific link contract.
foreach(language CXX ASM)
    set(CMAKE_${language}_FLAGS "")
    foreach(configuration DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set(CMAKE_${language}_FLAGS_${configuration} "")
    endforeach()
endforeach()
set(CMAKE_CXX_STANDARD_LIBRARIES "")
set(CMAKE_ASM_STANDARD_LIBRARIES "")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# One owner for the flag families used by current targets. Source-specific options
# are appended only for their respective LSS objects in LastStandRuntime.cmake.
set(lss_native_base_flags -m32 -O2 -Wall -Wextra)
set(lss_native_safety_flags -fno-exceptions -fno-rtti)
set(lss_module_specific_flags -Wno-unknown-pragmas -D_WIN32_WINNT=0x0501)
set(lss_scenario_specific_flags -D_WIN32_WINNT=0x0501)
set(lss_frame_pointer_flag -fno-omit-frame-pointer)
set(lss_no_alias_flag -fno-strict-aliasing)
set(lss_game_state_only_flags -fvisibility=hidden -mpreferred-stack-boundary=2 -mno-stackrealign)
set(lss_game_state_specific_flags ${lss_frame_pointer_flag} ${lss_no_alias_flag} ${lss_game_state_only_flags})
set(lss_validation_live_define -DAV_DRY=0)
set(lss_config_api_flags -U_WIN32_WINNT -D_WIN32_WINNT=0x0600)
set(lss_exe_flags ${lss_native_base_flags} ${lss_frame_pointer_flag} ${lss_native_safety_flags} ${lss_no_alias_flag})
set(lss_unified_flags ${lss_native_base_flags} ${lss_native_safety_flags})
function(lss_add_native target kind flag_group)
    cmake_parse_arguments(ARG "" "" "SOURCES;OPTIONS;LINK_OPTIONS;LIBRARIES;INCLUDE_DIRECTORIES" ${ARGN})
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Unparsed native arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(kind STREQUAL "DLL")
        add_library(${target} SHARED EXCLUDE_FROM_ALL ${ARG_SOURCES})
        set_target_properties(${target} PROPERTIES PREFIX "" SUFFIX ".dll")
    else()
        add_executable(${target} EXCLUDE_FROM_ALL ${ARG_SOURCES})
        set_target_properties(${target} PROPERTIES SUFFIX ".exe")
    endif()
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${target}" LINKER_LANGUAGE CXX
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
    # Resource compilation receives no C++/assembly flags. Existing targets
    # contain only C++ and assembly, so their effective options are unchanged.
    foreach(option IN LISTS lss_${flag_group}_flags ARG_OPTIONS)
        target_compile_options(${target} PRIVATE
            "$<$<OR:$<COMPILE_LANGUAGE:CXX>,$<COMPILE_LANGUAGE:ASM>>:${option}>")
    endforeach()
    target_include_directories(${target} PRIVATE ${ARG_INCLUDE_DIRECTORIES})
    target_link_options(${target} PRIVATE -m32 -static -static-libgcc -Wl,--no-insert-timestamp ${ARG_LINK_OPTIONS})
    target_link_libraries(${target} PRIVATE ${ARG_LIBRARIES})
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DLSS_BINARY=$<TARGET_FILE:${target}>"
            "-DLSS_OBJDUMP=${LSS_OBJDUMP}" "-DLSS_TARGET=${target}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/VerifyNative.cmake"
        VERBATIM COMMENT "Verify ${target}: compile, PE32/i386 and static MinGW runtime scope")
endfunction()

include(cmake/RuntimeIdentity.cmake)
include(cmake/LastStandLauncher.cmake)
set(lss_launcher_common_sources src/launcher/launch/last_stand_launch.cpp
    src/launcher/launch/steam_game_discovery.cpp
    src/launcher/launch/game_window_placement.cpp
    src/bootstrap/verification/runtime_image.cpp
    src/adapters/dow2/runtime/services/background_focus_guard.cpp
    src/utils/windows_display.cpp)

if(LSS_FINAL_STAND_ROSTER_DIR AND NOT LSS_TESTS_ONLY)
    include(cmake/FinalStandRuntime.cmake)
endif()
function(lss_record_native_lint_sources filename)
    get_property(targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    set(source_groups)
    foreach(target IN LISTS targets)
        get_target_property(kind "${target}" TYPE)
        if(kind MATCHES "^(EXECUTABLE|SHARED_LIBRARY|STATIC_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
            list(APPEND source_groups "$<TARGET_PROPERTY:${target},SOURCES>")
        endif()
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${filename}" CONTENT "$<JOIN:${source_groups},\n>\n")
endfunction()

if(LSSFS_ONLY)
    set_property(TARGET LSSFS PROPERTY EXCLUDE_FROM_ALL FALSE)
    add_custom_target(lssfs-product ALL DEPENDS lss_fs_runtime_identity)
    if(TARGET LssFsLauncher)
        add_dependencies(lssfs-product LssFsLauncher)
    endif()
    lss_record_native_lint_sources(lssfs-lint-sources.txt)
    add_custom_target(lssfs-lint
        COMMAND python -B "${CMAKE_CURRENT_SOURCE_DIR}/scripts/lint.py"
            --final-stand-only --compile-commands "${CMAKE_BINARY_DIR}/compile_commands.json"
            --final-stand-roster-dir "${LSS_FINAL_STAND_ROSTER_DIR}"
            --profile-dir "${LSS_GAME_PROFILE_DIR}"
            --runtime-identity-dir "${lss_fs_runtime_identity_dir}"
        DEPENDS lssfs-product
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        USES_TERMINAL VERBATIM)
    return()
endif()
include(cmake/NativeSources.cmake)
if(NOT LSS_TESTS_ONLY)
    lss_require_pinned_header("${LSS_ROSTER_DIR}" lss_roster.generated.h
        0D9AB776D3FAEF2A85F0E3120DA3D92751CA947A27823BC5A63E436FB47811ED)
    include(cmake/LastStandRuntime.cmake)
    add_custom_target(lss-product ALL DEPENDS lss_runtime_identity)
    if(TARGET LssLauncher)
        add_dependencies(lss-product LssLauncher)
    endif()
endif()

# Append after the unified module options: they otherwise override the Vista-level
# API required by configuration's handle-based Win32 calls with _WIN32_WINNT=0x0501.
# This source property also applies to the standalone configuration test.
set_property(SOURCE src/storage/config/config_service.cpp APPEND PROPERTY
    COMPILE_OPTIONS ${lss_config_api_flags})
set_property(SOURCE src/adapters/dow2/ui/wargear/native_last_stand_wargear.cpp APPEND PROPERTY
    COMPILE_OPTIONS ${lss_config_api_flags})

function(lss_link_test_objects target)
    foreach(component IN LISTS ARGN)
        target_sources(${target} PRIVATE $<TARGET_OBJECTS:lss_test_${component}>)
    endforeach()
endfunction()

# Product regressions are explicitly built and need no game inputs.
include(CTest)
if(BUILD_TESTING)
    include(cmake/AllureTests.cmake)
    set(lss_test_support_sources
        src/core/model/heroes/hero_identity.cpp
        src/core/model/wargear/gear_catalog.cpp
        src/core/model/rules/session_rules.cpp
        src/core/model/heroes/companion_profile.cpp
        src/core/editor/host_editor_draft.cpp
        src/core/editor/editor_draft.cpp
        src/core/match/match_runtime.cpp
        src/ui/lobby/lobby_mode_selection.cpp
        src/adapters/dow2/ui/lobby/start/local_match_map_selection.cpp
        src/storage/config/settings_codec.cpp
        src/utils/windows_sha256.cpp)
    # Compile each shared implementation once. A focused test can use only its dependencies.
    add_library(lss_test_support STATIC EXCLUDE_FROM_ALL)
    foreach(source IN LISTS lss_test_support_sources)
        get_filename_component(component "${source}" NAME_WE)
        set(object_target "lss_test_${component}")
        add_library(${object_target} OBJECT EXCLUDE_FROM_ALL "${source}")
        target_compile_options(${object_target} PRIVATE ${lss_exe_flags})
        set_target_properties(${object_target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
        lss_link_test_objects(lss_test_support ${component})
    endforeach()
    set(lss_all_test_targets)

    lss_add_gtest_allure_test(lua_mission_suites LUA_EMBEDDED NO_SHARED_SUPPORT
        SOURCES tests/lua/lua_mission_allure_test.cpp)

    lss_add_gtest_allure_test(session_rules SUPPORT session_rules
        SOURCES tests/core/session_rules_test.cpp)
    lss_add_gtest_allure_test(open_party_sync
        SOURCES tests/network/open_party_sync_test.cpp
            src/core/network/party_sync_protocol.cpp
            src/adapters/dow2/network/open_party_sync.cpp
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(lobby_invite_link
        SOURCES tests/network/lobby_invite_link_test.cpp
            src/core/network/lobby_invite_link.cpp
            src/core/network/lobby_invite_ipc_client.cpp
            src/adapters/dow2/network/lobby_invite_ipc_server.cpp
            src/core/network/party_sync_protocol.cpp
            src/adapters/dow2/network/open_party_sync.cpp
        LIBRARIES kernel32 user32 advapi32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(lobby_invite_ui_and_config
        SUPPORT gear_catalog hero_identity session_rules settings_codec windows_sha256
        SOURCES tests/lobby/lobby_invite_ui_and_config_test.cpp
            src/core/network/lobby_invite_link.cpp
            src/storage/config/lobby_invite_base_url.cpp
            src/ui/lobby/lobby_invite_ui_state.cpp
            src/adapters/dow2/ui/controls/native_message_box.cpp
            src/variants/lssfs/runtime/final_stand_settings.cpp
        LIBRARIES kernel32 user32 advapi32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(online_compatibility_identity
        SOURCES tests/network/online_compatibility_identity_test.cpp
            src/adapters/dow2/network/online_compatibility_identity.cpp
        LIBRARIES kernel32 user32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(guest_lobby_projection SUPPORT hero_identity
        SOURCES tests/lobby/guest_lobby_projection_test.cpp
            src/ui/lobby/guest_lobby_projection.cpp
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(lobby_rank_emblem NO_SHARED_SUPPORT
        SOURCES tests/lobby/lobby_rank_emblem_test.cpp
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(launcher_version NO_SHARED_SUPPORT
        SOURCES tests/launcher/launcher_version_test.cpp
            src/launcher/window/launcher_version.cpp
            src/launcher/launch/last_stand_launch.cpp
            src/adapters/dow2/runtime/services/background_focus_guard.cpp
            src/utils/windows_display.cpp
            src/utils/windows_sha256.cpp
        LIBRARIES kernel32 user32 shell32 advapi32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(uri_protocol_and_join NO_SHARED_SUPPORT
        SOURCES tests/launcher/uri_protocol_and_join_test.cpp
            src/launcher/install/uri_protocol_registration.cpp
            src/core/network/lobby_invite_link.cpp
            src/launcher/launch/last_stand_launch.cpp
            src/launcher/window/launcher_text.cpp
        LIBRARIES kernel32 user32 shell32 advapi32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(launcher_update SUPPORT windows_sha256
        SOURCES tests/launcher/launcher_update_test.cpp
            src/launcher/update/release_update_protocol.cpp
            src/launcher/update/github_release_client.cpp
            src/launcher/update/launcher_self_update.cpp
        LIBRARIES winhttp z ws2_32 kernel32 user32 advapi32 shell32 ole32
        DEFINES _WIN32_WINNT=0x0600
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(lobby_text_catalog NO_SHARED_SUPPORT
        SOURCES tests/lobby/lobby_text_catalog_test.cpp src/ui/lobby/lobby_text_catalog.cpp)
    lss_add_gtest_allure_test(companion_lobby_loadout_presentation SUPPORT hero_identity gear_catalog
        SOURCES tests/lobby/companion_lobby_loadout_presentation_test.cpp
            src/ui/lobby/companion_lobby_loadout_presentation.cpp)
    lss_add_gtest_allure_test(hero_selection_roster_identity SUPPORT hero_identity
        SOURCES tests/hero_selection/hero_selection_roster_identity_test.cpp
            src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.cpp
            src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.cpp)
    lss_add_gtest_allure_test(local_match_map_selection SUPPORT local_match_map_selection
        SOURCES tests/lobby/local_match_map_selection_test.cpp)
    lss_add_gtest_allure_test(lobby_return_lifecycle SUPPORT local_match_map_selection
        SOURCES tests/lobby/lobby_return_lifecycle_test.cpp
            src/adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.cpp)
    lss_add_gtest_allure_test(lobby_mode_selection SUPPORT lobby_mode_selection
        SOURCES tests/lobby/lobby_mode_selection_test.cpp)
    lss_add_gtest_allure_test(native_last_stand_party_snapshot NO_SHARED_SUPPORT
        SOURCES tests/lobby/native_last_stand_party_snapshot_test.cpp
            src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.cpp
            src/adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.cpp
            src/adapters/dow2/ui/hero_selection/roster/native_hero_roster.cpp
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(native_lobby_wargear_hover NO_SHARED_SUPPORT
        SOURCES tests/lobby/native_lobby_wargear_hover_test.cpp
            src/adapters/dow2/ui/lobby/party/native_lobby_wargear_hover.cpp
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(companion_slot_controls SUPPORT lobby_mode_selection
        SOURCES tests/lobby/companion_slot_controls_test.cpp
            src/adapters/dow2/ui/lobby/controls/companion_slot_controls.cpp)
    lss_add_gtest_allure_test(companion_ready_settings NO_SHARED_SUPPORT
        SOURCES tests/core/companion_ready_settings_test.cpp src/core/editor/companion_ready_settings.cpp)
    lss_add_gtest_allure_test(host_editor_draft SUPPORT host_editor_draft gear_catalog
        SOURCES tests/core/host_editor_draft_test.cpp)
    lss_add_gtest_allure_test(hero_gear_edit SUPPORT gear_catalog hero_identity
        SOURCES tests/core/hero_gear_edit_test.cpp src/core/editor/hero_gear_edit.cpp)
    lss_add_gtest_allure_test(host_native_editor SUPPORT host_editor_draft
        SOURCES tests/hero_selection/host_native_editor_test.cpp)
    lss_add_gtest_allure_test(host_fscommand_replay NO_SHARED_SUPPORT
        SOURCES tests/hero_selection/host_fscommand_replay_test.cpp)
    lss_add_gtest_allure_test(companion_settings_projection SUPPORT hero_identity
        SOURCES tests/core/companion_settings_projection_test.cpp
            src/core/session/profiles/companion_settings_projection.cpp
            src/core/session/profiles/companion_level_settings.cpp)
    lss_add_gtest_allure_test(match_runtime SUPPORT match_runtime
        SOURCES tests/core/match_runtime_test.cpp)
    lss_add_gtest_allure_test(level_gear_normalization SUPPORT companion_profile hero_identity
        SOURCES tests/core/level_gear_normalization_test.cpp)
    lss_add_gtest_allure_test(editor_draft SUPPORT editor_draft gear_catalog session_rules
        SOURCES tests/core/editor_draft_test.cpp)
    lss_add_gtest_allure_test(twin_linked_preview NO_SHARED_SUPPORT
        SOURCES tests/core/twin_linked_preview_test.cpp
            src/core/model/wargear/twin_linked_preview.cpp
        CXX_STANDARD 17)
    set(lss_fs_equipment_test_sources
        tests/wargear/final_stand_host_equipment_test.cpp
        src/variants/lssfs/wargear/final_stand_host_equipment.cpp
        src/variants/lssfs/hero_selection/progression/final_stand_hero_progress.cpp
        src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.cpp)
    lss_add_gtest_allure_test(final_stand_host_equipment SUPPORT match_runtime hero_identity
        SOURCES ${lss_fs_equipment_test_sources}
            tests/wargear/final_stand_inventory_hover_replay.cpp
            src/variants/lssfs/wargear/final_stand_host_inventory_editor.cpp
            src/adapters/dow2/ui/wargear/detached_inventory_movie.cpp
            src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.cpp
            src/adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.cpp
            src/adapters/dow2/ui/hero_selection/roster/native_hero_roster.cpp
        CXX_STANDARD 17)
    target_include_directories(lss_final_stand_host_equipment_test PRIVATE tests/wargear/fixtures)
    if(LSS_FINAL_STAND_ROSTER_DIR)
        lss_add_gtest_allure_test(final_stand_host_equipment_roster SUPPORT match_runtime hero_identity
            SOURCES ${lss_fs_equipment_test_sources}
            CXX_STANDARD 17)
        target_compile_definitions(lss_final_stand_host_equipment_roster_test PRIVATE
            LSS_FINAL_STAND_FULL_ROSTER_TEST)
        target_include_directories(lss_final_stand_host_equipment_roster_test PRIVATE
            "${LSS_FINAL_STAND_ROSTER_DIR}")
    endif()
    lss_add_gtest_allure_test(final_stand_summon_portraits SUPPORT windows_sha256
        SOURCES tests/match/final_stand_summon_portraits_test.cpp
            src/variants/lssfs/match/mission/final_stand_summon_portraits.cpp
        LIBRARIES kernel32 advapi32
        DEFINES _WIN32_WINNT=0x0600
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(final_stand_wargear_icons SUPPORT windows_sha256
        SOURCES tests/wargear/final_stand_wargear_icons_test.cpp
            src/variants/lssfs/wargear/final_stand_wargear_icons.cpp
        LIBRARIES kernel32 advapi32
        DEFINES _WIN32_WINNT=0x0600
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(final_stand_native_map_stage NO_SHARED_SUPPORT
        SOURCES tests/match/final_stand_native_map_stage_test.cpp
            src/variants/lssfs/match/host/final_stand_native_map_stage.cpp
        LIBRARIES z kernel32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(native_ui_stub_page_search NO_SHARED_SUPPORT
        SOURCES tests/controls/native_ui_stub_page_search_test_main.cpp
            tests/controls/native_ui_stub_page_search_selftest.cpp
            src/adapters/dow2/ui/controls/native_stub_page_allocator.cpp
        LIBRARIES kernel32 user32)
    set_tests_properties(native_ui_stub_page_search PROPERTIES RUN_SERIAL TRUE)
    lss_add_gtest_allure_test(config_contract SUPPORT gear_catalog hero_identity settings_codec
        SOURCES tests/storage/config_contract_test.cpp
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(install_primitives SUPPORT windows_sha256
        SOURCES tests/storage/install_primitives_test.cpp
        LIBRARIES kernel32 advapi32
        CXX_STANDARD 17)

    set(lss_installer_test_sources
        tests/launcher/package_lifecycle_test.cpp
        src/launcher/install/package_install.cpp
        src/launcher/install/portable_transaction.cpp
        src/launcher/install/uri_protocol_registration.cpp)
    lss_add_gtest_allure_test(launcher_install_lss SUPPORT gear_catalog hero_identity settings_codec windows_sha256
        SOURCES ${lss_installer_test_sources} src/storage/config/config_service.cpp
        LIBRARIES kernel32 advapi32
        CXX_STANDARD 17)
    lss_add_gtest_allure_test(launcher_install_lssfs SUPPORT windows_sha256
        SOURCES ${lss_installer_test_sources} src/variants/lssfs/runtime/final_stand_profile.cpp
        LIBRARIES kernel32 advapi32
        CXX_STANDARD 17)
    target_compile_definitions(lss_launcher_install_lssfs_test PRIVATE
        LSS_LAUNCHER_FINAL_STAND LSS_PACKAGE_LIFECYCLE_FIXTURE)
    target_include_directories(lss_launcher_install_lssfs_test PRIVATE tests/launcher/fixtures)

    # Writes stay in a fresh direct child of this caller-owned directory.
    set(LSS_TEST_FIXTURE_ROOT "" CACHE STRING "Existing absolute caller-owned directory for configuration test fixtures")
    if(LSS_TEST_FIXTURE_ROOT)
        if(NOT IS_ABSOLUTE "${LSS_TEST_FIXTURE_ROOT}" OR NOT IS_DIRECTORY "${LSS_TEST_FIXTURE_ROOT}" OR
           LSS_TEST_FIXTURE_ROOT MATCHES "[\";\r\n]")
            message(FATAL_ERROR "LSS_TEST_FIXTURE_ROOT_INVALID: supply an existing absolute directory without quotes, semicolons or newlines")
        endif()
        file(TO_CMAKE_PATH "${LSS_TEST_FIXTURE_ROOT}" lss_test_fixture_root)
        cmake_path(NORMAL_PATH lss_test_fixture_root)
        string(REGEX REPLACE "/+$" "" lss_test_fixture_root "${lss_test_fixture_root}")
        file(TO_NATIVE_PATH "${lss_test_fixture_root}" lss_test_fixture_root_native)
        if(NOT lss_test_fixture_root_native MATCHES "^[A-Za-z]:\\\\[^\\\\].*")
            message(FATAL_ERROR "LSS_TEST_FIXTURE_ROOT_UNREPRESENTABLE: use a drive-absolute directory")
        endif()
        lss_add_gtest_allure_test(config_persistence
            SUPPORT gear_catalog hero_identity settings_codec windows_sha256
            SOURCES tests/storage/config_persistence_test.cpp
                src/storage/config/config_service.cpp
                src/variants/lssfs/runtime/final_stand_settings.cpp
            LIBRARIES kernel32 advapi32
            DEFINES LSS_CONFIG_VERIFICATION
                "LSS_CONFIG_TEST_ALLOWED_ROOT=LR\"(${lss_test_fixture_root_native})\""
            ARGS --fresh-under "${lss_test_fixture_root_native}"
            CXX_STANDARD 17)
    endif()
    add_custom_target(lss-tests DEPENDS ${lss_all_test_targets})
endif()

# Combined native lint needs actual product identity and test contexts.
if(LSS_ENABLE_NATIVE_LINT_CONTEXT AND LSS_TESTS_ONLY)
    message(FATAL_ERROR "LSS_LINT_FULL_PRODUCT_REQUIRED: disable LSS_TESTS_ONLY")
endif()
if(NOT LSS_TESTS_ONLY)
    lss_record_native_lint_sources(lss-lint-sources.txt)
    set(lss_final_stand_lint_args)
    if(TARGET LSSFS)
        list(APPEND lss_final_stand_lint_args --final-stand-roster-dir "${LSS_FINAL_STAND_ROSTER_DIR}")
    endif()
    add_custom_target(lss-lint
        COMMAND python -B "${CMAKE_CURRENT_SOURCE_DIR}/scripts/lint.py"
            --compile-commands "${CMAKE_BINARY_DIR}/compile_commands.json"
            --profile-dir "${LSS_GAME_PROFILE_DIR}"
            --loadout-dir "${LSS_LOADOUT_HEADER_DIR}"
            --runtime-identity-dir "${lss_runtime_identity_dir}"
            ${lss_final_stand_lint_args}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        USES_TERMINAL VERBATIM)
    if(LSS_ENABLE_NATIVE_LINT_CONTEXT)
        if(NOT BUILD_TESTING OR NOT TARGET lss_config_persistence_test)
            message(FATAL_ERROR "LSS_LINT_CONTEXT_REQUIRED: enable BUILD_TESTING and supply LSS_TEST_FIXTURE_ROOT")
        endif()
        add_custom_target(lss-native-lint-context)
        add_dependencies(lss-native-lint-context lss_runtime_identity
            lss_config_contract_test lss_config_persistence_test lss_companion_ready_settings_test)
        foreach(optional_target IN ITEMS LSSFS LssLauncher LssFsLauncher)
            if(TARGET "${optional_target}")
                add_dependencies(lss-native-lint-context "${optional_target}")
            endif()
        endforeach()
        add_dependencies(lss-lint lss-native-lint-context)
    endif()
endif()
