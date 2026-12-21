#include "final_stand_scenario_start.h"

#include "../mission/final_stand_match_hud.h"

#include "../../runtime/final_stand_host.h"
#include "final_stand_local_game_info.h"
#include "../../loading/final_stand_loading_party.h"
#include "final_stand_local_host.h"
#include "../mission/final_stand_local_progression.h"
#include "../../lobby/start/final_stand_local_start.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include <string.h>

namespace lss::final_stand {
#if defined(LSSFS_DIAGNOSTIC_SCENARIO_START)
void RecordDiagnosticScenarioStart(const char* key, unsigned generation, bool matched, bool bound);
#endif

namespace {

using namespace dow2::native_memory;

constexpr unsigned kNativeStartScriptCallRva = 0x00027ABEu;
constexpr unsigned kNativeStartScriptImportRva = 0x00B8816Cu;
constexpr unsigned kNativeStartScriptRva = 0x0003FA50u;
constexpr wchar_t kSimEngine[] = L"SimEngine.dll";

// The engine passes the current Scar in ECX with no stack arguments.
using StartScript = bool (__fastcall*)(void*);

struct PendingScenarioStart {
    unsigned image;
    unsigned gameInfo;
    unsigned generation;
    bool isOpen;
    char scenarioKey[256];
};

SRWLOCK scenarioLock = SRWLOCK_INIT;
PendingScenarioStart pending = {};
StartScript originalStart = nullptr;

bool __fastcall StartLocalScenario(void* scar);

bool ChangeStartScriptEntry(unsigned image, StartScript current, StartScript replacement) {
    const unsigned entry = image + kNativeStartScriptImportRva;
    auto* slot = reinterpret_cast<void* volatile*>(entry);
    DWORD old = 0u;
    if (!PageCovers(entry, sizeof(void*)) ||
        !VirtualProtect(reinterpret_cast<void*>(entry), sizeof(void*), PAGE_READWRITE, &old)) return false;

    auto* expected = reinterpret_cast<void*>(current);
    auto* changed = reinterpret_cast<void*>(replacement);
    const bool exchanged = InterlockedCompareExchangePointer(slot, changed, expected) == expected;
    DWORD ignored = 0u;
    if (VirtualProtect(reinterpret_cast<void*>(entry), sizeof(void*), old, &ignored)) return exchanged;

    if (exchanged) InterlockedCompareExchangePointer(slot, expected, changed);
    VirtualProtect(reinterpret_cast<void*>(entry), sizeof(void*), old, &ignored);
    return false;
}

StartScript ResolveStartScript(unsigned image, const wchar_t* game) {
    const unsigned slot = image + kNativeStartScriptImportRva;
    const unsigned call = image + kNativeStartScriptCallRva;
    unsigned char instruction[] = {0xFF, 0x15, 0u, 0u, 0u, 0u};
    memcpy(instruction + 2u, &slot, sizeof(slot));
    if (!PageExecutableInImage(call, image) || !PageCovers(call, sizeof(instruction)) ||
        memcmp(reinterpret_cast<const void*>(call), instruction, sizeof(instruction)) != 0) return nullptr;

    const HMODULE sim = GetModuleHandleW(kSimEngine);
    wchar_t path[MAX_PATH];
    const DWORD length = sim ? GetModuleFileNameW(sim, path, ARRAYSIZE(path)) : 0u;
    if (!length || length >= ARRAYSIZE(path) || !IsInGameDirectory(game, path, kSimEngine)) return nullptr;

    constexpr unsigned char entry[] = {0x64, 0xA1, 0u, 0u, 0u, 0u, 0x6A, 0xFF};
    const auto native = GetProcAddress(sim, "?StartScript@Scar@@QAE_NXZ");
    const unsigned address = reinterpret_cast<unsigned>(native);
    const unsigned simBase = reinterpret_cast<unsigned>(sim);
    if (!PageExecutableInImage(address, simBase) || address - simBase != kNativeStartScriptRva ||
        !PageCovers(address, sizeof(entry)) ||
        memcmp(reinterpret_cast<const void*>(address), entry, sizeof(entry)) != 0) return nullptr;
    return reinterpret_cast<StartScript>(address);
}

void ClearScenarioStart() {
    if (!pending.generation) return;
    ChangeStartScriptEntry(pending.image, &StartLocalScenario, originalStart);
    pending = {};
}

bool __fastcall StartLocalScenario(void* scar) {
    AcquireSRWLockExclusive(&scenarioLock);
    const PendingScenarioStart start = pending;
    const StartScript native = originalStart;
    ClearScenarioStart();
    ReleaseSRWLockExclusive(&scenarioLock);

    if (!start.generation) return native(scar);
    ClearLocalHostCombatLevel();
    NativeLocalScenarioInfo current = {};
    bool matched = false;
    bool bound = false;
    if (start.isOpen) {
        matched = scar && ReadCurrentAnyScenarioInfo(start.image, &current) &&
            strcmp(current.key, start.scenarioKey) == 0 &&
            HasPendingOpenMissionPlan(current.key, start.generation);
        bound = matched && BindPendingOpenCompanionScar(scar, current.key, start.generation);
        if (!matched || !bound) {
            ClearLocalProgressionIsolation(start.generation);
            CancelOpenMissionPlan(start.generation);
        }
    } else {
        matched = scar && ReadCurrentLocalScenarioInfo(start.image, &current) &&
            current.gameInfo == start.gameInfo && HasPendingLocalCompanionPlan(current.key, start.generation);
        bound = matched && BindPendingLocalCompanionScar(scar, current.key, start.generation);
    }
#if defined(LSSFS_DIAGNOSTIC_SCENARIO_START)
    RecordDiagnosticScenarioStart(current.key, start.generation, matched, bound);
#endif
    if (!matched) {
        if (!start.isOpen) {
            ClearLocalProgressionIsolation(start.generation);
            LssFsCancelLocalCompanionPlanV1(start.generation);
        }
        return native(scar);
    }

    const bool started = bound && native(scar);
    if (!started) {
        ClearLocalHostCombatLevel();
        ClearLocalProgressionIsolation(start.generation);
        if (start.isOpen) CancelOpenMissionPlan(start.generation);
        else LssFsCancelLocalCompanionPlanV1(start.generation);
    }
    return started;
}

bool ArmScenarioStart(unsigned image, const NativeLocalScenarioInfo& scenario,
                      unsigned generation, const wchar_t* game, bool isOpen = false) {
    const StartScript native = ResolveStartScript(image, game);
    HMODULE runtime = nullptr;
    if (!native || !GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&StartLocalScenario), &runtime)) return false;

