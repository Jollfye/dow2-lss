#pragma once

#include <windows.h>

struct LssSessionStateV1;

extern "C" unsigned __fastcall LssDebriefActivateBridge(void* self, void* edx);


namespace lss::ui {

inline constexpr unsigned kDebriefActivateSlotVa = 0x0110D534u;
inline constexpr unsigned char kDebriefActivateBytes[4] = { 0x40, 0xA6, 0xAD, 0x00 };

// The standalone runtime supplies the verified image, write helpers and lobby lifecycle.
struct NativeLocalDebriefPorts {
    const unsigned& imageBase;
    unsigned preferredImageBase;
    bool (*windowMatches)(unsigned address, const unsigned char* expected, unsigned length);
    bool (*bytesMatch)(unsigned address, const unsigned char* expected, unsigned length);
    bool (*writeCode)(void* address, const void* bytes, unsigned length);
    bool (*readSession)(LssSessionStateV1*);
    bool (*isCompleteFrozen)(const LssSessionStateV1*);
    bool (*onEngineThread)();
    void (*afterNative)(unsigned receiver, bool receiverPinned, bool engineThread, bool originalPresent);
    void (*onUninstall)();
    void (*log)(const char* format, ...);
};

const NativeLocalDebriefPorts& NativeDebriefBindings();
bool BeginOpenDebriefParty(const LssSessionStateV1& session, unsigned originalAiSlot);
void BindOpenDebriefHero(unsigned generation, unsigned worldSlot, unsigned playerId, unsigned hero);
void CaptureOpenDebriefStatistics(unsigned generation);
void ClearOpenDebriefParty();
bool NativeDebriefPinsOk();
bool InstallNativeDebrief();
void RestoreNativeDebrief();

}  // namespace lss::ui
