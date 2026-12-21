#pragma once

#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/session/session_state.h"

namespace lss { struct LastStandSettings; struct LastStandSettingsOrigins; }

namespace lss::ui {

class CompanionLobbyLoadoutPresentation;

struct NativeLobbyLoadoutRuntime {
    const unsigned& companionHeroStage;
    const unsigned& stubPage;
    unsigned partyPanelVtableVa;
    bool (*imageVerified)();
    bool (*stubPageReady)();
    bool (*installedOnEngineThread)();
    bool (*imageBaseSupported)();
};

const NativeLobbyLoadoutRuntime& NativeLobbyLoadoutBindings();

inline constexpr unsigned kNativeLobbyWargearHoverStubOffset = 0x80u;
inline constexpr unsigned kNativeLobbyWargearHoverStubLength = 65u;

bool NativeLobbyWargearHoverPinsOk();
bool InstallNativeLobbyWargearHover();
bool RestoreNativeLobbyWargearHover();
unsigned BuildNativeLobbyWargearHoverStub(unsigned char* out, unsigned stubVa,
                                        unsigned helperVa, unsigned resumeVa);

void CaptureAiCustomGearCells(unsigned slot, unsigned hero, const LssSessionSlotV1* tuple,
                              const unsigned* cells);
void PromoteAiCustomGearCells(unsigned fromSlot, unsigned toSlot);
void BindAiCustomGearCells(const LssSessionStateV1* next);
void RetireAiCustomGearCells();
int ReadAiCustomGearCells(unsigned slot1, unsigned generation, unsigned hero,
                          const unsigned* ordinals, unsigned count, unsigned* outCells);

LssSlotKindV1 UnifiedKindFromText(const char* kind);
const char* UnifiedKindText(LssSlotKindV1 kind);
bool FillSessionTupleForSettings(const char* const kinds[2], LssSessionStateV1* session,
                                const lss::LastStandSettings& settings,
                                const lss::LastStandSettingsOrigins& origins,
                                bool explicitLevels = false);
bool FillSessionTupleForSelectedKinds(const char* const kinds[2], LssSessionStateV1* session);
bool FillSessionTuple(unsigned mode, LssSessionStateV1* session);
StoredAiHeroProfileResult ReadSettingsHeroProfile(unsigned slot, unsigned hero, StoredAiHeroProfile* out);

extern CompanionLobbyLoadoutPresentation g_companionLobbyLoadout;

}  // namespace lss::ui
