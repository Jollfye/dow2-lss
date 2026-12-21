#ifndef LSS_DOW2_NATIVE_MEMORY_GUARD_H
#define LSS_DOW2_NATIVE_MEMORY_GUARD_H

#include <windows.h>
#include <limits.h>

// Check native addresses before access. Page and range checks serve callers
// with different bounds. Writable pages have a stricter protection requirement.
namespace lss { namespace dow2 { namespace native_memory {

inline bool PageExecutableInImage(unsigned va, unsigned imageBase) {
    MEMORY_BASIC_INFORMATION page;
    return va && imageBase && VirtualQuery(reinterpret_cast<const void*>(va), &page, sizeof(page)) &&
        page.State == MEM_COMMIT && page.Type == MEM_IMAGE &&
        page.AllocationBase == reinterpret_cast<const void*>(imageBase) &&
        !(page.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
        (page.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY));
}

inline bool RangeReadable(unsigned address, unsigned bytes) {
    if (!address || !bytes || bytes - 1u > UINT_MAX - address) return false;
    while (bytes) {
        MEMORY_BASIC_INFORMATION page;
        if (VirtualQuery(reinterpret_cast<const void*>(address), &page, sizeof(page)) != sizeof(page) ||
            page.State != MEM_COMMIT || (page.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        const auto offset = static_cast<ULONG_PTR>(address) - reinterpret_cast<ULONG_PTR>(page.BaseAddress);
        if (offset >= page.RegionSize) return false;
        const auto available = page.RegionSize - offset;
        if (available >= bytes) return true;
        address += static_cast<unsigned>(available);
        bytes -= static_cast<unsigned>(available);
    }
    return true;
}

inline bool PageProtectMatches(unsigned va, unsigned len, DWORD allowedMask) {
    if (!va || !len || len - 1u > UINT_MAX - va) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<const void*>(va), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mbi.Protect & allowedMask)) return false;
    const ULONG_PTR base = reinterpret_cast<ULONG_PTR>(mbi.BaseAddress);
    const ULONG_PTR addr = static_cast<ULONG_PTR>(va);
    return addr >= base && (addr - base) <= mbi.RegionSize && len <= mbi.RegionSize - (addr - base);
}

inline bool PageCovers(unsigned va, unsigned len) {
    return PageProtectMatches(
        va, len,
        PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
            PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

inline bool PageWritable(unsigned va, unsigned len) {
    return PageProtectMatches(
        va, len,
        PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

inline bool ReadNativeWord(unsigned address, unsigned* value) {
    if (!value || !native_memory::RangeReadable(address, sizeof(*value))) return false;
    *value = *reinterpret_cast<const unsigned*>(address);
    return true;
}

inline bool ReadU32(unsigned va, unsigned* out) {
    if (!PageCovers(va, 4)) return false;
    *out = *(const unsigned*)va;
    return true;
}

inline bool ReadU8(unsigned va, unsigned char* out) {
    if (!PageCovers(va, 1)) return false;
    *out = *(const unsigned char*)va;
    return true;
}

inline bool CopyCString(unsigned address, char* out, unsigned capacity, bool allowEmpty = false) {
    if (!address || !out || capacity < 2u || address > UINT_MAX - capacity) {
        if (out && capacity) out[0] = '\0';
        return false;
    }
    unsigned copied = 0u;
    unsigned cursor = address;
    while (copied < capacity) {
        MEMORY_BASIC_INFORMATION page;
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &page, sizeof(page)) != sizeof(page) ||
            page.State != MEM_COMMIT || (page.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 ||
            !(page.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
            out[0] = '\0';
            return false;
        }
        const auto base = reinterpret_cast<ULONG_PTR>(page.BaseAddress);
        const auto pos = static_cast<ULONG_PTR>(cursor);
        if (pos < base || pos - base >= page.RegionSize) {
            out[0] = '\0';
            return false;
        }
        const unsigned avail = static_cast<unsigned>(page.RegionSize - (pos - base));
        const unsigned room = capacity - copied;
        const unsigned step = avail < room ? avail : room;
        const char* src = reinterpret_cast<const char*>(cursor);
        for (unsigned i = 0u; i < step; ++i) {
            const char ch = src[i];
            out[copied + i] = ch;
            if (ch == '\0') return allowEmpty || (copied + i) != 0u;
        }
        copied += step;
        cursor += step;
    }
    out[capacity - 1u] = '\0';
    return false;
}

inline bool CopyWideString(unsigned address, wchar_t* out, unsigned capacity, bool allowEmpty = false) {
    if (!address || !out || capacity < 2u || capacity > UINT_MAX / static_cast<unsigned>(sizeof(wchar_t)) ||
        address > UINT_MAX - capacity * static_cast<unsigned>(sizeof(wchar_t))) {
        if (out && capacity) out[0] = L'\0';
        return false;
    }
    unsigned copied = 0u;
    unsigned cursor = address;
    while (copied < capacity) {
        MEMORY_BASIC_INFORMATION page;
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &page, sizeof(page)) != sizeof(page) ||
            page.State != MEM_COMMIT || (page.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 ||
            !(page.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
            out[0] = L'\0';
            return false;
        }
        const auto base = reinterpret_cast<ULONG_PTR>(page.BaseAddress);
        const auto pos = static_cast<ULONG_PTR>(cursor);
        if (pos < base || pos - base >= page.RegionSize) {
            out[0] = L'\0';
            return false;
        }
        const unsigned availBytes = static_cast<unsigned>(page.RegionSize - (pos - base));
        const unsigned availUnits = availBytes / static_cast<unsigned>(sizeof(wchar_t));
        if (!availUnits) {
            if (!RangeReadable(cursor, sizeof(wchar_t))) {
                out[0] = L'\0';
                return false;
            }
            const wchar_t ch = *reinterpret_cast<const wchar_t*>(cursor);
            out[copied] = ch;
            if (ch == L'\0') return allowEmpty || copied != 0u;
            ++copied;
            cursor += static_cast<unsigned>(sizeof(wchar_t));
            continue;
        }
        const unsigned room = capacity - copied;
        const unsigned step = availUnits < room ? availUnits : room;
        const wchar_t* src = reinterpret_cast<const wchar_t*>(cursor);
        for (unsigned i = 0u; i < step; ++i) {
            const wchar_t ch = src[i];
            out[copied + i] = ch;
            if (ch == L'\0') return allowEmpty || (copied + i) != 0u;
        }
        copied += step;
        cursor += step * static_cast<unsigned>(sizeof(wchar_t));
    }
    out[capacity - 1u] = L'\0';
    return false;
}

} } } // namespace lss::dow2::native_memory

#endif
