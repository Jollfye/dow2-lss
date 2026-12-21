#include "native_lobby_wargear_hover.h"

#include "../controls/native_last_stand_lobby.h"
#include "../../../runtime/game_image/native_memory_guard.h"
#include <limits.h>
#include <string.h>
#include <windows.h>

namespace lss::dow2 {
namespace {

constexpr unsigned kExpectedImageBase = 0x00400000u;
constexpr unsigned kPartyPanelVtableRva = 0x00C96B6Cu;
constexpr unsigned kHoverEntryVa = 0x00490472u;
constexpr unsigned kHoverSiteVa = 0x0049049Au;
constexpr unsigned kHoverResumeVa = 0x004904A0u;
constexpr unsigned kHoverShowVa = 0x004904A2u;
constexpr unsigned kStubPageSize = 0x1000u;
constexpr unsigned kAllocWindow = 0x7FFE0000u;
constexpr unsigned kLowestAllocAddr = 0x00010000u;
constexpr unsigned kFlatCellCount = 21u;
constexpr unsigned kPanelReadExtent = 0xBCu;

constexpr unsigned char kHoverEntryBytes[40] = {
    0x55, 0x8B, 0xEC, 0x51, 0x83, 0x65, 0xFC, 0x00, 0x56, 0xFF, 0x75, 0x08,
    0x8D, 0x45, 0xFC, 0x8B, 0xF1, 0xE8, 0xC5, 0x2F, 0xFD, 0xFF, 0x84, 0xC0,
    0x74, 0x32, 0x8B, 0x45, 0xFC, 0x99, 0x6A, 0x0A, 0x59, 0xF7, 0xF9, 0x6B,
    0xC0, 0x07, 0x03, 0xC2
};
constexpr unsigned char kHoverSiteBytes[6] = {
    0x8B, 0x44, 0x86, 0x68, 0x85, 0xC0
};
constexpr unsigned char kHoverResumeBytes[2] = {0x74, 0x1C};
constexpr unsigned char kHoverShowBytes[28] = {
    0x8B, 0x0D, 0xA4, 0x74, 0xF8, 0x00, 0x6A, 0x00, 0xFF, 0x31, 0x6A, 0x00,
    0x50, 0xA1, 0x88, 0x50, 0x33, 0x01, 0x6A, 0x00, 0xFF, 0x70, 0x28, 0xE8,
    0x22, 0x1E, 0x65, 0x00
};

SRWLOCK g_hoverLock = SRWLOCK_INIT;
bool g_hoverInstalled = false;
unsigned g_hoverImageBase = 0u;
unsigned char* g_hoverStubPage = nullptr;
unsigned char g_hoverSavedBytes[6] = {};
NativeLobbyWargearHoverResolver g_hoverResolver = nullptr;

bool FitsRel32(unsigned fromFieldVa, unsigned targetVa) {
    const long long delta = static_cast<long long>(targetVa) - (static_cast<long long>(fromFieldVa) + 4LL);
    return delta >= -2147483647LL && delta <= 2147483647LL;
}

template <size_t N>
bool SiteBytesMatch(unsigned imageBase, unsigned va, const unsigned char (&expected)[N]) {
    return native_memory::PageExecutableInImage(va, imageBase) &&
        native_memory::RangeReadable(va, N) &&
        memcmp(reinterpret_cast<const void*>(va), expected, N) == 0;
}

bool ValidPanelObject(unsigned imageBase, unsigned panel) {
    unsigned panelVtable = 0u, parent = 0u, parentVtable = 0u;
    return panel && panel <= UINT_MAX - kPanelReadExtent &&
        native_memory::RangeReadable(panel, kPanelReadExtent) &&
        native_memory::ReadU32(panel, &panelVtable) &&
        panelVtable == imageBase + kPartyPanelVtableRva &&
        native_memory::ReadU32(panel + 0x2Cu, &parent) &&
        parent && native_memory::ReadU32(parent, &parentVtable) &&
        parentVtable == imageBase + kLastStandLobbyVtableRva;
}

unsigned __fastcall SelectLobbyWargearHoverItem(unsigned panel, unsigned flatCell) {
    if (flatCell >= kFlatCellCount || !panel || panel > UINT_MAX - kPanelReadExtent ||
        !native_memory::RangeReadable(panel, kPanelReadExtent)) {
        return 0u;
    }
    const unsigned original = *reinterpret_cast<const unsigned*>(panel + 0x68u + flatCell * sizeof(unsigned));
    const unsigned imageBase = g_hoverImageBase;
    const NativeLobbyWargearHoverResolver resolver = g_hoverResolver;
    if (!g_hoverInstalled || !imageBase || !resolver || !ValidPanelObject(imageBase, panel)) {
        return original;
    }
    const unsigned resolved = resolver(imageBase, panel, flatCell / 7u, flatCell % 7u, original);
    if (resolved && !native_memory::RangeReadable(resolved, sizeof(unsigned))) {
        return original;
    }
    return resolved;
}

void* AllocateHoverStubPage(unsigned siteVa, unsigned helperVa, unsigned resumeVa) {
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity;
    if (!gran || (gran & (gran - 1u)) != 0u) gran = 0x10000u;
    for (unsigned delta = gran; delta <= kAllocWindow; delta += gran) {
        for (unsigned side = 0u; side < 2u; ++side) {
            const unsigned ask = (side ? (siteVa - delta) : (siteVa + delta)) & ~(gran - 1u);
            if (ask < kLowestAllocAddr) continue;
            if (!FitsRel32(siteVa + 1u, ask) ||
                !FitsRel32(ask + 31u, helperVa) ||
                !FitsRel32(ask + 61u, resumeVa)) {
                continue;
            }
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(reinterpret_cast<const void*>(ask), &mbi, sizeof(mbi)) != sizeof(mbi)) continue;
            const unsigned char* end = reinterpret_cast<const unsigned char*>(ask) + kStubPageSize;
            if (mbi.State != MEM_FREE ||
                end > reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize) {
                continue;
            }
            void* p = VirtualAlloc(reinterpret_cast<void*>(ask), kStubPageSize,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!p) continue;
            const unsigned got = reinterpret_cast<unsigned>(p);
            if (got == ask && FitsRel32(siteVa + 1u, got) &&
                FitsRel32(got + 31u, helperVa) && FitsRel32(got + 61u, resumeVa)) {
                return p;
            }
            VirtualFree(p, 0, MEM_RELEASE);
        }
    }
    return nullptr;
}

bool WriteCodeBytes(unsigned address, const unsigned char* bytes, size_t size) {
    DWORD oldProtect = 0u, ignored = 0u;
    void* target = reinterpret_cast<void*>(address);
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    memcpy(target, bytes, size);
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), target, size);
    const BOOL restored = VirtualProtect(target, size, oldProtect, &ignored);
    return flushed && restored && memcmp(target, bytes, size) == 0;
}

} // namespace

