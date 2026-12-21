#ifndef LSS_COMPANION_LOBBY_LOADOUT_PRESENTATION_H
#define LSS_COMPANION_LOBBY_LOADOUT_PRESENTATION_H

#include "../../core/session/session_state.h"

namespace lss::ui {

// All ports are synchronous borrows for one read or hover; the owner retains none.
struct CompanionLobbyLoadoutReadPorts {
    void* context;
    bool (*installedOnEngineThread)(void*);
    bool (*readableOrdinals)(void*, const unsigned*, unsigned);
    bool (*writableCells)(void*, unsigned*, unsigned);
    bool (*snapshot)(void*, LssSessionStateV1*);
};

struct CompanionLobbyLoadoutHoverPorts {
    void* context;
    bool (*readNativeCell)(void*, unsigned, unsigned, unsigned*);
    bool (*snapshot)(void*, LssSessionStateV1*);
    bool (*admitNativeOwner)(void*, unsigned, const char**);
    int (*readCells)(void*, unsigned, unsigned, unsigned, const unsigned*, unsigned, unsigned*);
    bool (*lookupNativeItem)(void*, unsigned, unsigned*, const char**);
};

struct CompanionLobbyHoverResult {
    unsigned original;
    unsigned resolved;
    unsigned ordinal;
    unsigned generation;
    const char* refusal;
};

// Copied presentation metadata only: no profile, session or engine-item ownership.
struct AiCustomGearCellPresentation {
    bool valid;
    unsigned generation;
    unsigned hero;
    LssSessionSlotV1 tuple;
    unsigned cells[7];
};

class CompanionLobbyLoadoutPresentation {
public:
    constexpr CompanionLobbyLoadoutPresentation() : cells_{} {}
    void Retire();
    void Capture(unsigned slot, unsigned hero, const LssSessionSlotV1* tuple,
                 const unsigned* cells);
    void PromoteSlot(unsigned fromSlot, unsigned toSlot);
    void Bind(const LssSessionStateV1* next);
    int Read(unsigned slot1, unsigned generation, unsigned hero, const unsigned* ordinals,
             unsigned count, unsigned* outCells, const CompanionLobbyLoadoutReadPorts& ports,
             const char** refusal) const;
    CompanionLobbyHoverResult ResolveHover(unsigned panel, unsigned flatCell,
                 const CompanionLobbyLoadoutHoverPorts& ports,
                 unsigned row2SlotOverride = 0xFFFFFFFFu) const;

private:
    CompanionLobbyLoadoutPresentation(const CompanionLobbyLoadoutPresentation&) = delete;
    CompanionLobbyLoadoutPresentation& operator=(const CompanionLobbyLoadoutPresentation&) = delete;
    friend struct CompanionLobbyLoadoutPresentationTestAccess;
    AiCustomGearCellPresentation cells_[2];
};

bool NativeLobbyWargearOrdinalForCell(unsigned hero, const unsigned* ordinals,
                                     unsigned count, const unsigned* cells,
                                     unsigned cell, unsigned* ordinalOut);
int CompanionLobbyHeroIndex(const char* token);

}  // namespace lss::ui
#endif
