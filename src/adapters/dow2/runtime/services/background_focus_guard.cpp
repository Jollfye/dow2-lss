#include "background_focus_guard.h"

#include "../game_image/native_memory_guard.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "../../../../utils/windows_sha256.h"

#include <limits.h>
#include <cstring>
#include <cwchar>

namespace lss {
namespace dow2 {
namespace {

constexpr wchar_t kPlatformDll[] = L"Platform.dll";
constexpr wchar_t kSpoogeDll[] = L"Spooge.dll";
constexpr wchar_t kBackgroundFlag[] = L"-lss-background";
constexpr char kPlatformSha[] = LSS_SUPPORTED_PLATFORM_SHA256;
constexpr char kSpoogeSha[] = LSS_SUPPORTED_SPOOGE_SHA256;

// Verified zero-reloc byte-pin windows in Platform.dll (image base 0x10000000).
constexpr unsigned kPlatformIsActiveRva = 0x0000BBBAu;
constexpr unsigned kPlatformActivateAppRva = 0x0000B330u;
constexpr unsigned kPlatformFocusBranchRva = 0x0000B2FCu;
constexpr unsigned kPlatformShowCmdRva = 0x0000BA86u;
constexpr unsigned kPlatformShowActivateRva = 0x0000BA9Cu;
constexpr unsigned kPlatformSetCursorPosRva = 0x0000451Au;
constexpr unsigned kPlatformSetCursorPos1Rva = 0x00003D3Cu;
constexpr unsigned kPlatformClipCursor1Rva = 0x00003FF5u;
constexpr unsigned kPlatformClipCursor3Rva = 0x00004110u;
constexpr unsigned kPlatformClipCursor4Rva = 0x000041B0u;

// Relocated instruction sites in Platform.dll (image base 0x10000000).
constexpr unsigned kPlatformHwndGlobalRva = 0x00015810u;
constexpr unsigned kPlatformCursorFrozenGlobalRva = 0x000154F4u;
constexpr unsigned kPlatformCursorPos2GlobalRva = 0x000145E8u;
constexpr unsigned kPlatformSetCursorPosIatRva = 0x0000E328u;
constexpr unsigned kPlatformUnClipGlobalRva = 0x000155FCu;
constexpr unsigned kPlatformSetWindowedFocusRva = 0x0000B9A4u;
constexpr unsigned kPlatformTakeWindowFocusRva = 0x0000BC00u;
constexpr unsigned kPlatformRestoreRva = 0x0000BD50u;
constexpr unsigned kPlatformSetCursorPos1CheckRva = 0x00003D36u;
constexpr unsigned kPlatformSetCursorPos2Rva = 0x00003F5Fu;
constexpr unsigned kPlatformSetCursorPos3Rva = 0x00003F94u;
constexpr unsigned kPlatformUnClipRva = 0x000040F0u;

// Verified zero-reloc byte-pin windows in Spooge.dll (image base 0x10000000).
constexpr unsigned kSpoogeSwp1Rva = 0x0001B87Du;
constexpr unsigned kSpoogeSwp2Rva = 0x0001BA6Au;
constexpr unsigned kSpoogeSizeGuardRva = 0x0001B9CCu;

constexpr unsigned char kPlatformIsActiveBytes[16] = {
    0x84u, 0xC0u, 0x75u, 0x15u, // test al, al ; jne +0x15 (IsIconic != 0)
    0x84u, 0xC9u, 0x74u, 0x11u, // test cl, cl ; je  +0x11 (GetForegroundWindow != hwnd)
    0x84u, 0xD2u, 0x74u, 0x0Du, // test dl, dl ; je  +0x0D (dwWindowStatus != ACTIVE)
    0x84u, 0xDBu, 0x75u, 0x09u  // test bl, bl ; jne +0x09 (empty client rect)
};
constexpr unsigned char kPlatformActivateAppBytes[12] = {
    0x83u, 0x7Cu, 0x24u, 0x0Cu, 0x1Cu, // cmp dword ptr [esp+0xC], 0x1C (WM_ACTIVATEAPP)
    0x75u, 0x3Eu,                      // jne 0x1000B375
    0x83u, 0x7Cu, 0x24u, 0x10u, 0x00u  // cmp dword ptr [esp+0x10], 0
};
constexpr unsigned char kPlatformFocusBranchBytes[10] = {
    0x83u, 0xEEu, 0x07u, 0x74u, 0x15u, // sub esi, 7 ; je 0x1000B316 (WM_SETFOCUS)
    0x83u, 0xEEu, 0x01u, 0x75u, 0x17u  // sub esi, 1 ; jne 0x1000B31D (WM_KILLFOCUS)
};
constexpr unsigned char kPlatformShowCmdBytes[16] = {
    0x53u, 0x8Au, 0x5Cu, 0x24u, 0x08u, // push ebx ; mov bl, [esp+0x8]
    0x8Au, 0xC3u, 0xF6u, 0xD8u,        // mov al, bl ; neg al
    0x1Bu, 0xC0u, 0x83u, 0xE0u, 0x05u, // sbb eax, eax ; and eax, 5 (SW_SHOW)
    0x50u, 0x51u                       // push eax ; push ecx
};
constexpr unsigned char kPlatformShowActivateBytes[4] = {
    0x84u, 0xDBu, 0x74u, 0x66u         // test bl, bl ; je 0x1000BB06
};
constexpr unsigned char kPlatformSetCursorPosBytes[10] = {
    0x8Bu, 0x4Cu, 0x24u, 0x04u,        // mov ecx, [esp+0x4]
    0x8Bu, 0x14u, 0x24u,               // mov edx, [esp]
    0x51u, 0x52u, 0xFFu                // push ecx ; push edx ; call [SetCursorPos]...
};
constexpr unsigned char kPlatformSetCursorPos1Bytes[4] = {
    0x00u, 0x74u, 0x13u, 0xA1u         // cmp .., 0 tail byte ; je 0x10003D52 ; mov eax, ...
};
constexpr unsigned char kPlatformClipCursor1Bytes[9] = {
    0x83u, 0xC0u, 0x01u,               // add eax, 1
    0x83u, 0xECu, 0x24u,               // sub esp, 0x24
    0x83u, 0xF8u, 0x01u                // cmp eax, 1
};
constexpr unsigned char kPlatformClipCursor3Bytes[13] = {
    0x83u, 0xECu, 0x18u,               // sub esp, 0x18
    0x80u, 0x79u, 0x04u, 0x00u,        // cmp byte ptr [ecx+4], 0
    0x0Fu, 0x85u, 0x81u, 0x00u, 0x00u, 0x00u // jne 0x1000419E
};
constexpr unsigned char kPlatformClipCursor4Bytes[8] = {
    0x80u, 0x79u, 0x04u, 0x00u,        // cmp byte ptr [ecx+4], 0
    0x75u, 0x08u,                      // jne 0x100041BE
    0x6Au, 0x00u                       // push 0 (before call [ClipCursor])
};
constexpr unsigned char kSpoogeSwp1Bytes[20] = {
    0xB1u, 0x01u,                                          // mov cl, 1
    0x84u, 0x8Eu, 0xD4u, 0x02u, 0x00u, 0x00u,              // test [esi+0x2D4], cl
    0xB8u, 0x04u, 0x00u, 0x00u, 0x00u,                     // mov eax, 4 (SWP_NOZORDER)
    0x74u, 0x05u,                                          // je 0x1001B891
    0xB8u, 0x06u, 0x00u, 0x00u, 0x00u                      // mov eax, 6 (SWP_NOMOVE | SWP_NOZORDER)
};
constexpr unsigned char kSpoogeSwp2Bytes[17] = {
    0x8Bu, 0x96u, 0x60u, 0x1Bu, 0x00u, 0x00u,              // mov edx, [esi+0x1B60]
    0x6Au, 0x04u,                                          // push 4 (SWP_NOZORDER)
    0x50u, 0x51u,                                          // push eax ; push ecx
    0x6Au, 0x00u, 0x6Au, 0x00u, 0x6Au, 0x00u,              // push 0 ; push 0 ; push 0
    0x52u                                                  // push edx
};
constexpr unsigned char kSpoogeSizeGuardBytes[20] = {
    0x83u, 0x7Eu, 0x3Cu, 0x00u,                   // cmp dword ptr [esi+0x3C], 0
    0x0Fu, 0x84u, 0xE8u, 0x00u, 0x00u, 0x00u,     // je 0x1001BABE
    0x83u, 0x7Eu, 0x40u, 0x00u,                   // cmp dword ptr [esi+0x40], 0
    0x0Fu, 0x84u, 0xB7u, 0x00u, 0x00u, 0x00u      // je 0x1001BA97
};

struct AlignedPatchSlot {
    unsigned rva;
    unsigned char expected[4];
    unsigned char replacement[4];
};

// Zero-reloc strictly 4-byte aligned Platform.dll patch slots:
// - 0x0BBBC..0x0BBC7 turns foreground/status jumps at 0x0BBBE..0x0BBC5 into NOPs;
// - 0x0B334 turns WM_ACTIVATEAPP jne +0x3E into jmp +0x3E (0x0B375);
// - 0x0B2FC turns WM_SETFOCUS/WM_KILLFOCUS into jmp +0x1F; nop (0x0B31D);
// - 0x0BA90 switches SW_SHOW (5) -> SW_SHOWNOACTIVATE (4) in Plat::Window::Show;
// - 0x0BA9C skips SetActiveWindow/SetFocus in Plat::Window::Show (je -> jmp +0x66);
// - 0x04520 jumps from 0x04521 over push/call SetCursorPos to add esp, 8 (0x04529);
// - 0x03D3C skips SetCursorPos #1 (je -> jmp 0x03D52);
// - 0x03FF8 returns early from ClipCursor #1 with ret 0x10;
// - 0x04110 returns early from ClipCursor #3 with ret;
// - 0x041B4 skips ClipCursor(0) in ClipCursor #4 (jne -> jmp 0x041BE).
constexpr AlignedPatchSlot kPatchSlots[] = {
    {0x0000BBBCu, {0x75u, 0x15u, 0x84u, 0xC9u}, {0x75u, 0x15u, 0x90u, 0x90u}},
    {0x0000BBC0u, {0x74u, 0x11u, 0x84u, 0xD2u}, {0x90u, 0x90u, 0x90u, 0x90u}},
    {0x0000BBC4u, {0x74u, 0x0Du, 0x84u, 0xDBu}, {0x90u, 0x90u, 0x84u, 0xDBu}},
    {0x0000B334u, {0x1Cu, 0x75u, 0x3Eu, 0x83u}, {0x1Cu, 0xEBu, 0x3Eu, 0x83u}},
    {0x0000B2FCu, {0x83u, 0xEEu, 0x07u, 0x74u}, {0xEBu, 0x1Fu, 0x90u, 0x74u}},
    {0x0000BA90u, {0xC0u, 0x83u, 0xE0u, 0x05u}, {0xC0u, 0x83u, 0xE0u, 0x04u}},
    {0x0000BA9Cu, {0x84u, 0xDBu, 0x74u, 0x66u}, {0x84u, 0xDBu, 0xEBu, 0x66u}},
    {0x00004520u, {0x24u, 0x51u, 0x52u, 0xFFu}, {0x24u, 0xEBu, 0x06u, 0xFFu}},
    {0x00003D3Cu, {0x00u, 0x74u, 0x13u, 0xA1u}, {0x00u, 0xEBu, 0x13u, 0xA1u}},
    {0x00003FF8u, {0x83u, 0xECu, 0x24u, 0x83u}, {0xC2u, 0x10u, 0x00u, 0x83u}},
    {0x00004110u, {0x83u, 0xECu, 0x18u, 0x80u}, {0xC3u, 0x90u, 0x90u, 0x80u}},
    {0x000041B4u, {0x75u, 0x08u, 0x6Au, 0x00u}, {0xEBu, 0x08u, 0x6Au, 0x00u}},
};
constexpr unsigned kStaticSlotCount = static_cast<unsigned>(sizeof(kPatchSlots) / sizeof(kPatchSlots[0]));
constexpr unsigned kTotalSlotCount = kStaticSlotCount + 7u;

// Zero-reloc 4-byte aligned Spooge.dll slots:
// - 0x01B884/0x01B88C/0x01BA70: add SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE (0x16) to SetWindowPos;
// - 0x01B9CC..0x01B9DF: guard WM_SIZE/WM_EXITSIZEMOVE reset on [esi+0x40] != 0 && [esi+0x1C30] != 0
//   so cross-monitor moves or DWM frame events during dxdiagn.dll COM STA init cannot dereference NULL [ebx+0x1C30].
constexpr AlignedPatchSlot kSpoogePatchSlots[] = {
    {0x0001B884u, {0x00u, 0xB8u, 0x04u, 0x00u}, {0x00u, 0xB8u, 0x16u, 0x00u}},
    {0x0001B88Cu, {0xB8u, 0x06u, 0x00u, 0x00u}, {0xB8u, 0x16u, 0x00u, 0x00u}},
    {0x0001BA70u, {0x6Au, 0x04u, 0x50u, 0x51u}, {0x6Au, 0x16u, 0x50u, 0x51u}},
    {0x0001B9CCu, {0x83u, 0x7Eu, 0x3Cu, 0x00u}, {0x83u, 0x7Eu, 0x40u, 0x00u}},
    {0x0001B9D0u, {0x0Fu, 0x84u, 0xE8u, 0x00u}, {0x74u, 0x07u, 0x83u, 0xBEu}},
    {0x0001B9D4u, {0x00u, 0x00u, 0x83u, 0x7Eu}, {0x30u, 0x1Cu, 0x00u, 0x00u}},
    {0x0001B9D8u, {0x40u, 0x00u, 0x0Fu, 0x84u}, {0x00u, 0x0Fu, 0x84u, 0xB8u}},
    {0x0001B9DCu, {0xB7u, 0x00u, 0x00u, 0x00u}, {0x00u, 0x00u, 0x00u, 0x90u}},
};
constexpr unsigned kSpoogeSlotCount = static_cast<unsigned>(sizeof(kSpoogePatchSlots) / sizeof(kSpoogePatchSlots[0]));

// 0 = inactive, 1 = transitioning, 2 = active
volatile LONG g_guardState = 0L;
unsigned g_patchedPlatformBase = 0u;
unsigned g_patchedSpoogeBase = 0u;

struct PinWindow {
    unsigned rva;
    const unsigned char* bytes;
    unsigned length;
};

constexpr PinWindow kStaticPinWindows[] = {
    {kPlatformIsActiveRva, kPlatformIsActiveBytes, sizeof(kPlatformIsActiveBytes)},
    {kPlatformActivateAppRva, kPlatformActivateAppBytes, sizeof(kPlatformActivateAppBytes)},
    {kPlatformFocusBranchRva, kPlatformFocusBranchBytes, sizeof(kPlatformFocusBranchBytes)},
    {kPlatformShowCmdRva, kPlatformShowCmdBytes, sizeof(kPlatformShowCmdBytes)},
    {kPlatformShowActivateRva, kPlatformShowActivateBytes, sizeof(kPlatformShowActivateBytes)},
    {kPlatformSetCursorPosRva, kPlatformSetCursorPosBytes, sizeof(kPlatformSetCursorPosBytes)},
    {kPlatformSetCursorPos1Rva, kPlatformSetCursorPos1Bytes, sizeof(kPlatformSetCursorPos1Bytes)},
    {kPlatformClipCursor1Rva, kPlatformClipCursor1Bytes, sizeof(kPlatformClipCursor1Bytes)},
    {kPlatformClipCursor3Rva, kPlatformClipCursor3Bytes, sizeof(kPlatformClipCursor3Bytes)},
    {kPlatformClipCursor4Rva, kPlatformClipCursor4Bytes, sizeof(kPlatformClipCursor4Bytes)},
};

constexpr PinWindow kSpoogePinWindows[] = {
    {kSpoogeSwp1Rva, kSpoogeSwp1Bytes, sizeof(kSpoogeSwp1Bytes)},
    {kSpoogeSwp2Rva, kSpoogeSwp2Bytes, sizeof(kSpoogeSwp2Bytes)},
    {kSpoogeSizeGuardRva, kSpoogeSizeGuardBytes, sizeof(kSpoogeSizeGuardBytes)},
};

bool AcquireGuardTransition(LONG expectedState) {
    for (;;) {
        const LONG previous = InterlockedCompareExchange(&g_guardState, 1L, expectedState);
        if (previous == expectedState) return true;
        if (previous != 1L) return false;
        SwitchToThread();
    }
}

bool VerifyFileSha256(const wchar_t* path, const char* expectedHex) {
    if (!path || !*path || !expectedHex) return false;
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    char sha[65] = {};
    const bool ok = lss::ui::Sha256HexOfFile(file, sha) && std::strcmp(sha, expectedHex) == 0;
    CloseHandle(file);
    return ok;
}

bool SameGameDirectoryFile(const wchar_t* executable, const wchar_t* file, const wchar_t* leaf) {
    const wchar_t* separator = std::wcsrchr(executable, L'\\');
    if (!separator) return false;
    const size_t directoryLength = static_cast<size_t>(separator - executable) + 1u;
    return std::wcslen(file) > directoryLength &&
        _wcsnicmp(executable, file, directoryLength) == 0 &&
        _wcsicmp(file + directoryLength, leaf) == 0;
}

LONG WordFromBytes(const unsigned char (&bytes)[4]) {
    LONG value = 0;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool ReplacementByteAt(unsigned rva, const AlignedPatchSlot* slots, unsigned slotCount, unsigned char* outByte) {
    for (unsigned i = 0u; i < slotCount; ++i) {
        if (rva >= slots[i].rva && rva < slots[i].rva + 4u) {
            *outByte = slots[i].replacement[rva - slots[i].rva];
            return true;
        }
    }
    return false;
}

bool MatchesPinBytes(unsigned rva, const unsigned char* actual, const unsigned char* expected, unsigned length,
                     const AlignedPatchSlot* slots, unsigned slotCount) {
    for (unsigned i = 0u; i < length; ++i) {
        if (actual[i] == expected[i]) continue;
        unsigned char alt = 0u;
        if (!ReplacementByteAt(rva + i, slots, slotCount, &alt) || actual[i] != alt) return false;
    }
    return true;
}

void VaBytes(unsigned va, unsigned char (&out)[4]) {
    out[0] = static_cast<unsigned char>(va & 0xFFu);
    out[1] = static_cast<unsigned char>((va >> 8) & 0xFFu);
    out[2] = static_cast<unsigned char>((va >> 16) & 0xFFu);
    out[3] = static_cast<unsigned char>((va >> 24) & 0xFFu);
}

void BuildAllSlots(unsigned base, AlignedPatchSlot (&outSlots)[kTotalSlotCount]) {
    for (unsigned i = 0u; i < kStaticSlotCount; ++i) outSlots[i] = kPatchSlots[i];

    unsigned char hwnd[4] = {};
    unsigned char pos2[4] = {};
    unsigned char iat[4] = {};
    unsigned char unclip[4] = {};
    VaBytes(base + kPlatformHwndGlobalRva, hwnd);
    VaBytes(base + kPlatformCursorPos2GlobalRva, pos2);
    VaBytes(base + kPlatformSetCursorPosIatRva, iat);
    VaBytes(base + kPlatformUnClipGlobalRva, unclip);

    outSlots[kStaticSlotCount + 0u] = {
        kPlatformSetWindowedFocusRva, {0xA1u, hwnd[0], hwnd[1], hwnd[2]}, {0xEBu, 0x24u, 0x90u, 0x90u}
    };
    outSlots[kStaticSlotCount + 1u] = {
        kPlatformTakeWindowFocusRva, {0xA1u, hwnd[0], hwnd[1], hwnd[2]}, {0xC3u, hwnd[0], hwnd[1], hwnd[2]}
    };
    outSlots[kStaticSlotCount + 2u] = {
        kPlatformRestoreRva, {0xA1u, hwnd[0], hwnd[1], hwnd[2]}, {0xC3u, 0x90u, 0x90u, 0x90u}
    };
    outSlots[kStaticSlotCount + 3u] = {
        kPlatformUnClipRva, {0xA1u, unclip[0], unclip[1], unclip[2]}, {0xC3u, 0x90u, 0x90u, 0x90u}
    };
    outSlots[kStaticSlotCount + 4u] = {
        kPlatformSetCursorPos2Rva + 5u, {pos2[3], 0x50u, 0x51u, 0xFFu}, {pos2[3], 0xEBu, 0x06u, 0xFFu}
    };
    outSlots[kStaticSlotCount + 5u] = {
        kPlatformSetCursorPos3Rva, {0xFFu, 0x15u, iat[0], iat[1]}, {0x83u, 0xC4u, 0x08u, 0x90u}
    };
    outSlots[kStaticSlotCount + 6u] = {
        kPlatformSetCursorPos3Rva + 4u, {iat[2], iat[3], 0x80u, 0x3Du}, {0x90u, 0x90u, 0x80u, 0x3Du}
    };
}

bool ReadBytesLocal(unsigned base, unsigned rva, unsigned length, unsigned char* buffer) {
    if (rva > UINT_MAX - length || base > UINT_MAX - (rva + length)) return false;
    const unsigned va = base + rva;
    if (!native_memory::PageCovers(va, length)) return false;
    std::memcpy(buffer, reinterpret_cast<const void*>(va), length);
    return true;
}

template <typename ReadFn>
bool VerifyPinWindowsWithReader(unsigned base, const PinWindow* windows, unsigned windowCount,
                                const AlignedPatchSlot* slots, unsigned slotCount, ReadFn readBytes) {
    unsigned char buf[24] = {};
    for (unsigned i = 0u; i < windowCount; ++i) {
        const PinWindow& win = windows[i];
        if (win.length > sizeof(buf) ||
            !readBytes(base, win.rva, win.length, buf) ||
            !MatchesPinBytes(win.rva, buf, win.bytes, win.length, slots, slotCount)) {
            return false;
        }
    }
    return true;
}

template <typename ReadFn>
bool VerifyPlatformPinsWithReader(unsigned base, const AlignedPatchSlot (&slots)[kTotalSlotCount], ReadFn readBytes) {
    if (!VerifyPinWindowsWithReader(base, kStaticPinWindows,
                                    static_cast<unsigned>(sizeof(kStaticPinWindows) / sizeof(kStaticPinWindows[0])),
                                    slots, kTotalSlotCount, readBytes)) {
        return false;
    }

    unsigned char hwnd[4] = {};
    unsigned char frozen[4] = {};
    unsigned char pos2[4] = {};
    unsigned char iat[4] = {};
    unsigned char unclip[4] = {};
    VaBytes(base + kPlatformHwndGlobalRva, hwnd);
    VaBytes(base + kPlatformCursorFrozenGlobalRva, frozen);
    VaBytes(base + kPlatformCursorPos2GlobalRva, pos2);
    VaBytes(base + kPlatformSetCursorPosIatRva, iat);
    VaBytes(base + kPlatformUnClipGlobalRva, unclip);

    struct RelocExpectation {
        unsigned rva;
        unsigned char bytes[12];
        unsigned length;
    };
    const RelocExpectation checks[] = {
        {kPlatformSetWindowedFocusRva, {0xA1u, hwnd[0], hwnd[1], hwnd[2], hwnd[3], 0x50u, 0xFFu, 0x15u}, 8u},
        {kPlatformSetWindowedFocusRva + 0x26u, {0xC7u, 0x05u}, 2u},
        {kPlatformTakeWindowFocusRva, {0xA1u, hwnd[0], hwnd[1], hwnd[2], hwnd[3], 0x50u, 0xFFu, 0x15u}, 8u},
        {kPlatformTakeWindowFocusRva + 0x0Cu, {0xC3u}, 1u},
        {kPlatformRestoreRva, {0xA1u, hwnd[0], hwnd[1], hwnd[2], hwnd[3], 0x6Au, 0x09u, 0x50u, 0xFFu, 0x15u}, 10u},
        {kPlatformRestoreRva + 0x0Eu, {0xC3u}, 1u},
        {kPlatformSetCursorPos1CheckRva, {0x80u, 0x3Du, frozen[0], frozen[1], frozen[2], frozen[3], 0x00u, 0x74u, 0x13u, 0xA1u}, 10u},
        {kPlatformSetCursorPos2Rva, {0x8Bu, 0x0Du, pos2[0], pos2[1], pos2[2], pos2[3], 0x50u, 0x51u, 0xFFu, 0x15u}, 10u},
        {kPlatformSetCursorPos3Rva, {0xFFu, 0x15u, iat[0], iat[1], iat[2], iat[3], 0x80u, 0x3Du}, 8u},
        {kPlatformUnClipRva, {0xA1u, unclip[0], unclip[1], unclip[2], unclip[3], 0x83u, 0xE8u, 0x01u}, 8u},
        {kPlatformUnClipRva + 0x1Cu, {0xC3u}, 1u},
    };
    unsigned char buf[12] = {};
    for (const RelocExpectation& item : checks) {
        if (!readBytes(base, item.rva, item.length, buf) ||
            !MatchesPinBytes(item.rva, buf, item.bytes, item.length, slots, kTotalSlotCount)) {
            return false;
        }
    }
    return true;
}

template <typename ReadFn>
bool VerifySpoogePinsWithReader(unsigned base, ReadFn readBytes) {
    return VerifyPinWindowsWithReader(base, kSpoogePinWindows,
                                      static_cast<unsigned>(sizeof(kSpoogePinWindows) / sizeof(kSpoogePinWindows[0])),
                                      kSpoogePatchSlots, kSpoogeSlotCount, readBytes);
}

bool VerifyLocalGameModule(const wchar_t* moduleName, const char* expectedSha, unsigned* outBase) {
    if (!outBase) return false;
    *outBase = 0u;

    HMODULE mod = GetModuleHandleW(moduleName);
    if (!mod) return false;

    wchar_t game[MAX_PATH] = {};
    const DWORD gameLength = GetModuleFileNameW(nullptr, game, ARRAYSIZE(game));
    if (gameLength == 0u || gameLength >= ARRAYSIZE(game)) return false;

    wchar_t path[MAX_PATH] = {};
    const DWORD pathLength = GetModuleFileNameW(mod, path, ARRAYSIZE(path));
    if (pathLength == 0u || pathLength >= ARRAYSIZE(path)) return false;

    if (!SameGameDirectoryFile(game, path, moduleName) || !VerifyFileSha256(path, expectedSha)) return false;

    const unsigned base = reinterpret_cast<unsigned>(mod);
    if (!base) return false;
    *outBase = base;
    return true;
}

bool VerifyLocalPlatformImage(unsigned* outBase, AlignedPatchSlot (&outSlots)[kTotalSlotCount]) {
    unsigned base = 0u;
    if (!VerifyLocalGameModule(kPlatformDll, kPlatformSha, &base)) return false;
    if (kPlatformHwndGlobalRva > UINT_MAX - 4u || base > UINT_MAX - (kPlatformHwndGlobalRva + 4u))
        return false;

    BuildAllSlots(base, outSlots);
    if (!VerifyPlatformPinsWithReader(base, outSlots, ReadBytesLocal)) return false;

    *outBase = base;
    return true;
}

bool VerifyLocalSpoogeImage(unsigned* outBase) {
    unsigned base = 0u;
    if (!VerifyLocalGameModule(kSpoogeDll, kSpoogeSha, &base)) return false;
    if (!VerifySpoogePinsWithReader(base, ReadBytesLocal)) return false;

    *outBase = base;
    return true;
}

bool CasPatchWordLocal(unsigned va, const unsigned char (&fromBytes)[4], const unsigned char (&toBytes)[4],
                       bool idempotent) {
    if ((va & 3u) != 0u || !native_memory::PageCovers(va, 4u)) return false;
    const LONG expectedWord = WordFromBytes(fromBytes);
    const LONG replacementWord = WordFromBytes(toBytes);

    void* const target = reinterpret_cast<void*>(va);
    DWORD oldProtect = 0u;
    if (!VirtualProtect(target, 4u, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;

    const LONG previous = InterlockedCompareExchange(
        reinterpret_cast<volatile LONG*>(target), replacementWord, expectedWord);
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), target, 4u);
    DWORD ignoredProtect = 0u;
    (void)VirtualProtect(target, 4u, oldProtect, &ignoredProtect);
    return (previous == expectedWord || (idempotent && previous == replacementWord)) && flushed != FALSE;
}

void RollbackSlotsLocal(unsigned base, const AlignedPatchSlot* slots, unsigned count) {
    while (count > 0u) {
        --count;
        (void)CasPatchWordLocal(base + slots[count].rva, slots[count].replacement, slots[count].expected, true);
    }
}

bool PatchSlotsLocal(unsigned base, const AlignedPatchSlot* slots, unsigned count) {
    for (unsigned i = 0u; i < count; ++i) {
        if (!CasPatchWordLocal(base + slots[i].rva, slots[i].expected, slots[i].replacement, true)) {
            RollbackSlotsLocal(base, slots, i);
            return false;
        }
    }
    return true;
}

void RollbackSlotsWithOps(const BackgroundFocusGuardPatchOps& ops, unsigned base,
                          const AlignedPatchSlot* slots, const bool* modified, unsigned count) {
    while (count > 0u) {
        --count;
        if (!modified[count]) continue;
        if (slots[count].rva > UINT_MAX - 4u || base > UINT_MAX - (slots[count].rva + 4u)) continue;
        ops.rollback_word(ops.context, base + slots[count].rva, slots[count].replacement, slots[count].expected);
    }
}

bool PatchSlotsWithOps(const BackgroundFocusGuardPatchOps& ops, unsigned base,
                       const AlignedPatchSlot* slots, bool* modified, unsigned count) {
    for (unsigned i = 0u; i < count; ++i) {
        if (slots[i].rva > UINT_MAX - 4u || base > UINT_MAX - (slots[i].rva + 4u) ||
            !ops.patch_word(ops.context, base + slots[i].rva, slots[i].expected, slots[i].replacement, &modified[i])) {
            RollbackSlotsWithOps(ops, base, slots, modified, i);
            return false;
        }
    }
    return true;
}

} // namespace

bool CommandLineHasBackgroundFlag(const wchar_t* command_line) {
    if (!command_line || !*command_line) return false;
    const wchar_t* cursor = command_line;
    unsigned tokenIndex = 0u;
    while (*cursor) {
        while (*cursor == L' ' || *cursor == L'\t') ++cursor;
        if (!*cursor) break;

        wchar_t token[32] = {};
        unsigned length = 0u;
        bool overflow = false;
        bool inQuotes = false;

        while (*cursor) {
            if (!inQuotes && (*cursor == L' ' || *cursor == L'\t')) break;
            if (*cursor == L'\\') {
                unsigned slashes = 0u;
                while (*cursor == L'\\') {
                    ++slashes;
                    ++cursor;
                }
                if (*cursor == L'"') {
                    const unsigned emit = slashes / 2u;
                    for (unsigned i = 0u; i < emit; ++i) {
                        if (length + 1u < ARRAYSIZE(token)) token[length++] = L'\\';
                        else overflow = true;
                    }
                    if ((slashes & 1u) != 0u) {
                        if (length + 1u < ARRAYSIZE(token)) token[length++] = L'"';
                        else overflow = true;
                        ++cursor;
                    } else {
                        inQuotes = !inQuotes;
                        ++cursor;
                    }
                } else {
                    for (unsigned i = 0u; i < slashes; ++i) {
                        if (length + 1u < ARRAYSIZE(token)) token[length++] = L'\\';
                        else overflow = true;
                    }
                }
                continue;
            }
            if (*cursor == L'"') {
                inQuotes = !inQuotes;
                ++cursor;
                continue;
            }
            if (length + 1u < ARRAYSIZE(token)) token[length++] = *cursor;
            else overflow = true;
            ++cursor;
        }

        if (tokenIndex > 0u && !overflow) {
            token[length] = L'\0';
            if (_wcsicmp(token, kBackgroundFlag) == 0) return true;
        }
        ++tokenIndex;
    }
    return false;
}

bool ApplyBackgroundFocusGuardWithOps(const wchar_t* platform_path, unsigned platform_base,
                                      const wchar_t* spooge_path, unsigned spooge_base,
                                      const BackgroundFocusGuardPatchOps& ops) {
    if (!platform_path || !*platform_path || !spooge_path || !*spooge_path ||
        platform_base == 0u || spooge_base == 0u ||
        !ops.read_bytes || !ops.patch_word || !ops.rollback_word) {
        return false;
    }
    if (kPlatformHwndGlobalRva > UINT_MAX - 4u ||
        platform_base > UINT_MAX - (kPlatformHwndGlobalRva + 4u)) {
        return false;
    }
    if (!VerifyFileSha256(platform_path, kPlatformSha) ||
        !VerifyFileSha256(spooge_path, kSpoogeSha)) {
        return false;
    }

    AlignedPatchSlot slots[kTotalSlotCount] = {};
    BuildAllSlots(platform_base, slots);
    auto readFn = [&ops](unsigned base, unsigned rva, unsigned len, unsigned char* buf) {
        return ops.read_bytes(ops.context, base, rva, len, buf);
    };
    if (!VerifyPlatformPinsWithReader(platform_base, slots, readFn) ||
        !VerifySpoogePinsWithReader(spooge_base, readFn)) {
        return false;
    }

    bool modifiedPlatform[kTotalSlotCount] = {};
    bool modifiedSpooge[kSpoogeSlotCount] = {};
    if (!PatchSlotsWithOps(ops, platform_base, slots, modifiedPlatform, kTotalSlotCount)) {
        return false;
    }
    if (!PatchSlotsWithOps(ops, spooge_base, kSpoogePatchSlots, modifiedSpooge, kSpoogeSlotCount)) {
        RollbackSlotsWithOps(ops, platform_base, slots, modifiedPlatform, kTotalSlotCount);
        return false;
    }
    return true;
}

bool InstallBackgroundFocusGuard() {
    if (!CommandLineHasBackgroundFlag(GetCommandLineW())) return false;
    if (InterlockedCompareExchange(&g_guardState, 0L, 0L) == 2L) return true;
    if (!AcquireGuardTransition(0L)) return InterlockedCompareExchange(&g_guardState, 0L, 0L) == 2L;

    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&InstallBackgroundFocusGuard), &self)) {
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }

