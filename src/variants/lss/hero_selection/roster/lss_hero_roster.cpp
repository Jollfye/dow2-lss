#include "lss_hero_roster.h"

#include <limits.h>
#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../core/model/heroes/blueprint_identity.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/session/session_state.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"

namespace lss::ui {
namespace {

struct AuthoredLevel {
    unsigned titleUcs;
    unsigned firstRewardIndex;
};

struct AuthoredHero {
    const char* blueprint;
    const char* portrait;
    const char* smallPortrait;
    unsigned firstWargear;
    unsigned wargearCount;
};

struct AuthoredWargear {
    unsigned blueprintIndex;
    unsigned minimumLevel;
    bool isDefault;
};

#include "lss_roster.generated.h"

static_assert(ARRAYSIZE(kHeroes) == lss::kHeroCount, "Retribution hero count mismatch");
static_assert(ARRAYSIZE(kHeroLevels) == ARRAYSIZE(kHeroes), "Retribution hero level catalogue mismatch");
constexpr unsigned kMaximumLevel = ARRAYSIZE(kExperienceByLevel) - 1u;

unsigned g_nextHeroEditorOwner = 0u;

struct CopiedRosterContext {
    const HeroSelectionCopiedRow* rows;
    unsigned count;
};

HeroSelectionRowRead ReadCopiedRosterRow(void* context, unsigned row, HeroSelectionCopiedRow* out) {
    const auto* copied = static_cast<const CopiedRosterContext*>(context);
    if (!copied || !out || row >= copied->count) return HeroSelectionRowRead::SelectorRowUnreadable;
    *out = copied->rows[row];
    return HeroSelectionRowRead::Copied;
}

unsigned CaptureCurrentUiThread(void*) {
    return static_cast<unsigned>(GetCurrentThreadId());
}

} // namespace

int FindLssAuthoredHero(const char* blueprint) {
    if (!blueprint) return -1;
    for (unsigned hero = 0u; hero < ARRAYSIZE(kHeroes); ++hero) {
        if (lss::SameBlueprint(kHeroes[hero].blueprint, blueprint))
            return static_cast<int>(hero);
    }
    return -1;
}

const char* LssAuthoredHeroBlueprint(unsigned canonicalHero) {
    const char* blueprint = lss::HeroBlueprint(canonicalHero);
    const int authored = FindLssAuthoredHero(blueprint);
    return authored >= 0 ? kHeroes[authored].blueprint : blueprint;
}

const char* FindLssAuthoredNextWargear(const char* blueprint, unsigned level) {
    if (!level || level >= kMaximumLevel) return nullptr;
    const int hero = FindLssAuthoredHero(blueprint);
    if (hero < 0) return nullptr;
    const unsigned rewardIndex = kHeroLevels[hero][level].firstRewardIndex;
    return rewardIndex < ARRAYSIZE(kWargearBlueprints) ? kWargearBlueprints[rewardIndex] : nullptr;
}

unsigned LssAuthoredMaximumLevel() {
    return kMaximumLevel;
}

unsigned NextLssHeroEditorOwner() {
    if (g_nextHeroEditorOwner >= 0x7FFFFFFFu) return 0u;
    return ++g_nextHeroEditorOwner;
}

bool SyncLssHeroRosterFromNative(unsigned generation) {
    const DWORD uiThread = NativeEngineThreadId();
    if (!VerifiedStandaloneGameImage() || !uiThread || GetCurrentThreadId() != uiThread)
        return false;

    const auto& binding = LssHeroRosterBinding();
    if (binding.roster.Ready(generation) && binding.roster.PbgGeneration() == generation &&
        binding.roster.CaptureThread() == uiThread) {
        return true;
    }

    HeroSelectionCopiedRow copied[lss::dow2::kNativeHeroSelectorCapacity] = {};
    unsigned count = 0u;
    if (!lss::dow2::CopyNativeHeroRoster(g_base, copied, ARRAYSIZE(copied), &count) ||
        count != kHeroSelectionRosterCount) {
        binding.joinRefusal = "copy_native_hero_roster_failed";
        return false;
    }

    CopiedRosterContext context = {copied, count};
    const HeroSelectionRosterPorts ports = {&context, &ReadCopiedRosterRow, &CaptureCurrentUiThread};
    HeroSelectionJoinResult result = {};
    binding.roster.BeginEditorCapture();
    const bool joined = binding.roster.JoinCopiedRows(ports, generation, &result);
    ++binding.captureCalls;
    binding.captureRows = count;
    binding.joinRefusal = result.refusal ? result.refusal : "unknown";
    return joined && result.outcome == HeroSelectionJoinOutcome::Joined;
}

bool LssHeroRosterJoined(unsigned generation) {
    return LssHeroRosterBinding().roster.Ready(generation);
}

bool ReadLssPlayableRandomHeroes(unsigned form, unsigned* mask) {
    if (!mask) return false;
    *mask = 0u;
    const DWORD uiThread = NativeEngineThreadId();
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!form || !VerifiedStandaloneGameImage() || !uiThread || uiThread != GetCurrentThreadId() ||
        !lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, &lobby) ||
        lobby.form != reinterpret_cast<void*>(form)) return false;

    // Use the same initialized service and read-only decision as the stock
    // hero panel's Receive_CanAccessHero. The panel supplies the PBG filename.
    constexpr unsigned kServiceRootRva = 0x00F35A78u;
    constexpr unsigned kAccessServiceOffset = 0x1388u;
    constexpr unsigned kCanAccessRva = 0x003BBAF0u;
    constexpr unsigned char queryEntry[] = {0x50, 0x8B, 0x44, 0x24, 0x08, 0xE8, 0x16, 0, 0, 0};
    const unsigned query = g_base + kCanAccessRva;
    const unsigned rootAddress = g_base + kServiceRootRva;
    if (!WindowMatches(query, queryEntry, sizeof(queryEntry)) || !ReadableRange(rootAddress, 4u))
        return false;
    const unsigned root = *reinterpret_cast<const unsigned*>(rootAddress);
    if (!root || root > UINT_MAX - kAccessServiceOffset - 0x111u) return false;
    const unsigned service = root + kAccessServiceOffset;
    if (!ReadableRange(service, 0x111u) || !*reinterpret_cast<const unsigned char*>(service + 0x110u))
        return false;

    HeroSelectionCopiedRow rows[kHeroSelectionRosterCount] = {};
    unsigned count = 0u;
    const auto filename = lss::dow2::ResolveNativeBlueprintFilename(g_base);
    if (!filename || !lss::dow2::CopyNativeHeroRoster(g_base, rows, ARRAYSIZE(rows), &count) ||
        count != ARRAYSIZE(rows)) return false;
    unsigned allowed = 0u;
    unsigned seen = 0u;
    for (unsigned row = 0; row < count; ++row) {
        const int hero = HeroSelectionRosterIdentity::CanonicalFromToken(rows[row].filename);
        if (hero < 0 || (seen & (1u << hero)) || !ReadableRange(rows[row].pbg, sizeof(unsigned))) return false;
        seen |= 1u << hero;
        const char* path = filename(reinterpret_cast<void*>(rows[row].pbg));
        char verified[kHeroSelectionFilenameCapacity];
        if (!lss::dow2::CopyNativeHeroFilename(reinterpret_cast<unsigned>(path), verified, sizeof(verified)) ||
            strcmp(verified, rows[row].filename) != 0) return false;
        unsigned answer = 14u;
        asm volatile("pushl %[service]\n\tcall *%[query]"
                     : "+a"(answer)
                     : "D"(path), [service] "r"(service), [query] "r"(query)
                     : "ecx", "edx", "cc", "memory");
        if (static_cast<unsigned char>(answer)) allowed |= 1u << hero;
    }
    *mask = allowed;
    return true;
}

