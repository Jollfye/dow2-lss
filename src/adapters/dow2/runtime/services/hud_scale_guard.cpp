#include "hud_scale_guard.h"

#include "../game_image/native_memory_guard.h"

#include <windows.h>
#include <climits>
#include <cstring>

namespace lss::dow2 {
namespace {

constexpr unsigned kGameImageBase = 0x00400000u;
constexpr unsigned char kJmpShortOpcode = 0xEBu;

// DOW2.exe's HUD panel scale helper clamps scaling to <= 1.0f via `jbe +4`
// (`0x76 0x04`). Patching byte 0 to `jmp +4` (`0xEB 0x04`) allows clean scaling
// above 1.0x on >1200p displays.
const unsigned kHudScaleMaxClampAnchorVa = 0x00B7C1E9u;
const unsigned char kHudScaleMaxClampAnchorBytes[7] = {
    0xF3, 0x0F, 0x10, 0x00, 0x0F, 0x2F, 0xC2
};

const unsigned kHudScaleMaxClampVa = 0x00B7C1F0u;
const unsigned char kHudScaleMaxClampBytes[6] = {
    0x76, 0x04, 0x8D, 0x44, 0x24, 0x04
};

const unsigned kHudScaleMaxClampTailVa = 0x00B7C1F6u;
const unsigned char kHudScaleMaxClampTailBytes[10] = {
    0xF3, 0x0F, 0x10, 0x00, 0x83, 0xC4, 0x08, 0xC2, 0x08, 0x00
};

volatile LONG g_guardState = 0L; // 0 = uninstalled, 1 = transitioning, 2 = installed
unsigned g_patchedSiteVa = 0u;

bool AcquireGuardTransition(LONG expectedState) {
    for (;;) {
        const LONG previous = InterlockedCompareExchange(&g_guardState, 1L, expectedState);
        if (previous == expectedState) return true;
        if (previous != 1L) return false;
        SwitchToThread();
    }
}

bool RebaseGameVa(unsigned imageBase, unsigned staticVa, unsigned* outVa) {
    if (!outVa || !imageBase || staticVa < kGameImageBase) return false;
    const unsigned rva = staticVa - kGameImageBase;
    if (rva > UINT_MAX - imageBase) return false;
    *outVa = imageBase + rva;
    return true;
}

template <size_t N>
bool SiteBytesMatch(unsigned va, unsigned imageBase, const unsigned char (&expected)[N]) {
    return native_memory::PageExecutableInImage(va, imageBase) &&
        native_memory::PageCovers(va, static_cast<unsigned>(N)) &&
        std::memcmp(reinterpret_cast<const void*>(va), expected, N) == 0;
}

bool WriteAtomicPatchWord(unsigned siteVa, const unsigned char (&expectedBytes)[4],
                          const unsigned char (&newBytes)[4]) {
    if ((siteVa & 3u) != 0u) return false;

    LONG expectedWord = 0;
    LONG newWord = 0;
    std::memcpy(&expectedWord, expectedBytes, sizeof(expectedWord));
    std::memcpy(&newWord, newBytes, sizeof(newWord));

    void* const patchTarget = reinterpret_cast<void*>(siteVa);
    DWORD oldProtect = 0u;
    if (!VirtualProtect(patchTarget, sizeof(expectedBytes), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        return false;
    }

    const LONG previous = InterlockedCompareExchange(
        reinterpret_cast<volatile LONG*>(siteVa), newWord, expectedWord);
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), patchTarget, sizeof(expectedBytes));
    DWORD ignoredProtect = 0u;
    (void)VirtualProtect(patchTarget, sizeof(expectedBytes), oldProtect, &ignoredProtect);

    return previous == expectedWord && flushed != FALSE;
}

} // namespace

bool InstallHudScaleGuard(unsigned imageBase) {
    if (InterlockedCompareExchange(&g_guardState, 0L, 0L) == 2L) return true;
    if (!AcquireGuardTransition(0L)) {
        return InterlockedCompareExchange(&g_guardState, 0L, 0L) == 2L;
    }

    unsigned anchorVa = 0u;
    unsigned siteVa = 0u;
    unsigned tailVa = 0u;
    if (!RebaseGameVa(imageBase, kHudScaleMaxClampAnchorVa, &anchorVa) ||
        !RebaseGameVa(imageBase, kHudScaleMaxClampVa, &siteVa) ||
        !RebaseGameVa(imageBase, kHudScaleMaxClampTailVa, &tailVa)) {
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }

    if (!SiteBytesMatch(anchorVa, imageBase, kHudScaleMaxClampAnchorBytes) ||
        !SiteBytesMatch(tailVa, imageBase, kHudScaleMaxClampTailBytes)) {
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }

    const unsigned char patchedSite[6] = {
        kJmpShortOpcode,
        kHudScaleMaxClampBytes[1],
        kHudScaleMaxClampBytes[2],
        kHudScaleMaxClampBytes[3],
        kHudScaleMaxClampBytes[4],
        kHudScaleMaxClampBytes[5]
    };
    if (SiteBytesMatch(siteVa, imageBase, patchedSite)) {
        InterlockedExchange(&g_guardState, 0L);
        return true;
    }
    if (!SiteBytesMatch(siteVa, imageBase, kHudScaleMaxClampBytes)) {
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }

    const unsigned char originalWord[4] = {
        kHudScaleMaxClampBytes[0],
        kHudScaleMaxClampBytes[1],
        kHudScaleMaxClampBytes[2],
        kHudScaleMaxClampBytes[3]
    };
    const unsigned char patchedWord[4] = {
        patchedSite[0],
        patchedSite[1],
        patchedSite[2],
        patchedSite[3]
    };
    const bool ok = WriteAtomicPatchWord(siteVa, originalWord, patchedWord);
    if (ok) {
        g_patchedSiteVa = siteVa;
        InterlockedExchange(&g_guardState, 2L);
    } else {
        InterlockedExchange(&g_guardState, 0L);
    }
    return ok;
}

void RestoreHudScaleGuard() {
    if (InterlockedCompareExchange(&g_guardState, 0L, 0L) != 2L) return;
    if (!AcquireGuardTransition(2L)) return;
    if (g_patchedSiteVa != 0u) {
        const unsigned char patchedWord[4] = {
            kJmpShortOpcode,
            kHudScaleMaxClampBytes[1],
            kHudScaleMaxClampBytes[2],
            kHudScaleMaxClampBytes[3]
        };
        const unsigned char originalWord[4] = {
            kHudScaleMaxClampBytes[0],
            kHudScaleMaxClampBytes[1],
            kHudScaleMaxClampBytes[2],
            kHudScaleMaxClampBytes[3]
        };
        (void)WriteAtomicPatchWord(g_patchedSiteVa, patchedWord, originalWord);
        g_patchedSiteVa = 0u;
    }
    InterlockedExchange(&g_guardState, 0L);
}

} // namespace lss::dow2
