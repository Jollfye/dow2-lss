set(LSS_LUA51_SOURCE_DIR "" CACHE PATH "Optional local Lua 5.1.5 src/ directory")

if(LSS_LUA51_SOURCE_DIR AND EXISTS "${LSS_LUA51_SOURCE_DIR}/lua.h")
    set(_lss_lua_src_dir "${LSS_LUA51_SOURCE_DIR}")
else()
    include(FetchContent)
    FetchContent_Declare(
        lss_lua51
        URL https://www.lua.org/ftp/lua-5.1.5.tar.gz
        URL_HASH SHA256=2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(lss_lua51)
    set(_lss_lua_src_dir "${lss_lua51_SOURCE_DIR}/src")
endif()

file(GLOB _lss_lua_sources CONFIGURE_DEPENDS "${_lss_lua_src_dir}/*.c")
list(FILTER _lss_lua_sources EXCLUDE REGEX "/(lua|luac|print)\\.c$")

add_library(lss_lua51_embedded STATIC EXCLUDE_FROM_ALL ${_lss_lua_sources})
target_include_directories(lss_lua51_embedded PUBLIC "${_lss_lua_src_dir}")
target_compile_definitions(lss_lua51_embedded PRIVATE LUA_USE_WINDOWS)
target_compile_options(lss_lua51_embedded PRIVATE -m32 -O2)
set_target_properties(lss_lua51_embedded PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED YES)
