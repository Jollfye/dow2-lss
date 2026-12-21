// Guarded, read-only memory access.
//
// MinGW/GCC has no __try/__except on x86, so every read of live game memory is
// validated with VirtualQuery first. The game-state telemetry never writes to game memory:
// the only thing it ever modifies is the code bytes at its own hook sites, and
// only after the expected bytes have been verified.

#ifndef LSS_GAME_STATE_SAFE_MEM_H
#define LSS_GAME_STATE_SAFE_MEM_H

#include <windows.h>

namespace lss::game_state {

typedef unsigned int u32;

inline bool IsReadableRange(unsigned long addr, unsigned size) {
    if (addr == 0) return false;
    unsigned long cur = addr;
    unsigned long end = addr + size;
    if (end < addr) return false;               // wrap-around
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery((LPCVOID)(ULONG_PTR)cur, &mbi, sizeof(mbi)) != sizeof(mbi))
            return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        DWORD base = mbi.Protect & 0xffu;
        if (base != PAGE_READONLY && base != PAGE_READWRITE &&
            base != PAGE_WRITECOPY && base != PAGE_EXECUTE_READ &&
            base != PAGE_EXECUTE_READWRITE && base != PAGE_EXECUTE_WRITECOPY)
            return false;
        unsigned long regionEnd =
            (unsigned long)(ULONG_PTR)mbi.BaseAddress + (unsigned long)mbi.RegionSize;
        if (regionEnd <= cur) return false;     // no forward progress
        cur = regionEnd;
    }
    return true;
}

inline bool ReadU32(unsigned long addr, u32* out) {
    if (!IsReadableRange(addr, 4)) return false;
    *out = *(volatile u32*)(ULONG_PTR)addr;
    return true;
}

inline bool ReadU8(unsigned long addr, unsigned char* out) {
    if (!IsReadableRange(addr, 1)) return false;
    *out = *(volatile unsigned char*)(ULONG_PTR)addr;
    return true;
}

inline bool ReadI32(unsigned long addr, int* out) {
    u32 v;
    if (!ReadU32(addr, &v)) return false;
    *out = (int)v;
    return true;
}

// Read raw bytes for logging (used at install time to report what was found).
inline bool ReadBytes(unsigned long addr, unsigned char* dst, unsigned n) {
    if (!IsReadableRange(addr, n)) return false;
    const volatile unsigned char* p = (const volatile unsigned char*)(ULONG_PTR)addr;
    for (unsigned i = 0; i < n; ++i) dst[i] = p[i];
    return true;
}

} // namespace lss::game_state

#endif // LSS_GAME_STATE_SAFE_MEM_H
