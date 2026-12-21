#include "snapshot.h"
#include "build_profile.h"
#include "safe_mem.h"

namespace lss::game_state {

void TakeSnapshot(u32 gi, GiSnapshot* out) {
    out->ok = false;
    out->slotsOk = false;
    out->error = 0;
    out->flags = 0;
    out->seed = 0;
    out->unidentified118 = 0;
    out->slotArray = 0;
    out->slotCount = 0;
    out->autoTeams = 0;
    out->ffa = 0;
    out->teamsByRace = 0;
    out->teamCount = 0;
    out->slotsRead = 0;

    if (gi == 0) { out->error = "null_gameinfo"; return; }

    unsigned char b = 0;
    if (!ReadU32(gi + kGi_Flags, &out->flags)) { out->error = "unreadable_flags"; return; }
    if (!ReadU32(gi + kGi_Seed, &out->seed)) { out->error = "unreadable_seed"; return; }
    if (!ReadU32(gi + kGi_Unidentified118, &out->unidentified118)) {
        out->error = "unreadable_118"; return;
    }
    if (!ReadU32(gi + kGi_SlotArray, &out->slotArray)) { out->error = "unreadable_slotArray"; return; }
    if (!ReadU32(gi + kGi_SlotCount, &out->slotCount)) { out->error = "unreadable_slotCount"; return; }
    if (!ReadU8(gi + kGi_AutoTeams, &b)) { out->error = "unreadable_autoTeams"; return; }
    out->autoTeams = b;
    if (!ReadU8(gi + kGi_Ffa, &b)) { out->error = "unreadable_ffa"; return; }
    out->ffa = b;
    if (!ReadU8(gi + kGi_TeamsByRace, &b)) { out->error = "unreadable_teamsByRace"; return; }
    out->teamsByRace = b;
    if (!ReadU32(gi + kGi_TeamCount, &out->teamCount)) { out->error = "unreadable_teamCount"; return; }

    out->ok = true;

    // Sanity-bound m before walking memory. A malformed value is reported, not
    // used to read far outside the object.
    if (out->slotCount == 0) { out->error = "slot_count_zero"; return; }
    if (out->slotCount > kMaxSlotsToWalk) { out->error = "slot_count_out_of_range"; return; }
    if (out->slotArray == 0) { out->error = "null_slot_array"; return; }

    // The whole slot array must be readable before any slot is touched.
    if (!IsReadableRange(out->slotArray, (unsigned)(out->slotCount * kSlotStride))) {
        out->error = "slot_array_unreadable";
        return;
    }

    for (u32 i = 0; i < out->slotCount; ++i) {
        u32 base = out->slotArray + i * kSlotStride;
        SlotInfo* s = &out->slots[i];
        unsigned char r = 0;
        if (!ReadU32(base + kSlot_PlayerType, &s->playerType) ||
            !ReadU32(base + kSlot_UserId, &s->userIdLo) ||
            !ReadU32(base + kSlot_UserId + 4, &s->userIdHi) ||
            !ReadU32(base + kSlot_Team, &s->team) ||
            !ReadU8(base + kSlot_IsReady, &r)) {
            out->error = "slot_read_failed";
            return;
        }
        s->isReady = r;
        out->slotsRead = i + 1;
    }
    out->slotsOk = true;
}

} // namespace lss::game_state