    unsigned platformBase = 0u;
    unsigned spoogeBase = 0u;
    AlignedPatchSlot slots[kTotalSlotCount] = {};
    if (!VerifyLocalPlatformImage(&platformBase, slots) ||
        !VerifyLocalSpoogeImage(&spoogeBase)) {
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }

    if (!PatchSlotsLocal(platformBase, slots, kTotalSlotCount)) {
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }
    if (!PatchSlotsLocal(spoogeBase, kSpoogePatchSlots, kSpoogeSlotCount)) {
        RollbackSlotsLocal(platformBase, slots, kTotalSlotCount);
        InterlockedExchange(&g_guardState, 0L);
        return false;
    }

    g_patchedPlatformBase = platformBase;
    g_patchedSpoogeBase = spoogeBase;
    InterlockedExchange(&g_guardState, 2L);
    return true;
}

void RestoreBackgroundFocusGuard() {
    if (InterlockedCompareExchange(&g_guardState, 0L, 0L) != 2L) return;
    if (!AcquireGuardTransition(2L)) return;

    const unsigned spoogeBase = g_patchedSpoogeBase;
    if (spoogeBase) {
        RollbackSlotsLocal(spoogeBase, kSpoogePatchSlots, kSpoogeSlotCount);
    }
    const unsigned platformBase = g_patchedPlatformBase;
    if (platformBase) {
        AlignedPatchSlot slots[kTotalSlotCount] = {};
        BuildAllSlots(platformBase, slots);
        RollbackSlotsLocal(platformBase, slots, kTotalSlotCount);
    }
    g_patchedSpoogeBase = 0u;
    g_patchedPlatformBase = 0u;
    InterlockedExchange(&g_guardState, 0L);
}

bool BackgroundFocusGuardInstalled() {
    return InterlockedCompareExchange(&g_guardState, 0L, 0L) == 2L;
}

} // namespace dow2
} // namespace lss