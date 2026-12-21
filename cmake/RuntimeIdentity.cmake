function(lss_add_runtime_identity runtime target folder)
    set(identity_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/${folder}/$<CONFIG>")
    set(identity_header "${identity_dir}/runtime_build_identity.h")
    set(identity_stamp "${identity_dir}/runtime_build_identity.stamp")
    set(generator "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/GenerateRuntimeIdentity.cmake")
    set(template "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/runtime_build_identity.h.in")
    add_custom_command(OUTPUT "${identity_stamp}"
        BYPRODUCTS "${identity_header}"
        COMMAND "${CMAKE_COMMAND}" "-DLSS_BINARY=$<TARGET_FILE:${runtime}>"
            "-DLSS_TARGET=${runtime}" "-DLSS_OBJDUMP=${LSS_OBJDUMP}"
            "-DLSS_IDENTITY_OUTPUT=${identity_header}" "-DLSS_IDENTITY_TEMPLATE=${template}"
            -P "${generator}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${identity_stamp}"
        DEPENDS ${runtime} "${generator}" "${template}"
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/VerifyNative.cmake"
        VERBATIM COMMENT "Generate player identity from ${runtime}.dll")
    add_custom_target(${target} DEPENDS "${identity_stamp}")
    set(${target}_dir "${identity_dir}" PARENT_SCOPE)
    set(${target}_header "${identity_header}" PARENT_SCOPE)
endfunction()
