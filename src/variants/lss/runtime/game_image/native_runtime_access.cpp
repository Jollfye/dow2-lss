#include "native_runtime_access.h"

#include <string.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"
#include "../../../../adapters/dow2/ui/localization/native_localizer.h"
#include "../../../../utils/windows_sha256.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "native_game_image.h"
#include "native_read_failure.h"

namespace lss::ui {

using lss::dow2::NativeLocalizer;

bool g_installed = false;
unsigned g_stubVa = 0u;
void* g_stubMem = nullptr;
extern DWORD g_engineThreadId;

DWORD NativeEngineThreadId() {
    return g_engineThreadId;
}

bool BuildNativeAiStageDetour(unsigned char* out, unsigned stubVa, unsigned handlerVa,
                              const unsigned char* stolen, unsigned stolenLen,
                              unsigned resumeVa, bool consumesWhenNonzero,
                              bool replayBeforeHandler) {
    if (!out || !stolen || stolenLen == 0u || stolenLen > 8u ||
        (replayBeforeHandler && consumesWhenNonzero)) return false;
    for (unsigned i = 0u; i < 128u; ++i) out[i] = 0xCCu;
    unsigned n = 0u;
    if (replayBeforeHandler)
        for (unsigned i = 0u; i < stolenLen; ++i) out[n++] = stolen[i];
    out[n++] = 0x9Cu; out[n++] = 0x60u;                         // pushfd; pushad
    out[n++] = 0x8Bu; out[n++] = 0xC4u;                         // mov eax,esp (saved frame)
    out[n++] = 0x81u; out[n++] = 0xECu; out[n++] = 0x10u;       // sub esp,528
    out[n++] = 0x02u; out[n++] = 0x00u; out[n++] = 0x00u;
    out[n++] = 0x83u; out[n++] = 0xE4u; out[n++] = 0xF0u;       // and esp,-16
    out[n++] = 0x89u; out[n++] = 0x84u; out[n++] = 0x24u;       // mov [esp+512],eax
    out[n++] = 0x00u; out[n++] = 0x02u; out[n++] = 0x00u; out[n++] = 0x00u;
    out[n++] = 0x0Fu; out[n++] = 0xAEu; out[n++] = 0x04u; out[n++] = 0x24u; // fxsave [esp]
    out[n++] = 0x50u;                                           // push eax
    out[n++] = 0xE8u;
    const unsigned callDispAt = n;
    n += 4u;
    out[n++] = 0x83u; out[n++] = 0xC4u; out[n++] = 0x04u;       // add esp,4
    unsigned branchDispAt = 0u;
    if (consumesWhenNonzero) {
        out[n++] = 0x85u; out[n++] = 0xC0u;                     // test eax,eax
        out[n++] = 0x0Fu; out[n++] = 0x85u;                     // jnz consume
        branchDispAt = n;
        n += 4u;
    }
    const unsigned hostRestoreAt = n;
    out[n++] = 0x0Fu; out[n++] = 0xAEu; out[n++] = 0x0Cu; out[n++] = 0x24u; // fxrstor
    out[n++] = 0x8Bu; out[n++] = 0xA4u; out[n++] = 0x24u;       // mov esp,[esp+512]
    out[n++] = 0x00u; out[n++] = 0x02u; out[n++] = 0x00u; out[n++] = 0x00u;
    out[n++] = 0x61u; out[n++] = 0x9Du;                         // popad; popfd
    if (!replayBeforeHandler)
        for (unsigned i = 0u; i < stolenLen; ++i) out[n++] = stolen[i];
    out[n++] = 0xE9u;
    const unsigned resumeDispAt = n;
    n += 4u;
    unsigned consumeAt = 0u;
    if (consumesWhenNonzero) {
        consumeAt = n;
        out[n++] = 0x0Fu; out[n++] = 0xAEu; out[n++] = 0x0Cu; out[n++] = 0x24u;
        out[n++] = 0x8Bu; out[n++] = 0xA4u; out[n++] = 0x24u;
        out[n++] = 0x00u; out[n++] = 0x02u; out[n++] = 0x00u; out[n++] = 0x00u;
        out[n++] = 0x61u; out[n++] = 0x9Du;
        out[n++] = 0xC2u; out[n++] = 0x04u; out[n++] = 0x00u; // ret 4
    }
    if (n > 128u || !FitsRel32(stubVa + callDispAt, handlerVa) ||
        !FitsRel32(stubVa + resumeDispAt, resumeVa)) return false;
    const unsigned callRel = (unsigned)(int)((long long)handlerVa -
                                              (long long)(stubVa + callDispAt + 4u));
    const unsigned resumeRel = (unsigned)(int)((long long)resumeVa -
                                                (long long)(stubVa + resumeDispAt + 4u));
    for (unsigned i = 0u; i < 4u; ++i) {
        out[callDispAt + i] = (unsigned char)((callRel >> (8u * i)) & 0xFFu);
        out[resumeDispAt + i] = (unsigned char)((resumeRel >> (8u * i)) & 0xFFu);
    }
    if (consumesWhenNonzero) {
        const unsigned branchRel = (unsigned)(int)((long long)(stubVa + consumeAt) -
                                                    (long long)(stubVa + branchDispAt + 4u));
        for (unsigned i = 0u; i < 4u; ++i)
            out[branchDispAt + i] = (unsigned char)((branchRel >> (8u * i)) & 0xFFu);
    }
    (void)hostRestoreAt;
    return true;
}

void BuildNativeSitePatch(unsigned char* patch, unsigned patchLen,
                          unsigned siteVa, unsigned stubVa) {
    if (!patch || patchLen < 5u) return;
    memset(patch, 0x90, patchLen);
    patch[0] = 0xE9u;
    const unsigned rel = (unsigned)(int)((long long)stubVa - (long long)(siteVa + 5u));
    for (unsigned i = 0u; i < 4u; ++i)
        patch[1u + i] = (unsigned char)((rel >> (8u * i)) & 0xFFu);
}

bool ReadNativeHookArena(NativeHookArena& arena) {
    if (NativeRuntimeUsesSyntheticEngine() || !NativeInstalledGameImageMatches() ||
        !g_stubMem || !StubPageOurs(g_stubVa, kStubPageBytes)) return false;
    arena = {g_stubVa, static_cast<unsigned char*>(g_stubMem)};
    return true;
}

static constexpr unsigned kTestWindowLenMax = 256u;
TestWindow g_testWindows[kTestWindowMax];
unsigned g_testWindowCount = 0u;

void TestWindowReset() { g_testWindowCount = 0u; }
bool TestWindowAdd(unsigned va, const unsigned char* bytes, unsigned len) {
    if (!bytes || len == 0u || len > kTestWindowLenMax) return false;
    for (unsigned i = 0; i < g_testWindowCount; ++i) {
        if (g_testWindows[i].va == va && g_testWindows[i].len == len) {
            g_testWindows[i].bytes = bytes;
            return true;
        }
    }
    if (g_testWindowCount >= kTestWindowMax) return false;
    g_testWindows[g_testWindowCount].va = va;
    g_testWindows[g_testWindowCount].bytes = bytes;
    g_testWindows[g_testWindowCount].len = len;
    g_testWindowCount++;
    return true;
}
static const unsigned char* TestWindowAt(unsigned va, unsigned len) {
    for (unsigned i = 0; i < g_testWindowCount; ++i)
        if (g_testWindows[i].va == va && g_testWindows[i].len == len) return g_testWindows[i].bytes;
    return 0;
}
bool WindowMatches(unsigned va, const unsigned char* want, unsigned len) {
    const unsigned char* t = TestWindowAt(va, len);
    if (t) { for (unsigned i = 0; i < len; ++i) if (t[i] != want[i]) return false; return true; }
    return BytesMatch(va, want, len);
}
bool ReadableRange(unsigned va, unsigned len) {
    return lss::dow2::native_memory::RangeReadable(va, len);
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    if (!ReadableRange(va, len)) return false;
    const unsigned char* p = (const unsigned char*)va;
    for (unsigned i = 0; i < len; ++i) if (p[i] != want[i]) return false;
    return true;
}

static bool StringAtEquals(unsigned va, const char* want) {
    if (!ReadableRange(va, (unsigned)lstrlenA(want) + 1u)) return false;
    return lstrcmpA((const char*)va, want) == 0;
}

// Synthetic install checks supply pinned string literals through the same reader.
bool WindowStringEquals(unsigned va, const char* want) {
    const unsigned len = (unsigned)lstrlenA(want) + 1u;
    const unsigned char* t = TestWindowAt(va, len);
    if (t) {
        for (unsigned i = 0; i < len; ++i)
            if (t[i] != (unsigned char)want[i]) return false;
        return true;
    }
    return StringAtEquals(va, want);
}

bool ExecutableRange(unsigned va, unsigned len) {
    if (va == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (!(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY))) return false;
    return ReadableRange(va, len);
}

bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(dst, src, len);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    DWORD back = 0;
    VirtualProtect(dst, len, old, &back);
    return true;
}