bool LssHeroExpectedOrderMatches(unsigned generation) {
    return LssHeroRosterBinding().roster.ExpectedOrder(generation);
}

int LssHeroCanonicalForNativeIndex(unsigned nativeIndex, unsigned generation) {
    return LssHeroRosterBinding().roster.CanonicalForNativeIndex(nativeIndex, generation);
}

bool LssHeroPbgForCanonical(unsigned hero, unsigned* pbgOut, const char** why) {
    if (pbgOut) *pbgOut = 0u;
    if (!pbgOut || hero >= kHeroSelectionRosterCount) {
        if (why) *why = "hero_roster_invalid_arg";
        return false;
    }
    const DWORD uiThread = NativeEngineThreadId();
    if (!VerifiedStandaloneGameImage() || !uiThread || GetCurrentThreadId() != uiThread) {
        if (why) *why = "hero_roster_unverified_thread";
        return false;
    }
    const auto& binding = LssHeroRosterBinding();
    LssSessionStateV1 session = {};
    if (!ReadSessionSnapshot(&session)) {
        if (why) *why = "hero_roster_session_unavailable";
        return false;
    }
    if (!binding.roster.Ready(session.generation) ||
        binding.roster.PbgGeneration() != session.generation ||
        binding.roster.CaptureThread() != uiThread) {
        if (!SyncLssHeroRosterFromNative(session.generation)) {
            if (why) *why = binding.joinRefusal ? binding.joinRefusal : "hero_roster_sync_failed";
            return false;
        }
    }
    const unsigned pbg = binding.roster.Pbg(hero);
    if (!pbg) {
        if (why) *why = "hero_roster_empty_pbg";
        return false;
    }
    *pbgOut = pbg;
    return true;
}

