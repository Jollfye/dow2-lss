#include "lua_allure_host.h"
#include "allure_test_helpers.h"

#include <allure-cpp.h>
#include <gtest/gtest.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lss { namespace test {

namespace {

constexpr const char* kLuaFailureRegistryKey = "lss_lua_failure_reported";

int LuaAllureStep(lua_State* L) {
    const char* stepName = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);

    int pcallRc = 0;
    std::string errMsg;

    allure::step(stepName, [&]() {
        lua_pushvalue(L, 2);
        pcallRc = lua_pcall(L, 0, LUA_MULTRET, 0);
        if (pcallRc != 0) {
            const char* err = lua_tostring(L, -1);
            errMsg = err ? err : "unknown Lua error";
            lua_pop(L, 1);

            lua_getfield(L, LUA_REGISTRYINDEX, kLuaFailureRegistryKey);
            const bool alreadyReported = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (!alreadyReported) {
                lua_pushboolean(L, 1);
                lua_setfield(L, LUA_REGISTRYINDEX, kLuaFailureRegistryKey);
                ADD_FAILURE() << errMsg;
            }
        }
    });

    if (pcallRc != 0) {
        return luaL_error(L, "%s", errMsg.c_str());
    }
    return lua_gettop(L) - 2;
}

int LuaAllureParam(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* value = luaL_checkstring(L, 2);
    const char* mode = luaL_optstring(L, 3, "default");

    const std::string modeStr(mode);
    if (modeStr == "hidden") {
        allure::test().hiddenParameter(name, value);
    } else if (modeStr == "masked") {
        allure::test().maskedParameter(name, value);
    } else {
        allure::test().parameter(name, value);
    }
    return 0;
}

int LuaAllureAttach(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* content = luaL_checkstring(L, 2);
    const char* mimeType = luaL_optstring(L, 3, "text/plain");
    if (std::string(mimeType) == "application/json") {
        lss::test::AttachJson(name, content);
    } else {
        allure::attachText(name, content);
    }
    return 0;
}

int LuaAllureMeta(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto meta = allure::test();

    lua_getfield(L, 1, "name");
    if (lua_isstring(L, -1)) meta.name(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "description");
    if (lua_isstring(L, -1)) meta.description(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "epic");
    if (lua_isstring(L, -1)) meta.epic(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "feature");
    if (lua_isstring(L, -1)) meta.feature(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "story");
    if (lua_isstring(L, -1)) meta.story(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "layer");
    if (lua_isstring(L, -1)) meta.label("layer", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "language");
    if (lua_isstring(L, -1)) meta.label("language", lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "owner");
    if (lua_isstring(L, -1)) meta.owner(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "severity");
    if (lua_isstring(L, -1)) meta.severity(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "tag");
    if (lua_isstring(L, -1)) meta.tag(lua_tostring(L, -1));
    lua_pop(L, 1);

    lua_getfield(L, 1, "tags");
    if (lua_istable(L, -1)) {
        const size_t n = lua_objlen(L, -1);
        for (size_t i = 1; i <= n; ++i) {
            lua_rawgeti(L, -1, static_cast<int>(i));
            if (lua_isstring(L, -1)) {
                meta.tag(lua_tostring(L, -1));
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    return 0;
}

struct LuaCloser {
    void operator()(lua_State* L) const noexcept {
        if (L) lua_close(L);
    }
};

LuaRunResult ExecuteLuaScript(
    const std::string& relativeScriptPath,
    const std::string* onlyCaseId,
    const std::vector<std::string>& scriptArgs) {
    LuaRunResult result;
    std::unique_ptr<lua_State, LuaCloser> guard(luaL_newstate());
    lua_State* L = guard.get();
    if (!L) {
        result.errorMessage = "luaL_newstate() returned nullptr";
        return result;
    }

    luaL_openlibs(L);

    lua_pushboolean(L, 0);
    lua_setfield(L, LUA_REGISTRYINDEX, kLuaFailureRegistryKey);

    lua_pushcfunction(L, &LuaAllureStep);
    lua_setglobal(L, "allure_step");
    lua_pushcfunction(L, &LuaAllureParam);
    lua_setglobal(L, "allure_param");
    lua_pushcfunction(L, &LuaAllureAttach);
    lua_setglobal(L, "allure_attach");
    lua_pushcfunction(L, &LuaAllureMeta);
    lua_setglobal(L, "allure_meta");

    allure::test().label("language", "lua");

    if (onlyCaseId != nullptr) {
        lua_pushstring(L, onlyCaseId->c_str());
        lua_setglobal(L, "LSS_LUA_ONLY_CASE");
        lua_pushboolean(L, 0);
        lua_setglobal(L, "LSS_LUA_CASE_MATCHED");
    }

    const std::string scriptPath = ResolvePublicPath(relativeScriptPath);

    // Populate standard Lua global `arg` matching standalone `lua5.1` invocations.
    lua_newtable(L);
    lua_pushstring(L, scriptPath.c_str());
    lua_rawseti(L, -2, 0);
    for (size_t i = 0; i < scriptArgs.size(); ++i) {
        lua_pushstring(L, scriptArgs[i].c_str());
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    lua_setglobal(L, "arg");

    if (luaL_loadfile(L, scriptPath.c_str()) != 0 || lua_pcall(L, 0, 0, 0) != 0) {
        const char* err = lua_tostring(L, -1);
        result.errorMessage = err ? err : "unknown Lua 5.1 error";
        lua_pop(L, 1);
        return result;
    }

    if (onlyCaseId != nullptr) {
        lua_getglobal(L, "LSS_LUA_CASE_MATCHED");
        const bool matched = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (!matched) {
            result.errorMessage = "Lua case id not matched: " + *onlyCaseId;
            return result;
        }
    }

    result.passed = true;
    return result;
}

} // namespace

std::string ResolvePublicPath(const std::string& relativePath) {
#ifdef LSS_PUBLIC_ROOT
    const std::filesystem::path base(LSS_PUBLIC_ROOT);
    const std::filesystem::path candidate = (base / relativePath).lexically_normal();
    if (std::filesystem::exists(candidate)) {
        return candidate.generic_string();
    }
#endif
    return std::filesystem::path(relativePath).lexically_normal().generic_string();
}

LuaRunResult RunLuaSuiteFile(
    const std::string& relativeScriptPath,
    const std::vector<std::string>& scriptArgs) {
    return ExecuteLuaScript(relativeScriptPath, nullptr, scriptArgs);
}

LuaRunResult RunLuaSuiteCase(
    const std::string& relativeScriptPath,
    const std::string& caseId,
    const std::vector<std::string>& scriptArgs) {
    return ExecuteLuaScript(relativeScriptPath, &caseId, scriptArgs);
}

} } // namespace lss::test
