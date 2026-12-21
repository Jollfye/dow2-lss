#pragma once

#include "../game_image/native_runtime_access.h"

namespace lss::ui {

// 3. startup interface defaults
// ---------------------------------------------------------------------------
inline constexpr unsigned kSlotDiagDefault = 0u;
inline constexpr unsigned kNativeAiHeroStageDefault = 0u;
inline constexpr unsigned    kEnableDefault   = 0u;      // COMPILED DEFAULT: OFF
inline constexpr unsigned    kModeDefault     = 0u;      // OPEN
inline constexpr unsigned    kIndexDefault    = 1u;      // the asset registers the mode box second
// When persistence is disabled, do not resolve the store or read the getter.
inline constexpr unsigned    kPersistDefault  = 0u;


extern unsigned g_refusals;
extern unsigned g_reverts;
extern unsigned g_enable;
extern unsigned g_index;
extern unsigned g_persist;
extern unsigned g_slotDiag;
extern unsigned g_nativeAiHeroStage;
extern const char* g_enableSrc;
extern const char* g_indexSrc;
extern const char* g_persistSrc;
extern const char* g_slotDiagSrc;
extern const char* g_nativeAiHeroStageSrc;
extern const char* g_refuseReason;
extern bool g_unifiedContextValid;
extern bool g_unifiedPatchAttempted;
extern const char* const kGuardNames[kGuardCount];
extern bool g_guardLogged[kGuardCount];
extern unsigned g_guardCounts[kGuardCount];

void ReadConfig();
bool Install();
void Uninstall();

void AdoptStartupSettings();

}  // namespace lss::ui
