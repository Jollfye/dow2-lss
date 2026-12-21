#include "final_stand_match_hud.h"

#include "../../runtime/final_stand_host.h"
#include "../host/final_stand_local_game_info.h"
#include "../../hero_selection/roster/final_stand_roster.h"
#include "../../../../core/model/heroes/blueprint_identity.h"
#include "../../../../utils/windows_sha256.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/runtime/game_image/verified_game_image.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "../../../../utils/windows_thread_status_scope.h"
#include <cstring>

namespace lss::final_stand {
namespace {

using dow2::native_memory::PageCovers;
using dow2::native_memory::PageExecutableInImage;

constexpr unsigned kGameImage = 0x00400000u;
constexpr char kGameSha[] = LSS_SUPPORTED_GAME_SHA256;
constexpr wchar_t kSimEngine[] = L"SimEngine.dll";
constexpr char kSimSha[] = LSS_SUPPORTED_SIM_ENGINE_SHA256;
constexpr unsigned kSimPlayerIdRva = 0xEF40u;
constexpr unsigned kPlayerIdThunk = 0x00EA4F66u;
constexpr unsigned kPlayerIdImport = 0x00F884B0u;
constexpr unsigned kLocalPlayerRoot = 0x01335720u;
constexpr unsigned kGameInfoOffset = 0x118u;
constexpr unsigned kActiveGameOffset = 0x114u;
constexpr unsigned kSlotTableOffset = 0x810u;
constexpr unsigned kSlotSize = 0xA8u;
constexpr unsigned kSlotPlayerIdOffset = 0x9Cu;
constexpr unsigned kCallbackOffset = 0x7Cu;

constexpr unsigned kRankCall = 0x00B5D16Au;
constexpr unsigned kRankResume = kRankCall + 5u;
constexpr unsigned kRankGetter = 0x007E1930u;
constexpr unsigned kRankPatch = kRankCall & ~7u;
constexpr unsigned char kRankPatchBytes[8] = {0x0C, 0x50, 0xE8, 0xC1, 0x47, 0xC8, 0xFF, 0x8B};
constexpr unsigned char kRankCallerBefore[] = {0x8B, 0x15, 0x7C, 0x56, 0x33, 0x01, 0x8B, 0x42, 0x10, 0x8B, 0x40};
constexpr unsigned char kRankFormatter[] = {0x8B, 0x35, 0xE0, 0x74, 0xF8, 0x00, 0x50, 0x6A, 0x10};
constexpr unsigned char kRankGetterEntry[] = {0x51, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x10, 0x56, 0x8B, 0x75, 0x00};
constexpr unsigned char kRankGetterReturn[] = {0x5E, 0x5D, 0x5B, 0x59, 0xC2, 0x04, 0x00};
constexpr unsigned char kLocalPlayerGetter[] = {0xA1, 0x20, 0x57, 0x33, 0x01, 0x8B, 0x48, 0x08, 0x8B, 0x41, 0x04, 0xC3};
constexpr unsigned char kPlayerIdGetter[] = {0x8B, 0x41, 0x08, 0xC3};
constexpr unsigned char kPlayerIdThunkBytes[] = {0xFF, 0x25, 0xB0, 0x84, 0xF8, 0x00};
static_assert(sizeof(void*) == 4u && sizeof(LONG64) == sizeof(kRankPatchBytes));

struct LocalHostCombatLevel {
    NativeLocalScenarioInfo scenario;
    DWORD displayThread;
    unsigned generation;
    unsigned playerId;
    unsigned player;
    unsigned level;
    bool isOpenMatch;
    char squad[kBlueprintPathCapacity];
};

SRWLOCK combatLevelLock = SRWLOCK_INIT;
LocalHostCombatLevel activeCombatLevel = {};
unsigned newestGeneration = 0u;
unsigned simImage = 0u;
LONG64 installedCall = 0;
bool callExchanged = false;

template <size_t Size>
bool MatchesCode(unsigned image, unsigned address, const unsigned char (&expected)[Size]) {
    return PageExecutableInImage(address, image) && PageCovers(address, Size) &&
        std::memcmp(reinterpret_cast<const void*>(address), expected, Size) == 0;
}

bool ReadWord(unsigned base, unsigned offset, unsigned& value) {
    if (!base || base > UINT_MAX - sizeof(value) || offset > UINT_MAX - base - sizeof(value)) return false;
    SIZE_T copied = 0u;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(base + offset),
                             &value, sizeof(value), &copied) && copied == sizeof(value);
}

unsigned ReadLocalPlayer() {
    unsigned root = 0u, node = 0u, player = 0u;
    return ReadWord(kLocalPlayerRoot, 0u, root) && ReadWord(root, 8u, node) &&
        ReadWord(node, 4u, player) ? player : 0u;
}

bool MatchesPlayerId(unsigned player, unsigned expectedId) {
    if (!simImage) return false;
    const unsigned getter = simImage + kSimPlayerIdRva;
    unsigned table = 0u, method = 0u, id = 0u;
    if (!ReadWord(player, 0u, table) || !ReadWord(table, 8u, method)) return false;
    if (method != getter) {
        if (method != kPlayerIdThunk) return false;
        static bool thunkVerified = false;
        if (!thunkVerified) {
            unsigned target = 0u;
            if (!MatchesCode(kGameImage, kPlayerIdThunk, kPlayerIdThunkBytes) ||
                !ReadWord(kPlayerIdImport, 0u, target) || target != getter) {
                return false;
            }
            thunkVerified = true;
        }
    }
    return ReadWord(player, 8u, id) && id == expectedId;
}

bool IsCurrentLocalHuman(const LocalHostCombatLevel& active) {
    NativeLocalScenarioInfo current;
    unsigned running = 0u, seats = 0u, count = 0u;
    const bool readOk = active.isOpenMatch
        ? ReadCurrentAnyScenarioInfo(kGameImage, &current)
        : ReadCurrentLocalScenarioInfo(kGameImage, &current);
    if (!readOk || current.gameInfo != active.scenario.gameInfo ||
        std::strcmp(current.key, active.scenario.key) != 0 || current.gameInfo <= kGameInfoOffset ||
        !ReadWord(current.gameInfo - kGameInfoOffset, kActiveGameOffset, running) || running != 1u ||
        !ReadWord(current.gameInfo, kSlotTableOffset, seats) || !seats ||
        !ReadWord(current.gameInfo, kSlotTableOffset + 4u, count) || count != kLocalLastStandSeats ||
        seats > UINT_MAX - count * kSlotSize) return false;

    bool foundLocalHuman = false;
    unsigned matchCount = 0u;
    for (unsigned index = 0u; index < count; ++index) {
        unsigned id = 0u;
        if (!ReadWord(seats + index * kSlotSize, kSlotPlayerIdOffset, id)) return false;
        if (id == active.playerId) {
            ++matchCount;
            if (index < 3u) {
                unsigned seatType = 0u;
                const bool typeOk = ReadWord(seats + index * kSlotSize, 0u, seatType);
                if (typeOk && (seatType == 0u || seatType == 3u)) foundLocalHuman = true;
            }
        }
    }
    return foundLocalHuman && matchCount == 1u;
}

bool MatchesFrozenSquad(unsigned squad, const char* expected) {
    // The native hero lookup compares this squad key with the current record's key.
    unsigned key = 0u, filename = 0u;
    if (!ReadWord(squad, 0x44u, key) || !ReadWord(key, 0u, filename) || !filename) return false;
    char blueprint[kBlueprintPathCapacity];
    const SIZE_T bytes = std::strlen(expected) + 1u;
    SIZE_T copied = 0u;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(filename), blueprint, bytes,
                             &copied) && copied == bytes && !blueprint[bytes - 1u] &&
        SameBlueprint(expected, blueprint);
}