unsigned BuildNativeLobbyWargearHoverStub(unsigned char* out, unsigned stubVa,
                                          unsigned helperVa, unsigned resumeVa) {
    static const unsigned char code[kNativeLobbyWargearHoverStubLength] = {
        0x9C, 0x60,                                     // 0: pushfd; pushad
        0x8B, 0xC4,                                     // 2: mov eax,esp (saved GP frame)
        0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,             // 4: sub esp,528
        0x83, 0xE4, 0xF0,                               // 10: and esp,-16
        0x89, 0x84, 0x24, 0x00, 0x02, 0x00, 0x00,       // 13: mov [esp+512],eax
        0x0F, 0xAE, 0x04, 0x24,                         // 20: fxsave [esp]
        0x8B, 0x48, 0x04,                               // 24: ecx=saved ESI (party panel)
        0x8B, 0x50, 0x1C,                               // 27: edx=saved EAX (row*7+cell)
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // 30: call fastcall item selector
        0x8B, 0x94, 0x24, 0x00, 0x02, 0x00, 0x00,       // 35: edx=saved GP frame
        0x89, 0x42, 0x1C,                               // 42: replace only saved EAX
        0x0F, 0xAE, 0x0C, 0x24,                         // 45: fxrstor [esp]
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,       // 49: restore saved GP stack
        0x61, 0x9D,                                     // 56: popad; popfd
        0x85, 0xC0,                                     // 58: replay native test eax,eax
        0xE9, 0x00, 0x00, 0x00, 0x00                    // 60: native jz/show boundary
    };
    if (!out || !stubVa || !helperVa || !resumeVa ||
        stubVa > 0xFFFFFFFFu - kNativeLobbyWargearHoverStubLength ||
        !FitsRel32(stubVa + 31u, helperVa) || !FitsRel32(stubVa + 61u, resumeVa)) {
        return 0u;
    }
    memcpy(out, code, sizeof(code));
    const unsigned helperRel = static_cast<unsigned>(
        static_cast<int>(static_cast<long long>(helperVa) - static_cast<long long>(stubVa + 35u)));
    const unsigned resumeRel = static_cast<unsigned>(
        static_cast<int>(static_cast<long long>(resumeVa) - static_cast<long long>(stubVa + 65u)));
    memcpy(out + 31u, &helperRel, sizeof(helperRel));
    memcpy(out + 61u, &resumeRel, sizeof(resumeRel));
    return sizeof(code);
}

