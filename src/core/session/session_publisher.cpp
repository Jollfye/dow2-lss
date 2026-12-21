#include "session_publisher.h"
#include "../model/heroes/hero_identity.h"
#include "../model/rules/session_rules.h"
#include "../model/rules/last_stand_settings.h"
#include <string.h>

namespace lss::ui {

SessionPublisher::SessionPublisher(SessionPublicationPorts ports)
    : ports_(ports), session_{ LSS_SESSION_STATE_ABI_V1, sizeof(LssSessionStateV1), LSS_SESSION_EDITABLE,
                LSS_START_NONE, LSS_MODE_VANILLA, 0u, 0u, 0u, 0u,
                { { 0u, 0u, 0u, 0u, { 0 }, { 0 } },
                  { 0u, 0u, 0u, 0u, { 0 }, { 0 } } } },
      frozenAiPaint_{}, frozenRandomPaint_{}, frozenHostBank_{}, frozenHostPaint_{}, sequence_(0) {}

bool SessionPublisher::Snapshot(LssSessionStateV1* out) {
    if (!out) return false;
    for (unsigned attempt = 0; attempt < 8u; ++attempt) {
        const LONG before = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before & 1) continue;
        LssSessionStateV1 snapshot = session_;
        MemoryBarrier();
        const LONG after = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before == after && !(after & 1)) { *out = snapshot; return true; }
    }
    return false;
}

bool SessionPublisher::PublishFreshLobby(const LssSessionStateV1* next) {
    if (!next || next->phase != LSS_SESSION_EDITABLE || next->start_kind != LSS_START_NONE ||
        next->freeze_generation != 0u) return false;
    InterlockedIncrement(&sequence_);
    if (ports_.retireCustomGearCells) ports_.retireCustomGearCells();
    memset(frozenAiPaint_, 0, sizeof(frozenAiPaint_));
    memset(&frozenHostBank_, 0, sizeof(frozenHostBank_));
    frozenHostPaint_ = {};
    session_ = *next;
    MemoryBarrier();
    InterlockedIncrement(&sequence_);
    return true;
}

void SessionPublisher::PublishReady(const LssSessionStateV1& next) {
    InterlockedIncrement(&sequence_);
    if (ports_.bindCustomGearCells) ports_.bindCustomGearCells(&next);
    session_ = next;
    MemoryBarrier();
    InterlockedIncrement(&sequence_);
}

bool SessionPublisher::PublishPreview(LssSessionStateV1& preview) {
    if (ports_.recordAttempt) ports_.recordAttempt();
    if (memcmp(&preview, &session_, sizeof(preview)) == 0) {
        if (ports_.bindCustomGearCells) ports_.bindCustomGearCells(&preview);
        return false;
    }
    preview.generation = session_.generation + 1u;
    InterlockedIncrement(&sequence_);
    if (ports_.bindCustomGearCells) ports_.bindCustomGearCells(&preview);
    session_ = preview;
    MemoryBarrier();
    InterlockedIncrement(&sequence_);
    return true;
}

int SessionPublisher::ReadCustomPaint(unsigned worldSlot, LssFrozenAiPaintV1* out, unsigned outSize) {
    if (!out || outSize != sizeof(*out) || worldSlot < 2u || worldSlot > 3u) return 0;
    for (unsigned attempt = 0u; attempt < 8u; ++attempt) {
        const LONG before = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before & 1) continue;
        const LssSessionStateV1 session = session_;
        const LssFrozenAiPaintV1 paint = frozenAiPaint_[worldSlot - 2u];
        MemoryBarrier();
        const LONG after = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before != after || (after & 1)) continue;
        if (!LssSessionAllowsLocalWritesV1(&session) || session.global_mode != LSS_MODE_AI ||
            session.freeze_generation != session.generation ||
            paint.abi_version != LSS_FROZEN_AI_PAINT_ABI_V1 || paint.struct_size != sizeof(paint) ||
            paint.world_slot != worldSlot || paint.generation != session.generation ||
            paint.freeze_generation != session.freeze_generation ||
            paint.kind != session.slots[worldSlot - 2u].kind || paint.has_paint > 1u ||
            !LssArmyPainterPaletteValid(paint.palette) || (paint.palette.present && !paint.has_paint) ||
            memcmp(paint.hero, session.slots[worldSlot - 2u].hero, sizeof(paint.hero)) != 0 ||
            (paint.has_paint && (paint.kind != LSS_SLOT_AI_CUSTOM ||
                                !LssFrozenAiPaintKeySafeV1(paint.chapter_key)))) return 0;
        *out = paint;
        return 1;
    }
    return 0;
}

int SessionPublisher::ReadRandomPaint(unsigned worldSlot, unsigned hero, LssFrozenRandomPaintV1* out, unsigned size) {
    if (!out || size != sizeof(*out) || worldSlot < 2u || worldSlot > 3u || hero >= LSS_FROZEN_RANDOM_HERO_COUNT) return 0;
    for (unsigned attempt = 0u; attempt < 8u; ++attempt) {
        const LONG before = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before & 1) continue;
        const LssSessionStateV1 session = session_;
        const LssFrozenRandomPaintV1 paint = frozenRandomPaint_[worldSlot - 2u][hero];
        MemoryBarrier();
        const LONG after = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before != after || (after & 1)) continue;
        if (!LssSessionAllowsLocalWritesV1(&session) || session.global_mode != LSS_MODE_AI ||
            session.slots[worldSlot - 2u].kind != LSS_SLOT_AI_RANDOM ||
            session.freeze_generation != session.generation ||
            paint.abi_version != LSS_FROZEN_RANDOM_PAINT_ABI_V1 || paint.struct_size != sizeof(paint) ||
            paint.generation != session.generation || paint.freeze_generation != session.freeze_generation ||
            paint.world_slot != worldSlot || paint.hero_index != hero || paint.valid > 1u ||
            (paint.valid && !LssFrozenAiPaintKeySafeV1(paint.chapter_key))) return 0;
        *out = paint;
        return 1;
    }
    return 0;
}