unsigned HexBytes(const unsigned char* p, unsigned len, char* out, unsigned cap) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!lss::runtime::LastStandDiagnostics().ShouldLog()) {
        if (out && cap) out[0] = '\0';
        return 0u;
    }
#endif
    static const char* hex = "0123456789ABCDEF";
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 3u < cap; ++i) {
        out[n++] = hex[(p[i] >> 4) & 0xF];
        out[n++] = hex[p[i] & 0xF];
        if (i + 1u < len) out[n++] = ' ';
    }
    out[n] = '\0';
    return n;
}

bool WindowRead(unsigned va, unsigned char* out, unsigned len) {
    if (!out || len == 0u) return false;
    const unsigned char* t = TestWindowAt(va, len);
    if (t) { for (unsigned i = 0; i < len; ++i) out[i] = t[i]; return true; }
    if (!ReadableRange(va, len)) return false;
    const unsigned char* p = (const unsigned char*)va;
    for (unsigned i = 0; i < len; ++i) out[i] = p[i];
    return true;
}

const char* PinStateName(unsigned st) {
    switch (st) {
        case kPinEngine:    return "engine";
        case kPinTaken:     return "taken";
        case kPinJumpBad:   return "jump-unusable";
        case kPinForeign:   return "foreign";
        default:            return "unclassified";
    }
}

