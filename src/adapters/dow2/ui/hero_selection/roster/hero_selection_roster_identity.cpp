#include "hero_selection_roster_identity.h"

#include <windows.h>
#include <limits.h>
#include <string.h>

namespace lss::ui {
namespace {

static_assert(kHeroSelectionRosterCount < sizeof(unsigned) * CHAR_BIT, "hero roster mask has insufficient bits");
constexpr unsigned kCompleteRosterMask = (1u << kHeroSelectionRosterCount) - 1u;

}  // namespace

const char* HeroSelectionRosterIdentity::Token(unsigned canonical) {
    return lss::HeroBlueprint(canonical);
}

int HeroSelectionRosterIdentity::CanonicalFromToken(const char* token) {
    if (!token) return -1;
    for (unsigned i = 0u; i < kHeroSelectionRosterCount; ++i) {
        const char* expected = Token(i);
        if (expected && lstrcmpA(token, expected) == 0) return (int)i;
    }
    return -1;
}

void HeroSelectionRosterIdentity::BeginEditorCapture() {
    ResetNativeIndices();
    memset(pbgs_, 0, sizeof(pbgs_));
    pbgGeneration_ = 0u;
    mask_ = 0u;
    conflict_ = false;
    generation_ = 0u;
    expectedOrder_ = false;
}

bool HeroSelectionRosterIdentity::RecordTokenIndex(const char* token, unsigned nativeIndex) {
    const int canonical = CanonicalFromToken(token);
    if (canonical < 0 || nativeIndex >= kHeroSelectionRosterCount || conflict_) return false;
    const unsigned bit = 1u << (unsigned)canonical;
    if (mask_ & bit) {
        conflict_ = true; // A duplicate row is ambiguous even if its index matches.
        return false;
    }
    for (unsigned i = 0u; i < kHeroSelectionRosterCount; ++i) {
        if ((mask_ & (1u << i)) && indices_[i] == nativeIndex) {
            conflict_ = true;
            return false;
        }
    }
    indices_[canonical] = nativeIndex;
    mask_ |= bit;
    return true;
}

bool HeroSelectionRosterIdentity::JoinCopiedRows(const HeroSelectionRosterPorts& ports,
                                                 unsigned generation,
                                                 HeroSelectionJoinResult* result) {
    memset(result, 0, sizeof(*result));
    const char* firstFailure = ReadHeroSelectionRosterRows(
        ports, kHeroSelectionRosterCount, result->rows, kHeroSelectionRosterCount, CanonicalFromToken);
    if (firstFailure) {
        result->outcome = HeroSelectionJoinOutcome::RowRefused;
        result->refusal = firstFailure;
        return false;
    }

    ResetNativeIndices();
    mask_ = 0u;
    conflict_ = false;
    for (unsigned i = 0u; i < kHeroSelectionRosterCount; ++i) {
        if (!RecordTokenIndex(result->rows[i].copied.filename, i)) {
            conflict_ = true;
            break;
        }
    }
    if (conflict_ || mask_ != kCompleteRosterMask) {
        result->outcome = HeroSelectionJoinOutcome::IndexConflict;
        result->refusal = "native_roster_join_conflict";
        mask_ = 0u;
        return false;
    }

    memset(pbgs_, 0, sizeof(pbgs_));
    for (unsigned i = 0u; i < kHeroSelectionRosterCount; ++i) {
        const int canonical = result->rows[i].canonical;
        const auto* row = FindNativeHeroSelectionRow(result->rows, kHeroSelectionRosterCount, i);
        if (canonical < 0 || canonical >= (int)kHeroSelectionRosterCount || !row) {
            result->outcome = HeroSelectionJoinOutcome::PbgInvalid;
            result->refusal = "native_roster_pbg_join_invalid";
            mask_ = 0u;
            return false;
        }
        pbgs_[canonical] = row->pbg;
    }
    generation_ = generation;
    pbgGeneration_ = generation;
    captureThread_ = ports.captureThread(ports.context);
    expectedOrder_ = true;
    for (unsigned canonical = 0u; canonical < kHeroSelectionRosterCount; ++canonical)
        if (indices_[canonical] != canonical) expectedOrder_ = false;
    result->outcome = HeroSelectionJoinOutcome::Joined;
    result->refusal = "none";
    return true;
}

bool HeroSelectionRosterIdentity::Ready(unsigned generation) const {
    return !conflict_ && mask_ == kCompleteRosterMask && generation_ == generation;
}

bool HeroSelectionRosterIdentity::ExpectedOrder(unsigned generation) const {
    if (!Ready(generation) || !expectedOrder_) return false;
    for (unsigned canonical = 0u; canonical < kHeroSelectionRosterCount; ++canonical)
        if (indices_[canonical] != canonical) return false;
    return true;
}

int HeroSelectionRosterIdentity::CanonicalForNativeIndex(unsigned nativeIndex,
                                                          unsigned generation) const {
    if (nativeIndex >= kHeroSelectionRosterCount || !Ready(generation)) return -1;
    for (unsigned i = 0u; i < kHeroSelectionRosterCount; ++i)
        if (indices_[i] == nativeIndex) return (int)i;
    return -1;
}

}  // namespace lss::ui
