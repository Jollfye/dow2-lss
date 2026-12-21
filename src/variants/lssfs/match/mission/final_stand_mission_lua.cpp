#include "final_stand_mission_lua.h"

#include "final_stand_mission_lua.generated.h"
#include "../../runtime/final_stand_host.h"
#include "final_stand_local_progression.h"
#include "../../lobby/start/final_stand_local_start.h"
#include "final_stand_match_hud.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

namespace lss::final_stand {
namespace {

constexpr wchar_t kLuaConfigModule[] = L"LuaConfig.dll";
constexpr wchar_t kSimEngineModule[] = L"SimEngine.dll";
constexpr char kTakeCompanionPlan[] = "LssFsTakeLocalCompanionPlan";
constexpr int kLuaGlobals = -10002;
constexpr int kGenerationUpvalue = kLuaGlobals - 1;
constexpr int kHostUpvalue = kLuaGlobals - 2;
constexpr int kLuaNil = 0;
constexpr int kLuaNumber = 3;
constexpr int kLuaTable = 5;
constexpr int kLuaFunction = 6;
constexpr int kLuaMaskCall = 1 << 0;
constexpr int kFirstCompanionWorldSlot = 2;

using LuaCallback = int (WINAPI*)(void*);
using LuaHook = void (WINAPI*)(void*, void*);

void* g_armedMissionState = nullptr;

struct MissionLuaApi {
    int (WINAPI* checkStack)(void*, int);
    int (WINAPI* getTop)(void*);
    void (WINAPI* setTop)(void*, int);
    void (WINAPI* pushValue)(void*, int);
    void (WINAPI* getField)(void*, int, const char*);
    void (WINAPI* setField)(void*, int, const char*);
    int (WINAPI* type)(void*, int);
    int (WINAPI* rawEqual)(void*, int, int);
    LuaCallback (WINAPI* toCallback)(void*, int);
    double (WINAPI* toNumber)(void*, int);
    void (WINAPI* pushNil)(void*);
    void (WINAPI* pushNumber)(void*, double);
    void (WINAPI* pushString)(void*, const char*, unsigned);
    void (WINAPI* pushBoolean)(void*, int);
    void (WINAPI* pushClosure)(void*, LuaCallback, int);
    void (WINAPI* createTable)(void*, int, int);
    void (WINAPI* setElement)(void*, int, int);
    int (WINAPI* getInfo)(void*, const char*, void*);
    int (WINAPI* setHook)(void*, LuaHook, int, int);
    LuaHook (WINAPI* getHook)(void*);
    int (WINAPI* getHookMask)(void*);
    int (WINAPI* getHookCount)(void*);
    int (WINAPI* loadBuffer)(void*, const char*, unsigned, const char*);
    int (WINAPI* pcall)(void*, int, int, int);