bool CanProjectLevel(const unsigned* saved, const LocalHostCombatLevel& active) {
    if (!active.generation || GetCurrentThreadId() != active.displayThread) return false;

    // pushfd/pushad saved EBX (the returned squad), ESP, and EAX. The HUD's
    // argument is at saved ESP + 0x74 in stock LSS. The original return and
    // untouched original getter argument are still on this bridge's stack.
    const unsigned squad = saved[4];
    unsigned resume = 0u, callback = 0u, player = 0u, owner = 0u;
    return ReadWord(saved[3], 4u, resume) && resume == kRankResume &&
        ReadWord(saved[3], kCallbackOffset, callback) && ReadWord(callback, 0u, player) &&
        player == active.player && ReadWord(squad, 0x4Cu, owner) && owner == player &&
        ReadLocalPlayer() == player && MatchesPlayerId(player, active.playerId) &&
        MatchesFrozenSquad(squad, active.squad) && IsCurrentLocalHuman(active);
}

void __attribute__((force_align_arg_pointer)) __cdecl ProjectCombatLevel(unsigned* saved) {
    const lss::ui::WindowsThreadStatusScope threadStatus;
    AcquireSRWLockShared(&combatLevelLock);
    if (CanProjectLevel(saved, activeCombatLevel)) saved[7] = activeCombatLevel.level;
    ReleaseSRWLockShared(&combatLevelLock);
}