bool InstallNativeLobbyWargearHoverHook(unsigned imageBase, NativeLobbyWargearHoverResolver resolver) {
    if (!imageBase || imageBase != kExpectedImageBase || !resolver) return false;
    AcquireSRWLockExclusive(&g_hoverLock);
    if (g_hoverInstalled) {
        g_hoverResolver = resolver;
        ReleaseSRWLockExclusive(&g_hoverLock);
        return true;
    }
    if (!SiteBytesMatch(imageBase, kHoverEntryVa, kHoverEntryBytes) ||
        !SiteBytesMatch(imageBase, kHoverSiteVa, kHoverSiteBytes) ||
        !SiteBytesMatch(imageBase, kHoverResumeVa, kHoverResumeBytes) ||
        !SiteBytesMatch(imageBase, kHoverShowVa, kHoverShowBytes)) {
        ReleaseSRWLockExclusive(&g_hoverLock);
        return false;
    }

    const unsigned helperVa = reinterpret_cast<unsigned>(&SelectLobbyWargearHoverItem);
    void* page = AllocateHoverStubPage(kHoverSiteVa, helperVa, kHoverResumeVa);
    if (!page) {
        ReleaseSRWLockExclusive(&g_hoverLock);
        return false;
    }

    const unsigned stubVa = reinterpret_cast<unsigned>(page);
    unsigned char* stubBytes = static_cast<unsigned char*>(page);
    if (BuildNativeLobbyWargearHoverStub(stubBytes, stubVa, helperVa, kHoverResumeVa) !=
        kNativeLobbyWargearHoverStubLength) {
        VirtualFree(page, 0, MEM_RELEASE);
        ReleaseSRWLockExclusive(&g_hoverLock);
        return false;
    }
    (void)FlushInstructionCache(GetCurrentProcess(), stubBytes, kNativeLobbyWargearHoverStubLength);

    unsigned char patch[6] = {0xE9u, 0, 0, 0, 0, 0x90u};
    const int siteRel = static_cast<int>(static_cast<long long>(stubVa) - static_cast<long long>(kHoverSiteVa + 5u));
    memcpy(patch + 1u, &siteRel, sizeof(siteRel));
    memcpy(g_hoverSavedBytes, kHoverSiteBytes, sizeof(g_hoverSavedBytes));
    g_hoverImageBase = imageBase;
    g_hoverResolver = resolver;
    g_hoverStubPage = stubBytes;
    g_hoverInstalled = true;

    if (!WriteCodeBytes(kHoverSiteVa, patch, sizeof(patch))) {
        g_hoverInstalled = false;
        g_hoverResolver = nullptr;
        g_hoverImageBase = 0u;
        g_hoverStubPage = nullptr;
        VirtualFree(page, 0, MEM_RELEASE);
        ReleaseSRWLockExclusive(&g_hoverLock);
        return false;
    }
    ReleaseSRWLockExclusive(&g_hoverLock);
    return true;
}

bool RestoreNativeLobbyWargearHoverHook() {
    AcquireSRWLockExclusive(&g_hoverLock);
    if (!g_hoverInstalled) {
        ReleaseSRWLockExclusive(&g_hoverLock);
        return true;
    }
    const bool restored = WriteCodeBytes(kHoverSiteVa, g_hoverSavedBytes, sizeof(g_hoverSavedBytes));
    if (restored) {
        g_hoverInstalled = false;
        g_hoverResolver = nullptr;
        g_hoverImageBase = 0u;
        if (g_hoverStubPage) {
            VirtualFree(g_hoverStubPage, 0, MEM_RELEASE);
            g_hoverStubPage = nullptr;
        }
    }
    ReleaseSRWLockExclusive(&g_hoverLock);
    return restored;
}

} // namespace lss::dow2