    bool Available() const {
        return checkStack && getTop && setTop && pushValue && getField && setField && type &&
               rawEqual && toCallback && toNumber && pushNil && pushNumber && pushString &&
               pushBoolean && pushClosure && createTable && setElement && getInfo && setHook &&
               getHook && getHookMask && getHookCount && loadBuffer && pcall;
    }
};

template <typename Function>
Function GameExport(HMODULE library, const char* name) {
    return reinterpret_cast<Function>(reinterpret_cast<uintptr_t>(GetProcAddress(library, name)));
}

MissionLuaApi ResolveMissionLua(HMODULE library) {
    if (!library) return {};
    return {
        GameExport<decltype(MissionLuaApi::checkStack)>(library, "_lua_checkstack@8"),
        GameExport<decltype(MissionLuaApi::getTop)>(library, "_lua_gettop@4"),
        GameExport<decltype(MissionLuaApi::setTop)>(library, "_lua_settop@8"),
        GameExport<decltype(MissionLuaApi::pushValue)>(library, "_lua_pushvalue@8"),
        GameExport<decltype(MissionLuaApi::getField)>(library, "_lua_getfield@12"),
        GameExport<decltype(MissionLuaApi::setField)>(library, "_lua_setfield@12"),
        GameExport<decltype(MissionLuaApi::type)>(library, "_lua_type@8"),
        GameExport<decltype(MissionLuaApi::rawEqual)>(library, "_lua_rawequal@12"),
        GameExport<decltype(MissionLuaApi::toCallback)>(library, "_lua_tocfunction@8"),
        GameExport<decltype(MissionLuaApi::toNumber)>(library, "_lua_tonumber@8"),
        GameExport<decltype(MissionLuaApi::pushNil)>(library, "_lua_pushnil@4"),
        GameExport<decltype(MissionLuaApi::pushNumber)>(library, "_lua_pushnumber@12"),
        GameExport<decltype(MissionLuaApi::pushString)>(library, "_lua_pushlstring@12"),
        GameExport<decltype(MissionLuaApi::pushBoolean)>(library, "_lua_pushboolean@8"),
        GameExport<decltype(MissionLuaApi::pushClosure)>(library, "_lua_pushcclosure@12"),
        GameExport<decltype(MissionLuaApi::createTable)>(library, "_lua_createtable@12"),
        GameExport<decltype(MissionLuaApi::setElement)>(library, "_lua_rawseti@12"),
        GameExport<decltype(MissionLuaApi::getInfo)>(library, "_lua_getinfo@12"),
        GameExport<decltype(MissionLuaApi::setHook)>(library, "_lua_sethook@16"),
        GameExport<decltype(MissionLuaApi::getHook)>(library, "_lua_gethook@4"),
        GameExport<decltype(MissionLuaApi::getHookMask)>(library, "_lua_gethookmask@4"),
        GameExport<decltype(MissionLuaApi::getHookCount)>(library, "_lua_gethookcount@4"),
        GameExport<decltype(MissionLuaApi::loadBuffer)>(library, "_luaL_loadbuffer@16"),
        GameExport<decltype(MissionLuaApi::pcall)>(library, "_lua_pcall@16"),
    };
}

HMODULE GameModule(const wchar_t* name) {
    const HMODULE library = GetModuleHandleW(name);
    if (!library) return nullptr;
    wchar_t executable[MAX_PATH], modulePath[MAX_PATH];
    const DWORD executableLength = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    const DWORD pathLength = GetModuleFileNameW(library, modulePath, ARRAYSIZE(modulePath));
    if (!executableLength || executableLength >= ARRAYSIZE(executable) ||
        !pathLength || pathLength >= ARRAYSIZE(modulePath) ||
        !IsInGameDirectory(executable, modulePath, name)) return nullptr;
    return library;
}

unsigned ReadIdentity(const MissionLuaApi& lua, void* mission, int index) {
    if (lua.type(mission, index) != kLuaNumber) return 0;
    const double value = lua.toNumber(mission, index);
    if (!(value > 0 && value <= UINT_MAX)) return 0;
    const auto identity = static_cast<unsigned>(value);
    return value == identity ? identity : 0u;
}

void SetNumber(const MissionLuaApi& lua, void* mission, const char* name, unsigned value) {
    lua.pushNumber(mission, value);
    lua.setField(mission, -2, name);
}

void SetPaintChapter(const MissionLuaApi& lua, void* mission,
                     const char (&chapter)[LSS_FROZEN_AI_PAINT_KEY_CAP]) {
    if (!LssFrozenAiPaintKeySafeV1(chapter)) return;
    lua.pushString(mission, chapter, static_cast<unsigned>(strlen(chapter)));
    lua.setField(mission, -2, "paintChapter");
}

void SetLoadoutPaint(const MissionLuaApi& lua, void* mission,
                     const char (&chapter)[LSS_FROZEN_AI_PAINT_KEY_CAP], const LssArmyPainterPalette& paint) {
    SetPaintChapter(lua, mission, chapter);
    if (!paint.present) return;
    const auto field = [&](const char* name, const char* value) {
        lua.pushString(mission, value, static_cast<unsigned>(strlen(value)));
        lua.setField(mission, -2, name);
    };
    lua.createTable(mission, 0, 6);
    field("primary", paint.primary);
    field("secondary", paint.secondary);
    field("tint", paint.tint);
    field("extra", paint.extra);
    field("badge", paint.badge);
    SetNumber(lua, mission, "pattern", paint.pattern);
    lua.setField(mission, -2, "paintPalette");
}

void SetCompanionWargear(const MissionLuaApi& lua, void* mission, const CompanionMissionLoadout& loadout) {
    lua.createTable(mission, loadout.equippedCount, 0);
    for (unsigned cell = 0; cell < loadout.equippedCount; ++cell) {
        const char* item = loadout.equipped[cell];
        lua.pushString(mission, item, static_cast<unsigned>(strlen(item)));
        lua.setElement(mission, -2, cell + 1);
    }
    lua.setField(mission, -2, "wargear");
}

void PushLoadout(const MissionLuaApi& lua, void* mission, const CompanionMissionSlot& slot,
                 const LssArmyPainterPalette& paint) {
    const auto& loadout = slot.loadout;
    lua.createTable(mission, 0, 3);
    lua.pushString(mission, loadout.squadBlueprint, static_cast<unsigned>(strlen(loadout.squadBlueprint)));
    lua.setField(mission, -2, "sbp");
    SetCompanionWargear(lua, mission, loadout);
    SetLoadoutPaint(lua, mission, slot.paintChapter, paint);
}

void PushHostLoadout(const MissionLuaApi& lua, void* mission, const LocalHostMissionLoadout& loadout) {
    // Equipment keys consumed by Final Stand's native human player script.
    constexpr const char* keys[] = {
        "accessory_1", "accessory_2", "accessory_3", "armor", "commander_accessory", "weapon_1", "weapon_2"
    };
    static_assert(ARRAYSIZE(keys) == dow2::kNativeLastStandGearCells);
    lua.createTable(mission, 0, 3);
    lua.pushString(mission, loadout.squad, static_cast<unsigned>(strlen(loadout.squad)));
    lua.setField(mission, -2, "sbp");
    lua.createTable(mission, 0, ARRAYSIZE(keys));
    for (unsigned cell = 0; cell < ARRAYSIZE(keys); ++cell) {
        const char* item = loadout.equipped[cell];
        lua.pushString(mission, item, static_cast<unsigned>(strlen(item)));
        lua.setField(mission, -2, keys[cell]);
    }
    lua.setField(mission, -2, "wargear");
    SetLoadoutPaint(lua, mission, loadout.paintChapter, loadout.paintPalette);
}

int WINAPI CaptureMissionResults(void* mission) {
    const auto lua = ResolveMissionLua(GetModuleHandleW(kLuaConfigModule));
    if (lua.Available())
        CaptureCompletedMatchStatistics(reinterpret_cast<unsigned>(GetModuleHandleW(nullptr)),
                                        ReadIdentity(lua, mission, kGenerationUpvalue));
    return 0;
}

int WINAPI TakeLocalCompanionPlan(void* mission) {
    const auto lua = ResolveMissionLua(GetModuleHandleW(kLuaConfigModule));
    if (!lua.Available()) return 0;
    const unsigned generation = ReadIdentity(lua, mission, kGenerationUpvalue);
    const unsigned host = ReadIdentity(lua, mission, kHostUpvalue);
    if (!generation) return 0;
    LocalCompanionPlan plan = {};
    LocalHostMissionLoadout hostLoadout = {};
    OpenMissionPlan openPlan = {};
    LocalCompanionPlayerIds playerIds = {};
    bool isOpenPlan = false;
    if (host) {
        if (!TakeLocalMissionPlan(generation, host, &plan, &hostLoadout)) return 0;
    } else {
        // A no-argument call identifies a registered deferred plan. Only the
        // call with validated world IDs can consume it.
        const int arguments = lua.getTop(mission);
        if (arguments == 0) {
            lua.pushBoolean(mission, 1);
            return 1;
        }
        if (arguments != 1 + static_cast<int>(kCompanionPartySlots)) return 0;
        playerIds.hostId = ReadIdentity(lua, mission, 1);
        for (unsigned slot = 0; slot < kCompanionPartySlots; ++slot)
            playerIds.companions[slot] = ReadIdentity(lua, mission, kFirstCompanionWorldSlot + slot);
        const auto image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
        if (TakeDeferredOpenMissionPlan(generation, playerIds, &openPlan)) {
            if (!BindOpenProgressionParty(image, openPlan, playerIds)) return 0;
            const unsigned localId = (openPlan.localHumanIndex == 0u)
                ? playerIds.hostId
                : playerIds.companions[openPlan.localHumanIndex - 1u];
            const auto& localHuman = openPlan.humans[openPlan.localHumanIndex];
            if (localHuman.displayLevel) {
                ArmLocalHostCombatLevel(image, localHuman.displayThread, generation, localId,
                                        localHuman.squad, localHuman.displayLevel, true);
            }
            isOpenPlan = true;
        } else {
            if (!TakeDeferredLocalMissionPlan(generation, playerIds, &plan, &hostLoadout) ||
                !BindLocalProgressionParty(image, plan, hostLoadout.squad)) return 0;
            if (hostLoadout.displayLevel) {
                ArmLocalHostCombatLevel(image, hostLoadout.displayThread, generation, plan.hostId,
                                        hostLoadout.squad, hostLoadout.displayLevel);
            }
        }
    }

    lua.createTable(mission, 0, 5);
    lua.pushNumber(mission, generation);
    lua.pushClosure(mission, &CaptureMissionResults, 1);
    lua.setField(mission, -2, "captureResults");
    if (isOpenPlan) {
        SetNumber(lua, mission, "hostId", playerIds.hostId);
        lua.createTable(mission, openPlan.humanCount, 0);
        for (unsigned h = 0u; h < openPlan.humanCount && h < 3u; ++h) {
            PushHostLoadout(lua, mission, openPlan.humans[h]);
            if (h == 0u) {
                lua.pushValue(mission, -1);
                lua.setField(mission, -4, "hostLoadout");
            }
            lua.setElement(mission, -2, static_cast<int>(h + 1u));
        }
        lua.setField(mission, -2, "humanLoadouts");
        lua.createTable(mission, kFirstCompanionWorldSlot - 1 + kCompanionPartySlots, 0);
        for (unsigned index = 0; index < kCompanionPartySlots; ++index) {
            const auto& slot = openPlan.companions[index];
            lua.createTable(mission, 0, 2);
            SetNumber(lua, mission, "playerId", slot.playerId);
            if (slot.kind == LSS_SLOT_HUMAN) {
                lua.pushBoolean(mission, 1);
                lua.setField(mission, -2, "human");
            } else if (slot.kind == LSS_SLOT_EMPTY) {
                lua.pushBoolean(mission, 1);
                lua.setField(mission, -2, "empty");
            } else if (slot.kind == LSS_SLOT_AI_RANDOM) {
                SetNumber(lua, mission, "level", slot.randomLevel);
                const char* squad = slot.loadout.squadBlueprint;
                lua.pushString(mission, squad, static_cast<unsigned>(strlen(squad)));
                lua.setField(mission, -2, "sbp");
                SetCompanionWargear(lua, mission, slot.loadout);
                SetPaintChapter(lua, mission, slot.paintChapter);
            } else if (slot.kind == LSS_SLOT_AI_CUSTOM) {
                PushLoadout(lua, mission, slot, openPlan.customPaintPalette);
                lua.setField(mission, -2, "loadout");
            }
            lua.setElement(mission, -2, kFirstCompanionWorldSlot + index);
        }
        lua.setField(mission, -2, "slots");
        return 1;
    }
    SetNumber(lua, mission, "hostId", plan.hostId);
    if (hostLoadout.squad[0]) {
        lua.createTable(mission, 1, 0);
        PushHostLoadout(lua, mission, hostLoadout);
        lua.pushValue(mission, -1);
        lua.setField(mission, -4, "hostLoadout");
        lua.setElement(mission, -2, 1);
        lua.setField(mission, -2, "humanLoadouts");
    }
    lua.createTable(mission, kFirstCompanionWorldSlot - 1 + kCompanionPartySlots, 0);
    for (unsigned index = 0; index < kCompanionPartySlots; ++index) {
        const auto& slot = plan.companions[index];
        lua.createTable(mission, 0, 2);
        SetNumber(lua, mission, "playerId", slot.playerId);
        if (slot.kind == LSS_SLOT_EMPTY) {
            lua.pushBoolean(mission, 1);
            lua.setField(mission, -2, "empty");
        } else if (slot.kind == LSS_SLOT_AI_RANDOM) {
            SetNumber(lua, mission, "level", slot.randomLevel);
            const char* squad = slot.loadout.squadBlueprint;
            lua.pushString(mission, squad, static_cast<unsigned>(strlen(squad)));
            lua.setField(mission, -2, "sbp");
            SetCompanionWargear(lua, mission, slot.loadout);
            SetPaintChapter(lua, mission, slot.paintChapter);
        } else if (slot.kind == LSS_SLOT_AI_CUSTOM) {
            PushLoadout(lua, mission, slot, plan.paintPalettes[index]);
            lua.setField(mission, -2, "loadout");
        }
        lua.setElement(mission, -2, kFirstCompanionWorldSlot + index);
    }
    lua.setField(mission, -2, "slots");
    return 1;
}

void WINAPI OnSurviveInitializeHook(void* mission, void* debugInfo) {
    if (!mission || mission != g_armedMissionState || !debugInfo) return;
    const auto lua = ResolveMissionLua(GetModuleHandleW(kLuaConfigModule));
    if (!lua.Available()) return;
    const int entryTop = lua.getTop(mission);
    if (!lua.checkStack(mission, 4) || !lua.getInfo(mission, "f", debugInfo)) {
        lua.setTop(mission, entryTop);
        return;
    }
    const int calledFn = entryTop + 1;
    lua.getField(mission, kLuaGlobals, "Survive");
    if (lua.type(mission, -1) != kLuaTable) {
        lua.setTop(mission, entryTop);
        return;
    }
    lua.getField(mission, -1, "Initialize");
    const bool matched = lua.type(mission, -1) == kLuaFunction && lua.rawEqual(mission, calledFn, -1) != 0;
    lua.setTop(mission, entryTop);
    if (!matched) return;

    // One shot: disarm before executing Survive.Initialize so nested Lua calls run unhooked.
    lua.setHook(mission, nullptr, 0, 0);
    g_armedMissionState = nullptr;
    if (lua.checkStack(mission, 2) &&
        lua.loadBuffer(mission, reinterpret_cast<const char*>(kFinalStandMissionOverlayLua),
                       kFinalStandMissionOverlayLuaSize, "lssfs_mission_overlay.lua") == 0) {
        (void)lua.pcall(mission, 0, 0, 0);
    }
    lua.setTop(mission, entryTop);
}

} // namespace

bool BindLocalCompanionMissionLua(void* mission, unsigned freezeGeneration, unsigned hostId) {
    const auto lua = ResolveMissionLua(GameModule(kLuaConfigModule));
    if (!lua.Available() || !lua.checkStack(mission, 2)) return false;
    const int top = lua.getTop(mission);
    lua.getField(mission, kLuaGlobals, kTakeCompanionPlan);
    const bool available = lua.type(mission, -1) == kLuaNil ||
        lua.toCallback(mission, -1) == &TakeLocalCompanionPlan;
    lua.setTop(mission, top);
    if (!available) return false;

    const LuaHook currentHook = lua.getHook(mission);
    const int currentMask = lua.getHookMask(mission);
    const int currentCount = lua.getHookCount(mission);
    if (currentHook && currentHook != &OnSurviveInitializeHook) return false;
    if (!currentHook && (currentMask != 0 || currentCount != 0)) return false;

    HMODULE runtime = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&TakeLocalCompanionPlan), &runtime)) return false;
    lua.pushNumber(mission, freezeGeneration);
    lua.pushNumber(mission, hostId);
    lua.pushClosure(mission, &TakeLocalCompanionPlan, 2);
    lua.setField(mission, kLuaGlobals, kTakeCompanionPlan);

    g_armedMissionState = mission;
    if (!lua.setHook(mission, &OnSurviveInitializeHook, kLuaMaskCall, 0)) {
        g_armedMissionState = nullptr;
        return false;
    }
    return true;
}

bool BindLocalCompanionMissionScar(void* scar, unsigned freezeGeneration, unsigned hostId) {
    const HMODULE sim = GameModule(kSimEngineModule);
    const HMODULE config = GameModule(kLuaConfigModule);
    if (!scar || !sim || !config) return false;

    using GetState = void* (__thiscall*)(void*);
    const auto getConfig = GameExport<GetState>(sim, "?GetState@Scar@@QAEPAVLuaConfig@@XZ");
    const auto getLua = GameExport<GetState>(config, "?GetState@LuaConfig@@QAEPAUlua_State@@XZ");
    if (!getConfig || !getLua) return false;

    void* const nativeConfig = getConfig(scar);
    void* const mission = nativeConfig ? getLua(nativeConfig) : nullptr;
    return mission && BindLocalCompanionMissionLua(mission, freezeGeneration, hostId);
}

} // namespace lss::final_stand
