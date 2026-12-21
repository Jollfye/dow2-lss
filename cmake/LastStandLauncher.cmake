set(LSS_LAUNCHER_GENERATION 1 CACHE STRING "Launcher release generation")
option(LSS_ENABLE_DEVELOPMENT_PROFILE "Seed development diagnostics on initial setup; not for release" OFF)

function(lss_add_launcher target resource_dir)
    cmake_parse_arguments(ARG "" "ICON;BANNER" "SOURCES;OPTIONS;INCLUDE_DIRECTORIES;DEPENDENCIES" ${ARGN})
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Unparsed launcher arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT LSS_LAUNCHER_GENERATION MATCHES "^[1-9][0-9]*$" OR LSS_LAUNCHER_GENERATION GREATER 4294967295)
        message(FATAL_ERROR "LSS_LAUNCHER_GENERATION must be a positive 32-bit unsigned integer.")
    endif()
    if(NOT IS_ABSOLUTE "${resource_dir}" OR
       NOT EXISTS "${resource_dir}/launcher_resources.h" OR
       NOT EXISTS "${resource_dir}/launcher_package.rc")
        message(FATAL_ERROR "${target} needs an absolute prepared launcher resources directory.")
    endif()
    if(NOT ARG_ICON)
        set(ARG_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/shared/launcher/lss_icon.ico")
    endif()
    if(NOT ARG_BANNER)
        set(ARG_BANNER "${CMAKE_CURRENT_SOURCE_DIR}/assets/shared/launcher/lss_banner.png")
    endif()
    if(NOT EXISTS "${ARG_ICON}" OR NOT EXISTS "${ARG_BANNER}")
        message(FATAL_ERROR "${target} needs valid launcher UI artwork assets (${ARG_ICON}, ${ARG_BANNER}).")
    endif()
    set(lss_launcher_manifest "${CMAKE_CURRENT_SOURCE_DIR}/cmake/launcher_asinvoker.manifest")
    set(lss_product_version_header "${CMAKE_CURRENT_SOURCE_DIR}/src/core/version/product_version.h")
    if(NOT EXISTS "${lss_launcher_manifest}" OR NOT EXISTS "${lss_product_version_header}")
        message(FATAL_ERROR "${target} needs launcher_asinvoker.manifest and product_version.h.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${lss_product_version_header}")
    file(READ "${lss_product_version_header}" lss_version_header_text)
    string(REGEX MATCH "kMajor = ([0-9]+)u;" lss_major_match "${lss_version_header_text}")
    set(LSS_PRODUCT_VERSION_MAJOR "${CMAKE_MATCH_1}")
    string(REGEX MATCH "kMinor = ([0-9]+)u;" lss_minor_match "${lss_version_header_text}")
    set(LSS_PRODUCT_VERSION_MINOR "${CMAKE_MATCH_1}")
    string(REGEX MATCH "kPatch = ([0-9]+)u;" lss_patch_match "${lss_version_header_text}")
    set(LSS_PRODUCT_VERSION_PATCH "${CMAKE_MATCH_1}")
    string(REGEX MATCH "kSemVer\\[\\] = \"([^\"]+)\";" lss_semver_match "${lss_version_header_text}")
    set(LSS_PRODUCT_VERSION_STRING "${CMAKE_MATCH_1}")
    if(NOT lss_major_match OR NOT lss_minor_match OR NOT lss_patch_match OR NOT lss_semver_match)
        message(FATAL_ERROR "Failed to parse version constants from ${lss_product_version_header}.")
    endif()
    set(LSS_LAUNCHER_INTERNAL_NAME "${target}")
    set(LSS_LAUNCHER_ORIGINAL_FILENAME "${target}.exe")
    if(target STREQUAL "LssFsLauncher")
        set(LSS_LAUNCHER_PRODUCT_NAME "Last Stand Solo for Final Stand")
        set(LSS_LAUNCHER_FILE_DESCRIPTION "Last Stand Solo for Final Stand Launcher")
    else()
        set(LSS_LAUNCHER_PRODUCT_NAME "Last Stand Solo")
        set(LSS_LAUNCHER_FILE_DESCRIPTION "Last Stand Solo Launcher")
    endif()
    file(TO_CMAKE_PATH "${ARG_ICON}" LSS_LAUNCHER_ICON_PATH)
    file(TO_CMAKE_PATH "${ARG_BANNER}" LSS_LAUNCHER_BANNER_PATH)
    file(TO_CMAKE_PATH "${lss_launcher_manifest}" LSS_LAUNCHER_MANIFEST_PATH)
    set(resource_rc "${CMAKE_CURRENT_BINARY_DIR}/${target}-resources.rc")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/launcher_ui.rc.in" "${resource_rc}" @ONLY)
    find_program(LSS_WINDRES NAMES i686-w64-mingw32-windres windres
        HINTS "${lss_compiler_dir}" NO_DEFAULT_PATH REQUIRED)
    set(resource_object "${CMAKE_CURRENT_BINARY_DIR}/${target}-resources.o")
    file(GLOB payload_files CONFIGURE_DEPENDS "${resource_dir}/payload/*.bin")
    add_custom_command(OUTPUT "${resource_object}"
        COMMAND "${LSS_WINDRES}" --include-dir "${resource_dir}"
            --input "${resource_rc}"
            --output "${resource_object}" --output-format coff
        DEPENDS "${resource_rc}" "${resource_dir}/launcher_package.rc" ${payload_files}
            "${ARG_ICON}" "${ARG_BANNER}" "${lss_launcher_manifest}"
        VERBATIM COMMENT "Embed the verified ${target} installation and UI resources")
    set_source_files_properties("${resource_object}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
    lss_add_native(${target} EXE exe
        SOURCES src/launcher/LastStandLauncher.cpp src/launcher/window/launcher_window.cpp src/launcher/window/launcher_text.cpp
            src/launcher/window/launcher_version.cpp src/launcher/window/launcher_self_removal.cpp src/launcher/install/package_install.cpp
            src/launcher/install/portable_transaction.cpp src/launcher/install/embedded_package.cpp
            src/launcher/install/launcher_package_snapshot.cpp src/launcher/install/uri_protocol_registration.cpp
            src/launcher/update/release_update_protocol.cpp src/launcher/update/github_release_client.cpp
            src/launcher/update/launcher_self_update.cpp
            src/core/network/lobby_invite_link.cpp src/core/network/lobby_invite_ipc_client.cpp
            src/utils/windows_sha256.cpp
            ${ARG_SOURCES} "${resource_object}"
        OPTIONS -D_WIN32_WINNT=0x0600
            -DLSS_LAUNCHER_GENERATION=${LSS_LAUNCHER_GENERATION}u ${ARG_OPTIONS}
        INCLUDE_DIRECTORIES "${resource_dir}" "${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/launch"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/install" ${ARG_INCLUDE_DIRECTORIES}
        LINK_OPTIONS -mwindows
        LIBRARIES winhttp z kernel32 user32 gdi32 gdiplus msimg32 comctl32 dwmapi advapi32 psapi shell32 ole32)
    target_compile_definitions(${target} PRIVATE LSS_USE_GENERATED_INVITE_URLS=1)
    if(LSS_ENABLE_DEVELOPMENT_PROFILE)
        target_compile_definitions(${target} PRIVATE LSS_ENABLE_DEVELOPMENT_PROFILE)
    endif()
    add_dependencies(${target} ${ARG_DEPENDENCIES})
endfunction()
