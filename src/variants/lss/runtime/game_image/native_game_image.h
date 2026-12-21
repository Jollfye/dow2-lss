#pragma once

#include "native_runtime_access.h"
#include "../../../../bootstrap/verification/supported_game.h"

namespace lss::ui {

// Executable identity for the standalone Retribution profile.
inline constexpr unsigned kImageBase     = 0x00400000u;
inline constexpr unsigned kTimeDateStamp = 0x57080767u;
inline constexpr unsigned kSizeOfImage   = 0x01375000u;
inline constexpr unsigned kMachine       = 0x014Cu;
inline constexpr char kExeSha256[] = LSS_SUPPORTED_GAME_SHA256;

extern bool g_gameImage;
extern unsigned g_base;
extern char g_seenSha256[kSha256HexLen + 1u];
extern const char* g_shaSrc;
extern bool g_testEngine;

bool VerifyNativeGameImageLayout();
bool VerifyNativeGameImageSha256();
bool NativeInstalledGameImageMatches();

}  // namespace lss::ui
