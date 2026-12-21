#pragma once

#include <windows.h>

struct LssSessionStateV1;
struct LssSessionSlotV1;
namespace lss::dow2 { struct NativeLocalizer; }

namespace lss::ui {

bool UnifiedUiInputEnabled();

struct NativeReadFailure;

inline constexpr unsigned kSha256HexLen = 64u;
inline constexpr unsigned kLogLineBytes = 2048u;
extern const unsigned char kJumpOp;

// These belong to the interface installation. Borrow a page only after verifying
// the current game image and the runtime's ownership.
extern bool g_installed;
extern unsigned g_stubVa;
extern void* g_stubMem;

struct NativeHookArena {
    unsigned address;
    unsigned char* page;
};
bool ReadNativeHookArena(NativeHookArena& arena);

bool Sha256FileHex(const char* path, char* out, unsigned capacity);
#if defined(LSS_UNIFIED_RUNTIME)
bool Sha256LoadedModule(HMODULE module, char* out, unsigned capacity);
#endif

// Common image checks and writes for the standalone runtime's native hooks.
unsigned NativeRuntimeVa(unsigned preferredVa);
DWORD NativeEngineThreadId();
unsigned FormVtableExpected();
bool NativeRuntimeImageVerified();
bool VerifiedStandaloneGameImage();
bool NativeRuntimeUsesSyntheticEngine();
bool ResolveNativeLocalizer(lss::dow2::NativeLocalizer* api, NativeReadFailure* failure = nullptr);
bool NativeEditorInputEnabled();
bool NativeEditorCleanupInProgress();
bool NativeEditorDeveloperProbesEnabled();
bool ReadSessionSnapshot(LssSessionStateV1* out);
bool ReadableRange(unsigned va, unsigned length);
bool ExecutableRange(unsigned va, unsigned length);
bool NativeUiOutputWritable(unsigned address, unsigned bytes, NativeReadFailure* failure = nullptr);
bool ReadNativeU32(unsigned va, unsigned* out);
bool CopyNativeFsCommandText(unsigned source, char* out, unsigned capacity);
bool WindowMatches(unsigned va, const unsigned char* expected, unsigned length);
bool WindowRead(unsigned va, unsigned char* out, unsigned length);
bool WindowStringEquals(unsigned va, const char* expected);
unsigned HexBytes(const unsigned char* bytes, unsigned length, char* out, unsigned capacity);

enum PinState { kPinForeign = 0, kPinEngine = 1, kPinTaken = 2, kPinJumpBad = 3 };
const char* PinStateName(unsigned state);
unsigned ClassifyPinnedWindow(unsigned va, unsigned length, const unsigned char* expected,
                              unsigned expectedLength, unsigned* targetOut);
bool BytesMatch(unsigned va, const unsigned char* expected, unsigned length);
bool WriteCode(void* address, const void* bytes, unsigned length);
bool BuildNativeAiStageDetour(unsigned char* out, unsigned stubVa, unsigned handlerVa,
                              const unsigned char* stolen, unsigned stolenLen,
                              unsigned resumeVa, bool consumesWhenNonzero,
                              bool replayBeforeHandler = false);
void BuildNativeSitePatch(unsigned char* patch, unsigned patchLen, unsigned siteVa, unsigned stubVa);

enum Guard {
    kGuardDisabled = 0, kGuardGameImage, kGuardImageSha256, kGuardLatchWindowBytes,
    kGuardLatchWindowTarget, kGuardWindowsOverlap, kGuardSiteBytes, kGuardResumeBytes,
    kGuardFormatLiteral, kGuardWrapperBytes, kGuardFormVtableSlot, kGuardSiteWritable,
    kGuardStubPage, kGuardStubReach, kGuardStubBuild, kGuardPatchTook,
    kGuardFrameNull, kGuardFrameUnreadable, kGuardFormNull, kGuardFormUnreadable,
    kGuardFormVtable, kGuardReentrant, kGuardTurnCap, kGuardWrapperUnset, kGuardModeIndex,
    kGuardModeOutOfRange, kGuardPopulateAl, kGuardDropdownMissing,
    // Dropdown read and profile write share the same guarded round trip.
    kGuardPickOutOfRange, kGuardPickNotAMode, kGuardPickBeforePopulate, kGuardPickFormNotPopulated,
    kGuardGetWrapperUnset,
    kGuardTickSiteBytes, kGuardTickResumeBytes, kGuardTickPrintfPin, kGuardTickFormatLiteral,
    kGuardTickStubPage, kGuardTickStubBuild, kGuardTickStubReach, kGuardTickSiteWritable,
    kGuardTickPatchTook,
    // HIT: the two conditions the tick must establish before it may read anything.
    kGuardTickNoForm, kGuardTickFormVtable,
    kGuardCount
};

void Refuse(Guard guard, const char* detail);
void LogToRuntime(const char* format, ...);
void CopySessionHeroForLog(const LssSessionSlotV1* slot, char out[33]);

// Synthetic verification uses borrowed windows in the install-time read path.
struct TestWindow { unsigned va; const unsigned char* bytes; unsigned len; };
inline constexpr unsigned kTestWindowMax = 32u;
extern TestWindow g_testWindows[kTestWindowMax];
extern unsigned g_testWindowCount;
void TestWindowReset();
bool TestWindowAdd(unsigned va, const unsigned char* bytes, unsigned length);

}  // namespace lss::ui
