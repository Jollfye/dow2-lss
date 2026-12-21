#include "match_runtime.h"
#include "../model/heroes/hero_identity.h"
#include <string.h>

namespace {

unsigned char AsciiLower(unsigned char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<unsigned char>(ch + ('a' - 'A')) : ch;
}

bool AsciiEqualIgnoreCase(const char* a, const char* b) {
    if (!a || !b) return false;
    for (unsigned i = 0u;; ++i) {
        const unsigned char ca = AsciiLower(static_cast<unsigned char>(a[i]));
        const unsigned char cb = AsciiLower(static_cast<unsigned char>(b[i]));
        if (ca != cb) return false;
        if (ca == '\0') return true;
    }
}

} // namespace

const char* const MatchRuntime::kComputerSlotFallbackRace = "eldar";

bool MatchRuntime::ComputerSlotRaceHasAiPersonality(const char* raceAlias) {
    if (!raceAlias || raceAlias[0] == '\0') return false;
    return !AsciiEqualIgnoreCase(raceAlias, "tau");
}

const char* MatchRuntime::ResolveComputerSlotRace(const char* sourceRaceAlias) {
    return ComputerSlotRaceHasAiPersonality(sourceRaceAlias)
        ? sourceRaceAlias
        : kComputerSlotFallbackRace;
}

MatchRuntime::MatchRuntime() : captured_(false), generation_(0u), snapshot_() { ResetIdentity(); }

MatchRuntime::SnapshotChange MatchRuntime::Classify(const LssSessionStateV1& state) const {
    if (!captured_) return First;
    if (state.generation != generation_) return DifferentGeneration;
    return memcmp(&state, &snapshot_, sizeof(state)) == 0 ? Unchanged : Drift;
}

void MatchRuntime::Capture(const LssSessionStateV1& state) {
    snapshot_ = state;
    generation_ = state.generation;
    captured_ = true;
}

bool MatchRuntime::Matches(const LssSessionStateV1& state) const {
    return captured_ && memcmp(&state, &snapshot_, sizeof(state)) == 0;
}

void MatchRuntime::ResetIdentity() {
    ids_[0] = kUnset; ids_[1] = kUnset;
    seed_ = 0u; seedRead_ = false;
    roster_ = 0u; rosterRead_ = false;
}

unsigned MatchRuntime::Mix(unsigned seed, unsigned slotAddress) {
    unsigned h = seed ^ (slotAddress * 2654435761u) ^ 0x9E3779B9u;
    h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return h;
}

unsigned MatchRuntime::Draw(unsigned seed, unsigned slotAddress, unsigned count) {
    if (count == 0u) return 0u;
    return Mix(seed, slotAddress) % count;
}

unsigned MatchRuntime::DrawExcluding(unsigned seed, unsigned slotAddress, unsigned count, unsigned taken) {
    if (count == 0u) return 0u;
    if (taken == kUnset || taken >= count || count < 2u)
        return Draw(seed, slotAddress, count);
    const unsigned idx = Mix(seed, slotAddress) % (count - 1u);
    return (idx >= taken) ? (idx + 1u) : idx;
}

unsigned MatchRuntime::TakenByOther(unsigned row, unsigned configuredOther) const {
    const unsigned other = row == 0u ? 1u : 0u;
    return ids_[other] != kUnset ? ids_[other] : configuredOther;
}

MatchRuntime::Selection MatchRuntime::Select(unsigned row, unsigned configured, bool declaredRandom,
                                             bool automatic, unsigned slotAddress, unsigned taken) const {
    Selection result = { configured, Explicit };
    if (ids_[row] != kUnset) {
        result.hero = ids_[row]; result.source = Reused;
    } else if (declaredRandom) {
        result.source = Random;
        if (captured_ && (snapshot_.validity & LSS_SNAPSHOT_RANDOM_HERO_ACCESS_KNOWN)) {
            static_assert((1u << lss::kHeroCount) - 1u == LSS_RANDOM_HERO_ACCESS_MASK,
                          "standalone random hero mask must cover the catalogue");
            const unsigned allowed = LssRandomHeroAccessMaskV1(&snapshot_);
            unsigned candidates[lss::kHeroCount];
            unsigned count = 0u;
            for (unsigned hero = 0u; hero < roster_ && hero < lss::kHeroCount; ++hero) {
                if ((allowed & (1u << hero)) && (hero != taken || allowed == (1u << hero)))
                    candidates[count++] = hero;
            }
            result.hero = count ? candidates[Draw(seed_, slotAddress, count)] : kUnset;
        } else {
            result.hero = DrawExcluding(seed_, slotAddress, roster_, taken);
        }
    } else if (automatic) {
        result.hero = Draw(seed_, slotAddress, roster_); result.source = Auto;
    }
    return result;
}
