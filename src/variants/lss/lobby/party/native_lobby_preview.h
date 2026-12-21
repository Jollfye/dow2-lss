#pragma once

#include <windows.h>

struct LssSessionStateV1;

namespace lss::ui {

class CompanionKindPersistence;
class CompanionSlotControls;
class EditorDraftOwner;
class LobbyModeSelection;
class SessionCoordinator;

struct NativeLobbyPreviewPorts {
    SessionCoordinator& session;
    LobbyModeSelection& lobbyMode;
    const CompanionSlotControls& companionSlots;
    CompanionKindPersistence& kindPreferences;
    const EditorDraftOwner& companionDraft;

    const unsigned& imageBase;
    const DWORD& engineThread;
    const bool& testEngine;
    bool& inHandler;
    const bool& startInHandler;
    bool& entryRefreshActive;
    DWORD& lastPoll;
    const unsigned& turns;
    const unsigned& picks;
    const unsigned& lastRead;
    const unsigned& persist;
    const unsigned& slotDiagnostics;
    const char*& modeSource;

    bool (*hostOwnsSession)();
    void (*log)(const char* format, ...);
};

struct NativeLobbyHeroClickPorts {
    const unsigned& companionStage;
    const bool& stockBackHold;
    volatile LONG& eventCount;
    unsigned preferredImageBase, receiverVtableEntry;
    LONG logCap;
    bool (*hostTransitionActive)();
    bool (*inputEnabled)();
};

const NativeLobbyPreviewPorts& NativeLobbyPreviewBindings();
const NativeLobbyHeroClickPorts& NativeLobbyHeroClickBindings();
unsigned __attribute__((force_align_arg_pointer)) __cdecl NativeHeroClickRoute(unsigned panel,
                                                                         const char* rowPayload,
                                                                         unsigned* saved = nullptr);
unsigned AiLobbyRowClickDisposition(unsigned form, unsigned slot, bool context,
                                    const LssSessionStateV1* state, bool snapshotValid);
void RefreshEditableSession(bool force = false);
bool CanEditLssCompanionSeat(unsigned slot, const LssSessionStateV1& session);
bool PrepareNativeAiHeroEntry(unsigned form, unsigned slot,
                              const LssSessionStateV1* previous, LssSessionStateV1* accepted);

} // namespace lss::ui
