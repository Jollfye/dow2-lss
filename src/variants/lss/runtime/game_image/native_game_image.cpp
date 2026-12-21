#include "native_game_image.h"

#include "../../../../adapters/dow2/runtime/game_image/verified_game_image.h"

namespace lss::ui {

extern unsigned g_enable;

bool g_gameImage = false;
unsigned g_base = kImageBase;
char g_seenSha256[kSha256HexLen + 1u];
const char* g_shaSrc = "unset";
bool g_testEngine = false;

// Verify the actual module before installing native UI hooks.
bool VerifyNativeGameImageLayout() {
    if (g_testEngine) { g_base = kImageBase; return true; }
    HMODULE main = GetModuleHandleA(0);
    if (!main) return false;
    const unsigned char* p = (const unsigned char*)main;
    if (!ReadableRange((unsigned)p, 0x40)) return false;
    if (p[0] != 'M' || p[1] != 'Z') return false;
    const unsigned peOff = *(const unsigned*)(p + 0x3C);
    if (!ReadableRange((unsigned)p + peOff, 0x60)) return false;
    const unsigned char* pe = p + peOff;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;
    if (*(const unsigned short*)(pe + 4) != kMachine) return false;
    if (*(const unsigned*)(pe + 8) != kTimeDateStamp) return false;
    if (*(const unsigned*)(pe + 0x50) != kSizeOfImage) return false;
    if (*(const unsigned*)(pe + 0x34) != kImageBase) return false;
    g_base = kImageBase;
    return true;
}

bool VerifyNativeGameImageSha256() {
    if (g_testEngine) {
        lstrcpynA(g_seenSha256, kExeSha256, sizeof(g_seenSha256));
        g_shaSrc = "selftest_seam";
        return true;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::VerifiedGameImage proof = {};
    if (!lss::runtime::GetVerifiedGameImage(&proof) || proof.image_base != g_base) {
        g_shaSrc = "verified_game_image_unavailable";
        return false;
    }
    lstrcpynA(g_seenSha256, proof.sha256, sizeof(g_seenSha256));
    const bool ok = (lstrcmpiA(g_seenSha256, kExeSha256) == 0);
    g_shaSrc = ok ? "verified_game_image_matches" : "verified_game_image_differs";
    return ok;
#else
    char path[MAX_PATH];
    path[0] = '\0';
    if (!GetModuleFileNameA(0, path, sizeof(path))) { g_shaSrc = "no_module_path"; return false; }
    if (!Sha256FileHex(path, g_seenSha256, sizeof(g_seenSha256))) {
        g_shaSrc = "file_unreadable_or_provider";
        return false;
    }
    const bool ok = (lstrcmpiA(g_seenSha256, kExeSha256) == 0);
    g_shaSrc = ok ? "file_sha256_matches" : "file_sha256_differs";
    return ok;
#endif
}

unsigned NativeRuntimeVa(unsigned preferredVa) {
    if (g_base < kImageBase) return 0u;
    return preferredVa + (g_base - kImageBase);
}

bool NativeInstalledGameImageMatches() {
    const unsigned loadedBase = (unsigned)(ULONG_PTR)GetModuleHandleA(0);
    return g_installed && g_gameImage && g_base == kImageBase &&
        loadedBase == g_base && lstrcmpiA(g_seenSha256, kExeSha256) == 0;
}

bool NativeRuntimeImageVerified() {
    return g_enable == 1u && NativeInstalledGameImageMatches();
}

bool NativeRuntimeUsesSyntheticEngine() { return g_testEngine; }

}  // namespace lss::ui
