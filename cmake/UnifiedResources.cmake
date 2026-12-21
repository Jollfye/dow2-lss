include_guard(GLOBAL)

set(lss_companion_table_pin_file "${CMAKE_CURRENT_LIST_DIR}/../packaging/config/companion_table_pins.json")
file(READ "${lss_companion_table_pin_file}" lss_companion_table_pins)

function(lss_verify_companion_table role path)
    if(NOT role STREQUAL "art" AND NOT role STREQUAL "cell")
        message(FATAL_ERROR "LSS_RESOURCE_ROLE_UNKNOWN: ${role}")
    endif()
    if(NOT IS_ABSOLUTE "${path}" OR NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
        message(FATAL_ERROR "LSS_RESOURCE_INPUT_MISSING: ${role}; supply an existing absolute file path")
    endif()
    file(SIZE "${path}" actual_size)
    set(pin "game_${role}")
    string(JSON game_size GET "${lss_companion_table_pins}" "${pin}" bytes)
    if(role STREQUAL "art" AND NOT actual_size EQUAL game_size)
        set(pin "recorded_${role}")
    endif()
    string(JSON expected_size GET "${lss_companion_table_pins}" "${pin}" bytes)
    string(JSON expected_hash GET "${lss_companion_table_pins}" "${pin}" sha256)
    if(NOT actual_size EQUAL expected_size)
        message(FATAL_ERROR "LSS_RESOURCE_SIZE_MISMATCH: ${role} (${actual_size}; expected ${expected_size})")
    endif()
    file(SHA256 "${path}" actual_hash)
    string(TOUPPER "${actual_hash}" actual_hash)
    if(NOT actual_hash STREQUAL expected_hash)
        message(FATAL_ERROR "LSS_RESOURCE_HASH_MISMATCH: ${role} (${actual_hash})")
    endif()
    if(ARGC GREATER 2)
        set(${ARGV2}_bytes "${expected_size}" PARENT_SCOPE)
        set(${ARGV2}_hash "${expected_hash}" PARENT_SCOPE)
    endif()
endfunction()

function(lss_add_unified_resources target)
    lss_verify_companion_table(art "${LSS_COMPANION_ART_TABLE}")
    lss_verify_companion_table(cell "${LSS_COMPANION_CELL_TABLE}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${LSS_COMPANION_ART_TABLE}" "${LSS_COMPANION_CELL_TABLE}" "${lss_companion_table_pin_file}")

    # Snapshots are generated only in the selected build tree and are not source
    # inputs for publication or package assembly.
    set(resource_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/unified-resources")
    set(resource_rc "${resource_dir}/companion_tables.rc")
    set(art_header "${resource_dir}/companion_expected_art_by_ordinal.inc")
    set(identity_header "${resource_dir}/companion_resource_identity.inc")
    set(art_snapshot "${resource_dir}/companion_art.bin")
    set(cell_snapshot "${resource_dir}/companion_cell.bin")
    set(generator "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/GenerateUnifiedResources.cmake")
    set(pin_module "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")
    add_custom_command(OUTPUT "${resource_rc}" "${art_header}" "${identity_header}"
        BYPRODUCTS "${art_snapshot}" "${cell_snapshot}"
        COMMAND "${CMAKE_COMMAND}"
            "-DLSS_RESOURCE_ART_INPUT=${LSS_COMPANION_ART_TABLE}"
            "-DLSS_RESOURCE_CELL_INPUT=${LSS_COMPANION_CELL_TABLE}"
            "-DLSS_RESOURCE_BUILD_ROOT=${CMAKE_BINARY_DIR}"
            "-DLSS_RESOURCE_OUTPUT_DIR=${resource_dir}"
            -P "${generator}"
        DEPENDS "${LSS_COMPANION_ART_TABLE}" "${LSS_COMPANION_CELL_TABLE}"
            "${generator}" "${pin_module}" "${lss_companion_table_pin_file}"
        VERBATIM COMMENT "Verify and snapshot the required local companion tables")
    set_source_files_properties("${resource_rc}" PROPERTIES GENERATED TRUE
        OBJECT_DEPENDS "${art_snapshot};${cell_snapshot}")
    set_source_files_properties("${art_header}" "${identity_header}" PROPERTIES GENERATED TRUE HEADER_FILE_ONLY TRUE)
    # The UI compilation must wait for the same verified snapshot that produces
    # the embedded resources, including on a clean parallel build.
    set_property(SOURCE src/variants/lss/wargear/catalog/native_wargear_record.cpp APPEND PROPERTY
        OBJECT_DEPENDS "${art_header}")
    set_property(SOURCE src/adapters/dow2/runtime/services/companion_loadout_resources.cpp APPEND PROPERTY
        OBJECT_DEPENDS "${identity_header}")
    target_include_directories(${target} PRIVATE "${resource_dir}")
    target_sources(${target} PRIVATE "${resource_rc}" "${art_header}" "${identity_header}")
endfunction()
