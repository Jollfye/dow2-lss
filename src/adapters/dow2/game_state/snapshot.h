// Defensive read-only snapshot of a live GameInfo.

#ifndef LSS_GAME_STATE_SNAPSHOT_H
#define LSS_GAME_STATE_SNAPSHOT_H

namespace lss::game_state {

typedef unsigned int u32;

struct SlotInfo {
    u32           playerType;
    u32           userIdLo;      // Slot + 0x60
    u32           userIdHi;      // Slot + 0x64
    u32           team;
    unsigned char isReady;
};

struct GiSnapshot {
    bool          ok;            // all requested fields were read
    bool          slotsOk;       // the slot walk completed
    const char*   error;         // non-null when !ok or !slotsOk
    u32           flags;         // GameInfo + 0x000 (game-type / flags dword)
    u32           seed;          // GameInfo + 0xD78
    u32           unidentified118; // GameInfo + 0x118, semantics NOT established
    u32           slotArray;     // GameInfo + 0x810
    u32           slotCount;     // GameInfo + 0x814 (m)
    u32           autoTeams;     // byte
    u32           ffa;           // byte
    u32           teamsByRace;   // byte
    u32           teamCount;     // dword
    unsigned      slotsRead;     // number of SlotInfo entries filled
    SlotInfo      slots[64];
};

// Reads the GameInfo at `gi`. Never writes, never throws, never faults: every
// access is validated first and a failure is reported through `error` instead.
void TakeSnapshot(u32 gi, GiSnapshot* out);

} // namespace lss::game_state

#endif // LSS_GAME_STATE_SNAPSHOT_H