int SessionPublisher::ReadHostProfileBank(LssFrozenHostProfileBankV1* out, unsigned size) {
    if (!out || size != sizeof(*out)) return 0;
    memset(out, 0, sizeof(*out));
    for (unsigned attempt = 0u; attempt < 8u; ++attempt) {
        const LONG before = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before & 1) continue;
        const LssSessionStateV1 session = session_;
        const LssFrozenHostProfileBankV1 bank = frozenHostBank_;
        MemoryBarrier();
        const LONG after = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before != after || (after & 1)) continue;
        if (!LssSessionAllowsLocalWritesV1(&session) || !LssProductSessionSnapshotShapeValidV1(&session))
            return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
        const LssFrozenHostProfileBankV1 noHost = {};
        if (memcmp(&bank, &noHost, sizeof(bank)) == 0) return LSS_FROZEN_HOST_QUERY_UNBOUND;
        if (bank.abi_version != LSS_FROZEN_HOST_BANK_ABI_V1 || bank.struct_size != sizeof(bank) ||
            bank.generation != session.generation || bank.freeze_generation != session.freeze_generation ||
            bank.global_mode != session.global_mode || LssFrozenHostBankModeIndexV1(bank.global_mode) < 0)
            return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
        for (unsigned m = 0u; m < 2u; ++m) {
            const unsigned mode = m == 0u ? LSS_MODE_SOLO : LSS_MODE_AI;
            for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
                const LssFrozenHostProfileEntryV1& entry = bank.profiles[m][h];
                const LssFrozenHostProfileV1& profile = entry.profile;
                if (entry.state > LSS_FROZEN_HOST_ENTRY_REFUSED ||
                    profile.abi_version != LSS_FROZEN_HOST_PROFILE_ABI_V1 ||
                    profile.struct_size != sizeof(profile) || profile.generation != bank.generation ||
                    profile.freeze_generation != bank.freeze_generation || profile.global_mode != mode ||
                    profile.configuration_revision != bank.configuration_revision || profile.hero_id != h ||
                    profile.target != LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
                if (entry.state == LSS_FROZEN_HOST_ENTRY_ABSENT &&
                    (entry.origin != lss::CONFIG_ORIGIN_ABSENT || profile.profile_present || profile.level ||
                     profile.gear_count || profile.has_cells)) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
                if (entry.state == LSS_FROZEN_HOST_ENTRY_VALID &&
                    (entry.origin != lss::CONFIG_ORIGIN_VALID || profile.profile_present != 1u ||
                     profile.level < 1u || profile.level > 20u ||
                     profile.gear_count > LSS_FROZEN_HOST_GEAR_MAX || profile.has_cells > 1u))
                    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
            }
        }
        *out = bank;
        return LSS_FROZEN_HOST_QUERY_AVAILABLE;
    }
    return 0;
}

bool SessionPublisher::ReadHostPaint(const LssSessionStateV1& expected, lss::LocalHostPaint* out) {
    if (!out) return false;
    *out = {};
    if (!LssSessionAllowsLocalWritesV1(&expected) || !lss::HasOfflineLastStandParty(expected) ||
        !LssProductSessionSnapshotShapeValidV1(&expected)) return false;
    for (unsigned attempt = 0u; attempt < 8u; ++attempt) {
        const LONG before = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before & 1) continue;
        const LssSessionStateV1 session = session_;
        const lss::LocalHostPaint paint = frozenHostPaint_;
        MemoryBarrier();
        const LONG after = InterlockedCompareExchange(&sequence_, 0, 0);
        if (before != after || (after & 1)) continue;
        if (memcmp(&session, &expected, sizeof(session)) != 0 || paint.hero_id >= lss::kHeroCount ||
            !LssFrozenAiPaintKeySafeV1(paint.chapter_key)) return false;
        *out = paint;
        return true;
    }
    return false;
}

void SessionPublisher::PublishFrozen(
    const LssSessionStateV1* next, const LssFrozenAiPaintV1* customPaint,
    const LssFrozenRandomPaintV1 randomPaint[2][LSS_FROZEN_RANDOM_HERO_COUNT],
    const LssFrozenHostProfileBankV1* host, const lss::LocalHostPaint& hostPaint) {
    if (ports_.recordAttempt) ports_.recordAttempt();
    InterlockedIncrement(&sequence_); // odd while the fixed-size PODs are copied
    memcpy(frozenAiPaint_, customPaint, sizeof(frozenAiPaint_));
    memcpy(frozenRandomPaint_, randomPaint, sizeof(frozenRandomPaint_));
    if (host) frozenHostBank_ = *host;
    else memset(&frozenHostBank_, 0, sizeof(frozenHostBank_));
    frozenHostPaint_ = hostPaint;
    if (next->start_kind == LSS_START_LOCAL && next->global_mode == LSS_MODE_AI) {
        if (ports_.bindCustomGearCells) ports_.bindCustomGearCells(next);
    } else if (ports_.retireCustomGearCells) {
        ports_.retireCustomGearCells();
    }
    session_ = *next;
    MemoryBarrier();
    InterlockedIncrement(&sequence_); // even once the committed snapshot is visible
}

}  // namespace lss::ui