    AcquireSRWLockExclusive(&scenarioLock);
    bool armed = false;
    if ((!pending.generation || isOpen) && (!originalStart || originalStart == native)) {
        if (pending.generation && pending.generation != generation) ClearScenarioStart();
        unsigned entry = 0u;
        const bool ownEntry = ReadU32(image + kNativeStartScriptImportRva, &entry) &&
                              entry == reinterpret_cast<unsigned>(&StartLocalScenario);
        originalStart = native;
        armed = ownEntry || ChangeStartScriptEntry(image, native, &StartLocalScenario);
        if (armed) {
            pending = {};
            pending.image = image;
            pending.gameInfo = scenario.gameInfo;
            pending.generation = generation;
            pending.isOpen = isOpen;
            if (isOpen) {
                const size_t keyLen = strnlen(scenario.key, sizeof(pending.scenarioKey));
                if (keyLen && keyLen < sizeof(pending.scenarioKey)) {
                    memcpy(pending.scenarioKey, scenario.key, keyLen + 1u);
                } else {
                    armed = false;
                    ClearScenarioStart();
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&scenarioLock);
    return armed;
}

} // namespace

bool StartPreparedLocalLastStand(LocalGameInfoDraft& draft, const char* scenarioKey,
                                 unsigned freezeGeneration) {
    if (!scenarioKey || !FinalStandHostActive() ||
        !HasPendingLocalCompanionPlan(scenarioKey, freezeGeneration)) return false;
    wchar_t game[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, game, ARRAYSIZE(game));
    const unsigned image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    NativeLocalSeat seats[kLocalLastStandSeats];
    NativeLocalScenarioInfo scenario;
    if (!length || length >= ARRAYSIZE(game) || !image || image > UINT_MAX - kNativeStartScriptImportRva ||
        !HasLocalFinalStandMission(game) || !draft.ReadSeats(seats) || !seats[0].ready ||
        !ReadCurrentLocalScenarioInfo(image, &scenario) || strcmp(scenario.key, scenarioKey) != 0 ||
        !PrepareLocalProgressionIsolation(image, scenario, freezeGeneration)) return false;
    if (!ArmScenarioStart(image, scenario, freezeGeneration, game)) {
        ClearLocalProgressionIsolation(freezeGeneration);
        return false;
    }

    PrepareLocalLoadingParty(image, scenario, freezeGeneration, draft);
    if (draft.RequestStart()) return true;
    ClearLocalProgressionIsolation(freezeGeneration);
    ClearLocalLoadingParty();
    AcquireSRWLockExclusive(&scenarioLock);
    if (pending.generation == freezeGeneration) ClearScenarioStart();
    ReleaseSRWLockExclusive(&scenarioLock);
    return false;
}

bool StartPreparedLocalLastStand(unsigned imageBase, const LocalStartRoute& route,
                                 unsigned freezeGeneration) {
    LocalLastStandHostRace race;
    unsigned partySize = 0u;
    if (!FinalStandHostActive() || !HasPendingLocalCompanionPlan(route.scenarioKey, freezeGeneration) ||
        !dow2::ReadNativeLastStandPartySize(imageBase, &partySize) || partySize != 1u ||
        !ReadLocalLastStandHostRace(imageBase, route.hostLoadout, &race)) return false;

    LocalGameInfoDraft draft;
    NativeLocalSeat seats[kLocalLastStandSeats];
    // The mission receives the selected squad and gear with the frozen party.
    // The native seat supplies its own default hero choice for local play.
    if (!draft.Prepare(imageBase, route.nativeScenario) || !draft.ReadSeats(seats) ||
        !draft.ConfigureHost(race.alias, seats[0].heroChoice) ||
        !draft.ReadSeats(seats) || seats[0].race != race.id) return false;

    return StartPreparedLocalLastStand(draft, route.scenarioKey, freezeGeneration);
}

bool ArmOpenScenarioStart(unsigned imageBase, const char* scenarioKey, unsigned freezeGeneration) {
    if (!scenarioKey || !scenarioKey[0] || !freezeGeneration || !FinalStandHostActive() ||
        !HasPendingOpenMissionPlan(scenarioKey, freezeGeneration)) {
        return false;
    }
    wchar_t game[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, game, ARRAYSIZE(game));
    if (!length || length >= ARRAYSIZE(game) || !imageBase || imageBase > UINT_MAX - kNativeStartScriptImportRva ||
        !HasLocalFinalStandMission(game)) {
        return false;
    }
    NativeLocalScenarioInfo openInfo = {};
    const size_t keyLen = strnlen(scenarioKey, sizeof(openInfo.key));
    if (!keyLen || keyLen >= sizeof(openInfo.key)) return false;
    memcpy(openInfo.key, scenarioKey, keyLen + 1u);
    return ArmScenarioStart(imageBase, openInfo, freezeGeneration, game, true);
}

void DisarmOpenScenarioStart(unsigned freezeGeneration) {
    AcquireSRWLockExclusive(&scenarioLock);
    if (pending.isOpen && (!freezeGeneration || pending.generation == freezeGeneration)) {
        ClearScenarioStart();
    }
    ReleaseSRWLockExclusive(&scenarioLock);
}

} // namespace lss::final_stand
