#pragma once

namespace lss::ui {

class HeroSelectionRosterIdentity;

struct LssHeroRosterPorts {
    HeroSelectionRosterIdentity& roster;
    unsigned& captureCalls;
    unsigned& captureRows;
    const char*& joinRefusal;
};

const LssHeroRosterPorts& LssHeroRosterBinding();

int FindLssAuthoredHero(const char* blueprint);
const char* LssAuthoredHeroBlueprint(unsigned canonicalHero);
const char* FindLssAuthoredNextWargear(const char* blueprint, unsigned level);
unsigned LssAuthoredMaximumLevel();

// Shared monotonic owner sequence for host and companion hero-editor sessions.
unsigned NextLssHeroEditorOwner();

// Synchronizes the standalone roster from CopyNativeHeroRoster on the UI thread.
bool SyncLssHeroRosterFromNative(unsigned generation);
bool ReadLssPlayableRandomHeroes(unsigned form, unsigned* mask);
bool LssHeroRosterJoined(unsigned generation);
bool LssHeroExpectedOrderMatches(unsigned generation);
int LssHeroCanonicalForNativeIndex(unsigned nativeIndex, unsigned generation);
bool LssHeroPbgForCanonical(unsigned hero, unsigned* pbgOut, const char** why = nullptr);

bool FindLssNativeHeroPanel(unsigned parent, unsigned* panelOut);
bool HideLssNativeHeroPanel(unsigned panel);

} // namespace lss::ui
