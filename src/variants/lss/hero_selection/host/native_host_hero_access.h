#pragma once

#include "host_native_editor.h"

namespace lss::ui {

class HeroSelectionRosterIdentity;

struct NativeHostHeroAccessPorts {
    const HostNativeEditor& editor;
    const HeroSelectionRosterIdentity& roster;
    unsigned inventoryRoot;
    bool (*gameReady)();
    unsigned (*engineThread)();
    bool (*identityMatches)(const HostNativeEditorIdentity&);
    bool (*companionIngressBusy)();
    bool (*draftMatches)();
    bool (*lobbyReady)(unsigned parent);
    bool (*lobbyModeMatches)(const HostNativeEditorIdentity&);
    bool (*heroPanelMatches)(const HostNativeEditorIdentity&);
    bool (*rosterJoined)(unsigned generation);
    int (*canonicalForIndex)(unsigned nativeIndex, unsigned generation);
    bool (*currentHeroMatches)(const HostNativeEditorIdentity&);
};

const NativeHostHeroAccessPorts& HostHeroAccessPorts();

bool NativeHostPortProve(void* context, const HostNativeEditorIdentity& identity,
                         HostNativeEditorPhase phase, const char** reason);

}  // namespace lss::ui
