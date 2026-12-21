#pragma once

#include <windows.h>

#include "../../../../core/session/profiles/companion_level_settings.h"

namespace lss::ui {

class LobbyModeSelection;
class CompanionSlotControls;
class HeroSelectionRosterIdentity;
class EditorDraftOwner;
struct NativeAiHeroEquipmentRecord;

struct NativeCompanionLobbyLevelPorts {
    const LobbyModeSelection& lobbyMode;
    const CompanionSlotControls& companionSlots;
    const HeroSelectionRosterIdentity& roster;
    const EditorDraftOwner& draft;
    const NativeAiHeroEquipmentRecord& equipment;
    const DWORD& engineThread;
    unsigned inventoryRoot;

    bool (*ingressHeld)();
    bool (*pinsOk)();
    bool (*normalizationOwnsCallbacks)();
    bool (*stockWargearIdle)();
    bool (*aiModeSelected)(unsigned form);
    unsigned (*getSelectionAt)(unsigned form, unsigned controlIndex);
    int (*selectLevel)(unsigned form, unsigned slot, unsigned level);
    bool (*currentHero)(unsigned hero, unsigned* pbg, const char** reason);
    bool (*defaultInventoryContext)();
    bool (*findHeroPanel)(unsigned parent, unsigned* panel);
    unsigned (*resolveInventoryForm)();
    bool (*inventoryFormReadable)(unsigned form);

    decltype(CompanionLevelSettingsPorts::copy) copySettings;
    decltype(CompanionLevelSettingsPorts::commit) commitSettings;
    decltype(CompanionLevelSettingsPorts::gear) gearValid;
    void (*log)(const char* format, ...);
};

bool NativeLobbyLevelNormalizationActive();
bool ApplyNativeCustomLobbyLevel(const NativeCompanionLobbyLevelPorts& native,
                                 unsigned form, unsigned slot, unsigned selected, bool persist);

bool SyncNativeAiCommittedLevelToLobby(unsigned parent, unsigned slot,
                                      unsigned generation, unsigned hero);

} // namespace lss::ui