unsigned ClassifyPinnedWindow(unsigned va, unsigned len, const unsigned char* want, unsigned wantLen,
                              unsigned* targetOut) {
    if (targetOut) *targetOut = 0u;
    if (!want || wantLen == 0u || len != wantLen) return kPinForeign;
    unsigned char got[8];
    if (len > sizeof(got)) return kPinForeign;
    if (!WindowRead(va, got, len)) return kPinForeign;
    bool same = true;
    for (unsigned i = 0; i < len; ++i) if (got[i] != want[i]) same = false;
    if (same) return kPinEngine;
    if (len != 5u || got[0] != kJumpOp) return kPinForeign;
    const unsigned rel = (unsigned)got[1] | ((unsigned)got[2] << 8) |
                         ((unsigned)got[3] << 16) | ((unsigned)got[4] << 24);
    const unsigned target = va + len + rel;
    if (!ExecutableRange(target, 1u)) return kPinJumpBad;
    if (targetOut) *targetOut = target;
    return kPinTaken;
}

bool NativeUiOutputWritable(unsigned address, unsigned bytes, NativeReadFailure* failure) {
    if (!address) return RefuseNativeRead(failure, "writable_address_null", bytes);
    if (address > 0xFFFFFFFFu - bytes)
        return RefuseNativeRead(failure, "writable_address_overflow", address, bytes);
    if (!bytes) return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)(ULONG_PTR)address, &mbi, sizeof(mbi)) != sizeof(mbi))
        return RefuseNativeRead(failure, "writable_query", address, bytes);
    if (mbi.State != MEM_COMMIT)
        return RefuseNativeRead(failure, "writable_state", mbi.State, MEM_COMMIT, address);
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        return RefuseNativeRead(failure, "writable_guard_or_noaccess", mbi.Protect, 0u, address);
    const DWORD protection = mbi.Protect & 0xFFu;
    if (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY &&
        protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY)
        return RefuseNativeRead(failure, "writable_protection", protection, mbi.Protect, address);
    const ULONG_PTR begin = (ULONG_PTR)mbi.BaseAddress;
    const ULONG_PTR end = begin + mbi.RegionSize;
    if (end < begin) return RefuseNativeRead(failure, "writable_region_overflow", (unsigned)begin, (unsigned)end);
    if ((ULONG_PTR)address < begin) return RefuseNativeRead(failure, "writable_before_region", address, (unsigned)begin);
    if ((ULONG_PTR)address >= end) return RefuseNativeRead(failure, "writable_after_region", address, (unsigned)end);
    if (bytes > end - (ULONG_PTR)address)
        return RefuseNativeRead(failure, "writable_region_length", bytes, (unsigned)(end - address), address);
    return true;
}

bool CopyNativeFsCommandText(unsigned source, char* out, unsigned capacity) {
    if (!out || capacity < 2u) return false;
    out[0] = '\0';
    if (!source || source > 0xFFFFFFFFu - capacity) return false;
    unsigned copied = 0u;
    unsigned cursor = source;
    while (copied + 1u < capacity) {
        MEMORY_BASIC_INFORMATION page;
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &page, sizeof(page)) != sizeof(page) ||
            page.State != MEM_COMMIT || (page.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 ||
            !(page.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
            out[copied] = '\0';
            return false;
        }
        const auto base = reinterpret_cast<ULONG_PTR>(page.BaseAddress);
        const auto pos = static_cast<ULONG_PTR>(cursor);
        if (pos < base || pos - base >= page.RegionSize) {
            out[copied] = '\0';
            return false;
        }
        const unsigned avail = static_cast<unsigned>(page.RegionSize - (pos - base));
        const unsigned room = (capacity - 1u) - copied;
        const unsigned step = avail < room ? avail : room;
        const unsigned char* src = reinterpret_cast<const unsigned char*>(static_cast<ULONG_PTR>(cursor));
        for (unsigned i = 0u; i < step; ++i) {
            const unsigned char c = src[i];
            if (c == 0u) {
                out[copied + i] = '\0';
                return true;
            }
            out[copied + i] = c >= 0x20u && c <= 0x7Eu ? static_cast<char>(c) : '?';
        }
        copied += step;
        cursor += step;
    }
    out[capacity - 1u] = '\0';
    return false;
}