unsigned VerifySimImage() {
    const HMODULE module = GetModuleHandleW(kSimEngine);
    const unsigned image = reinterpret_cast<unsigned>(module);
    if (!image || image > UINT_MAX - kSimPlayerIdRva ||
        !MatchesCode(image, image + kSimPlayerIdRva, kPlayerIdGetter)) return 0u;

    wchar_t game[MAX_PATH], path[MAX_PATH];
    const DWORD gameLength = GetModuleFileNameW(nullptr, game, ARRAYSIZE(game));
    const DWORD length = GetModuleFileNameW(module, path, ARRAYSIZE(path));
    if (!gameLength || gameLength >= ARRAYSIZE(game) || !length || length >= ARRAYSIZE(path) ||
        !IsInGameDirectory(game, path, kSimEngine)) return 0u;
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0u;
    char sha[65];
    const bool valid = lss::ui::Sha256HexOfFile(file, sha) && std::strcmp(sha, kSimSha) == 0;
    CloseHandle(file);
    return valid ? image : 0u;
}

// Forward a copy of the getter argument with the original registers and flags.
// The getter consumes the copy with RET 4. After the stock LSS detour's frame
// and FX save/restore, this bridge consumes the original argument with RET 4.
constexpr unsigned char kRankBridge[] = {
    0xFF, 0x74, 0x24, 0x04,                         // push [esp+4]
    0xE8, 0, 0, 0, 0,                               // call native getter
    0x9C, 0x60,                                     // pushfd, pushad
    0x8B, 0xC4,                                     // mov eax,esp
    0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,             // sub esp,528
    0x83, 0xE4, 0xF0,                               // and esp,-16
    0x89, 0x84, 0x24, 0, 0x02, 0, 0,               // mov [esp+512],eax
    0x0F, 0xAE, 0x04, 0x24,                         // fxsave [esp]
    0x50,                                           // push eax
    0xE8, 0, 0, 0, 0,                               // call ProjectCombatLevel
    0x83, 0xC4, 0x04,                               // add esp,4
    0x0F, 0xAE, 0x0C, 0x24,                         // fxrstor [esp]
    0x8B, 0xA4, 0x24, 0, 0x02, 0, 0,               // mov esp,[esp+512]
    0x61, 0x9D,                                     // popad, popfd
    0xC2, 0x04, 0x00                                // ret 4 to native formatter
};
static_assert(kRankBridge[4] == 0xE8 && kRankBridge[34] == 0xE8 && kRankBridge[55] == 0xC2);

void SetRelativeTarget(unsigned char* operand, unsigned address, unsigned target) {
    // In the 32-bit address space the processor adds this displacement modulo 2^32.
    const unsigned displacement = target - (address + sizeof(displacement));
    std::memcpy(operand, &displacement, sizeof(displacement));
}

