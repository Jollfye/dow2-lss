if(LSS_TESTS_ONLY)
    set(_lss_allure_default ON)
else()
    set(_lss_allure_default OFF)
endif()
option(LSS_ENABLE_ALLURE "Enable GoogleTest and Allure 3 reporting for native tests" ${_lss_allure_default})

if(LSS_ENABLE_ALLURE)
    if(NOT CMAKE_C_COMPILER)
        find_program(_lss_gcc NAMES i686-w64-mingw32-gcc HINTS "${lss_compiler_dir}" NO_DEFAULT_PATH REQUIRED)
        set(CMAKE_C_COMPILER "${_lss_gcc}")
    endif()
    enable_language(C)

    include(FetchContent)

    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.15.2
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(googletest)

    set(FMT_DOC OFF CACHE BOOL "" FORCE)
    set(FMT_TEST OFF CACHE BOOL "" FORCE)
    set(FMT_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        fmt
        GIT_REPOSITORY https://github.com/fmtlib/fmt.git
        GIT_TAG 11.1.4
        GIT_SHALLOW TRUE
    )

    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    set(JSON_Install OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
        GIT_SHALLOW TRUE
    )

    set(ALLURE_ENABLE_GOOGLETEST ON CACHE BOOL "" FORCE)
    set(ALLURE_ENABLE_CPPUTEST OFF CACHE BOOL "" FORCE)
    set(ALLURE_BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(ALLURE_BUILD_INTEGRATION_TESTS OFF CACHE BOOL "" FORCE)
    set(ALLURE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        AllureCpp
        GIT_REPOSITORY https://github.com/Jollfye/allure-cpp.git
        GIT_TAG main
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(AllureCpp)

    foreach(_dep_target IN ITEMS gtest fmt AllureCpp)
        if(TARGET ${_dep_target})
            target_compile_options(${_dep_target} PRIVATE -m32 -O2)
        endif()
    endforeach()

    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/tests/support/lua51" "${CMAKE_BINARY_DIR}/lss_lua51_build")

    add_library(lss_gtest_allure_main STATIC EXCLUDE_FROM_ALL
        tests/support/allure_gtest_main.cpp
        tests/support/lua_allure_host.cpp)
    target_compile_options(lss_gtest_allure_main PRIVATE -m32 -O2 -Wall -Wextra)
    target_compile_definitions(lss_gtest_allure_main PRIVATE
        NOMINMAX
        LSS_USE_ALLURE=1
        "LSS_PUBLIC_ROOT=\"${CMAKE_CURRENT_SOURCE_DIR}\"")
    target_include_directories(lss_gtest_allure_main PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(lss_gtest_allure_main PUBLIC AllureCpp gtest lss_lua51_embedded ws2_32 kernel32 shell32)
    set_target_properties(lss_gtest_allure_main PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
else()
    add_library(lss_standalone_test_runner STATIC EXCLUDE_FROM_ALL
        tests/support/standalone_runner.cpp)
    target_compile_options(lss_standalone_test_runner PRIVATE ${lss_exe_flags})
    target_compile_definitions(lss_standalone_test_runner PRIVATE
        NOMINMAX
        "LSS_PUBLIC_ROOT=\"${CMAKE_CURRENT_SOURCE_DIR}\"")
    target_include_directories(lss_standalone_test_runner PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(lss_standalone_test_runner PUBLIC kernel32 shell32)
    set_target_properties(lss_standalone_test_runner PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
endif()

function(lss_add_gtest_allure_test name)
    cmake_parse_arguments(ARG
        "NO_SHARED_SUPPORT;NO_ALLURE_MAIN;LUA_EMBEDDED"
        "CXX_STANDARD"
        "SOURCES;LIBRARIES;SUPPORT;DEFINES;INCLUDE_DIRECTORIES;ARGS"
        ${ARGN})
    if(ARG_UNPARSED_ARGUMENTS OR NOT ARG_SOURCES)
        message(FATAL_ERROR "Invalid lss_add_gtest_allure_test arguments for ${name}")
    endif()
    if(ARG_LUA_EMBEDDED AND NOT LSS_ENABLE_ALLURE)
        return()
    endif()
    set(target "lss_${name}_test")
    add_executable(${target} EXCLUDE_FROM_ALL ${ARG_SOURCES})
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" ${ARG_INCLUDE_DIRECTORIES})
    target_compile_definitions(${target} PRIVATE
        NOMINMAX
        "LSS_PUBLIC_ROOT=\"${CMAKE_CURRENT_SOURCE_DIR}\""
        ${ARG_DEFINES})
    if(LSS_ENABLE_ALLURE)
        target_compile_options(${target} PRIVATE -m32 -O2 -Wall -Wextra)
        target_compile_definitions(${target} PRIVATE LSS_USE_ALLURE=1)
        target_link_options(${target} PRIVATE -m32 -static -static-libgcc -static-libstdc++)
        if(NOT ARG_NO_ALLURE_MAIN)
            target_link_libraries(${target} PRIVATE lss_gtest_allure_main)
        endif()
        target_link_libraries(${target} PRIVATE AllureCpp gtest ws2_32 shell32)
    else()
        target_compile_options(${target} PRIVATE ${lss_exe_flags})
        target_link_options(${target} PRIVATE -m32 -static -static-libgcc)
        if(NOT ARG_NO_ALLURE_MAIN)
            target_link_libraries(${target} PRIVATE lss_standalone_test_runner)
        endif()
        target_link_libraries(${target} PRIVATE shell32)
    endif()

    if(ARG_SUPPORT)
        lss_link_test_objects(${target} ${ARG_SUPPORT})
    elseif(NOT ARG_NO_SHARED_SUPPORT)
        target_link_libraries(${target} PRIVATE lss_test_support)
    endif()

    if(ARG_LIBRARIES)
        target_link_libraries(${target} PRIVATE ${ARG_LIBRARIES})
    else()
        target_link_libraries(${target} PRIVATE kernel32)
    endif()

    if(ARG_CXX_STANDARD)
        set_target_properties(${target} PROPERTIES CXX_STANDARD ${ARG_CXX_STANDARD} CXX_STANDARD_REQUIRED YES)
    else()
        set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES)
    endif()

    set(lss_all_test_targets ${lss_all_test_targets} ${target} PARENT_SCOPE)
    add_test(NAME ${name} COMMAND ${target} ${ARG_ARGS})
endfunction()