bool ReadNativeU32(unsigned va, unsigned* out) {
    if (!out || !ReadableRange(va, sizeof(unsigned))) return false;
    *out = *(const unsigned*)va;
    return true;
}

bool Sha256FileHex(const char* path, char* out, unsigned cap) {
    if (!path || !out || cap < kSha256HexLen + 1u) return false;
    out[0] = '\0';
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool ok = Sha256HexOfFile(file, out);
    CloseHandle(file);
    return ok;
}

#if defined(LSS_UNIFIED_RUNTIME)
// Hash the exact loaded auxiliary module via its Windows Unicode path. This is
// independent of the verified main EXE proof and keeps each DLL's own pin.
bool Sha256LoadedModule(HMODULE module, char* out, unsigned cap) {
    if (!module || !out || cap < kSha256HexLen + 1u) return false;
    out[0] = '\0';
    wchar_t path[1024];
    const DWORD length = GetModuleFileNameW(module, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (!length || length >= sizeof(path) / sizeof(path[0])) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool ok = Sha256HexOfFile(file, out);
    CloseHandle(file);
    return ok;
}
#endif

bool ResolveNativeLocalizer(NativeLocalizer* api, NativeReadFailure* failure) {
    if (!api) return RefuseNativeRead(failure, "localizer_output");
    memset(api, 0, sizeof(*api));
    HMODULE module = GetModuleHandleA("Localizer.dll");
    if (!module) return RefuseNativeRead(failure, "localizer_module");
    char hash[kSha256HexLen + 1u] = {};
#if defined(LSS_UNIFIED_RUNTIME)
    if (!Sha256LoadedModule(module, hash, sizeof(hash)))
        return RefuseNativeRead(failure, "localizer_hash_read");
#else
    char path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameA(module, path, sizeof(path));
    if (!length) return RefuseNativeRead(failure, "localizer_path_read");
    if (length >= sizeof(path))
        return RefuseNativeRead(failure, "localizer_path_length", length, sizeof(path));
    if (!Sha256FileHex(path, hash, sizeof(hash)))
        return RefuseNativeRead(failure, "localizer_hash_read");
#endif
    if (lstrcmpiA(hash, LSS_SUPPORTED_LOCALIZER_SHA256) != 0)
        return RefuseNativeRead(failure, "localizer_hash_mismatch");
    const unsigned slots[4] = { 0x00F87550u, 0x00F87510u, 0x00F874C8u, 0x00F874E4u };
    const char* names[4] = { NativeLocalizer::kConstructExport, NativeLocalizer::kDestroyExport,
                             NativeLocalizer::kTextExport, NativeLocalizer::kLookupExport };
    unsigned targets[4] = {};
    for (unsigned i = 0u; i < 4u; ++i) {
        const unsigned slot = NativeRuntimeVa(slots[i]);
        const FARPROC resolved = GetProcAddress(module, names[i]);
        if (!resolved) return RefuseNativeRead(failure, "localizer_export", 0u, 0u, i);
        if (!ReadNativeU32(slot, &targets[i]))
            return RefuseNativeRead(failure, "localizer_import_unreadable", slot, 0u, i);
        if (targets[i] != (unsigned)(ULONG_PTR)resolved)
            return RefuseNativeRead(failure, "localizer_import_target", targets[i],
                                            (unsigned)(ULONG_PTR)resolved, i);
        if (!ExecutableRange(targets[i], 1u))
            return RefuseNativeRead(failure, "localizer_import_nonexecutable", targets[i], 0u, i);
    }
    api->construct = reinterpret_cast<NativeLocalizer::Construct>(targets[0]);
    api->destroy = reinterpret_cast<NativeLocalizer::Destroy>(targets[1]);
    api->cstr = reinterpret_cast<NativeLocalizer::Text>(targets[2]);
    api->lookup = reinterpret_cast<NativeLocalizer::Lookup>(targets[3]);
    api->readable = &ReadableRange;
    return true;
}

}  // namespace lss::ui