bool FindLssNativeHeroPanel(unsigned parent, unsigned* panelOut) {
    constexpr unsigned kChildVectorBeginOffset = 0x30u;
    constexpr unsigned kChildVectorEndOffset = 0x34u;
    constexpr unsigned kMaxChildren = 256u;
    if (panelOut) *panelOut = 0u;
    if (!panelOut || !parent || parent > UINT_MAX - kChildVectorEndOffset - sizeof(unsigned) ||
        !ReadableRange(parent, kChildVectorEndOffset + sizeof(unsigned)) ||
        *(const unsigned*)parent != FormVtableExpected()) {
        return false;
    }
    const unsigned begin = *(const unsigned*)(parent + kChildVectorBeginOffset);
    const unsigned end = *(const unsigned*)(parent + kChildVectorEndOffset);
    if (!begin || end <= begin || ((begin | end) & 3u) != 0u) return false;
    const unsigned bytes = end - begin;
    if (bytes / 4u > kMaxChildren || !ReadableRange(begin, bytes)) return false;

    unsigned found = 0u;
    unsigned candidate = 0u;
    for (unsigned cursor = begin; cursor < end; cursor += 4u) {
        const unsigned child = *(const unsigned*)cursor;
        if (!child || !ReadableRange(child, sizeof(unsigned))) return false;
        if (lss::dow2::IsInitializedNativeHeroMoviePanel(
                g_base, reinterpret_cast<const void*>(static_cast<ULONG_PTR>(child)))) {
            candidate = child;
            ++found;
        }
    }
    if (found != 1u) return false;
    *panelOut = candidate;
    return true;
}

bool HideLssNativeHeroPanel(unsigned panel) {
    constexpr unsigned kHeroHideRva = 0x0008A5E9u;
    constexpr unsigned char kHideEntryBytes[19] = {
        0x33u, 0xC0u, 0x50u, 0x50u, 0x50u, 0x68u, 0u, 0u, 0u, 0u,
        0x88u, 0x41u, 0x7Eu, 0xE8u, 0x71u, 0x35u, 0xFDu, 0xFFu, 0xC3u
    };
    unsigned char expected[19] = {};
    memcpy(expected, kHideEntryBytes, sizeof(expected));
    const unsigned receiver = NativeRuntimeVa(kImageBase + 0x00C96394u);
    memcpy(expected + 6u, &receiver, sizeof(receiver));

    void* const panelPtr = reinterpret_cast<void*>(static_cast<ULONG_PTR>(panel));
    if (!lss::dow2::IsNativeHeroMoviePanel(g_base, panelPtr) ||
        !WindowMatches(NativeRuntimeVa(kImageBase + kHeroHideRva), expected, sizeof(expected))) {
        return false;
    }
    using HideHeroSelectFn = void (__thiscall *)(void*);
    reinterpret_cast<HideHeroSelectFn>(
        static_cast<ULONG_PTR>(NativeRuntimeVa(kImageBase + kHeroHideRva)))(panelPtr);
    return ReadableRange(panel + 0x7Eu, 1u) && *(const unsigned char*)(panel + 0x7Eu) == 0u;
}

} // namespace lss::ui