bool InstallCombatLevelCall(unsigned image) {
    if (callExchanged) {
        unsigned char published[sizeof(installedCall)];
        std::memcpy(published, &installedCall, sizeof(published));
        return installedCall && MatchesCode(image, kRankPatch, published);
    }

    runtime::VerifiedGameImage verified;
    if (!runtime::GetVerifiedGameImage(&verified) || image != kGameImage || verified.image_base != image ||
        std::strcmp(verified.sha256, kGameSha) != 0 ||
        !MatchesCode(image, kRankPatch - sizeof(kRankCallerBefore), kRankCallerBefore) ||
        !MatchesCode(image, kRankPatch, kRankPatchBytes) || !MatchesCode(image, kRankResume, kRankFormatter) ||
        !MatchesCode(image, kRankGetter, kRankGetterEntry) ||
        !MatchesCode(image, kRankGetter + 0x7Au, kRankGetterReturn) ||
        !MatchesCode(image, 0x00AFD690u, kLocalPlayerGetter)) return false;
    simImage = VerifySimImage();
    if (!simImage) return false;

    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&ProjectCombatLevel), &self)) return false;

    auto* bridge = static_cast<unsigned char*>(VirtualAlloc(nullptr, sizeof(kRankBridge),
                                      MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!bridge) return false;
    const unsigned bridgeAddress = reinterpret_cast<unsigned>(bridge);
    std::memcpy(bridge, kRankBridge, sizeof(kRankBridge));
    SetRelativeTarget(bridge + 5u, bridgeAddress + 5u, kRankGetter);
    SetRelativeTarget(bridge + 35u, bridgeAddress + 35u, reinterpret_cast<unsigned>(&ProjectCombatLevel));

    unsigned char patchedCall[sizeof(kRankPatchBytes)];
    std::memcpy(patchedCall, kRankPatchBytes, sizeof(patchedCall));
    SetRelativeTarget(patchedCall + 3u, kRankCall + 1u, bridgeAddress);
    LONG64 expected = 0, replacement = 0;
    std::memcpy(&expected, kRankPatchBytes, sizeof(expected));
    std::memcpy(&replacement, patchedCall, sizeof(replacement));

    DWORD oldBridge = 0u, oldCode = 0u, ignored = 0u;
    auto* site = reinterpret_cast<void*>(kRankPatch);
    if (!VirtualProtect(bridge, sizeof(kRankBridge), PAGE_EXECUTE_READ, &oldBridge) ||
        !FlushInstructionCache(GetCurrentProcess(), bridge, sizeof(kRankBridge)) ||
        !VirtualProtect(site, sizeof(expected), PAGE_EXECUTE_READWRITE, &oldCode)) {
        VirtualFree(bridge, 0u, MEM_RELEASE);
        return false;
    }

    auto* word = static_cast<volatile LONG64*>(site);
    callExchanged = InterlockedCompareExchange64(word, replacement, expected) == expected;
    if (callExchanged && FlushInstructionCache(GetCurrentProcess(), site, sizeof(expected)) &&
        VirtualProtect(site, sizeof(expected), oldCode, &ignored)) {
        installedCall = replacement;
        return true;
    }

    if (callExchanged) {
        // Keep the bridge alive once a native thread could have entered it.
        InterlockedCompareExchange64(word, expected, replacement);
        FlushInstructionCache(GetCurrentProcess(), site, sizeof(expected));
    } else {
        VirtualFree(bridge, 0u, MEM_RELEASE);
    }
    VirtualProtect(site, sizeof(expected), oldCode, &ignored);
    return false;
}

} // namespace

bool ArmLocalHostCombatLevel(unsigned image, DWORD displayThread, unsigned freezeGeneration,
                             unsigned playerId, const char* squad, unsigned level,
                             bool isOpenMatch) {
    if (image != kGameImage || !displayThread || !freezeGeneration || !playerId || playerId == UINT_MAX ||
        !squad || !level || level > AuthoredMaximumLevel()) return false;
    LocalHostCombatLevel match = {};
    const size_t length = strnlen(squad, sizeof(match.squad));
    const bool readOk = isOpenMatch
        ? ReadCurrentAnyScenarioInfo(image, &match.scenario)
        : ReadCurrentLocalScenarioInfo(image, &match.scenario);
    if (!length || length == sizeof(match.squad) || FindAuthoredHero(squad) < 0 || !readOk) return false;
    match.displayThread = displayThread;
    match.generation = freezeGeneration;
    match.playerId = playerId;
    match.player = ReadLocalPlayer();
    match.level = level;
    match.isOpenMatch = isOpenMatch;
    std::memcpy(match.squad, squad, length + 1u);

    AcquireSRWLockExclusive(&combatLevelLock);
    const bool fresh = freezeGeneration > newestGeneration;
    if (fresh) {
        newestGeneration = freezeGeneration;
        activeCombatLevel = {};
    }
    NativeLocalScenarioInfo current;
    const bool curOk = isOpenMatch
        ? ReadCurrentAnyScenarioInfo(image, &current)
        : ReadCurrentLocalScenarioInfo(image, &current);
    const bool armed = fresh && match.player && InstallCombatLevelCall(image) &&
        MatchesPlayerId(match.player, playerId) && ReadLocalPlayer() == match.player &&
        curOk && current.gameInfo == match.scenario.gameInfo &&
        std::strcmp(current.key, match.scenario.key) == 0;
    if (armed) activeCombatLevel = match;
    ReleaseSRWLockExclusive(&combatLevelLock);
    return armed;
}

void ClearLocalHostCombatLevel() {
    AcquireSRWLockExclusive(&combatLevelLock);
    activeCombatLevel = {};
    ReleaseSRWLockExclusive(&combatLevelLock);
}

} // namespace lss::final_stand
