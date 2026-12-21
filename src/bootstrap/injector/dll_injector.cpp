// Injection: load one DLL into an already-verified 32-bit target process.
//
// Technique: CreateRemoteThread(target, LoadLibraryA, "C:\...\dll").
// LoadLibraryA is resolved *in the target* through three routes, tried in order:
//
//   A. the same absolute address, proven by comparing the function's first bytes;
//   B. the module that implements it in THIS process (kernel32 may forward to
//      KernelBase), found by name in the target, with the module image and the
//      function prologue compared byte-for-byte;
//   C. **the target's own export directory**: the export data directory, the name
//      table, the ordinal table and the address table are read out of the target
//      and the function is looked up there. This is the structural route, and it
//      is the one that works once something inside the game has inline-hooked
//      LoadLibraryA - a state that has been observed against DOW2.exe (the
//      prologue then differs, and routes A and B refuse by design).
//
// Route C calls whatever the target's LoadLibraryA entry point is: if a third
// party has hooked it, the hook wraps the real function, which is exactly what a
// normal in-process LoadLibrary call would go through. Nothing is injected unless
// one of the three routes produces an address.
//
// Every failure is classified (InjectOutcome), not just described. The retry
// decision is made on the class - never on the text - and the class is printed
// with the reason, so "the target is gone", "the site is not this build" and
// "not ready yet" can never be confused with one another.

#include "loader.h"

#include <psapi.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

namespace obl {

namespace {

struct ModRef {
    unsigned long base;
    unsigned long size;
    char          name[64];
};

// Finds which module of *this* process contains `addr`. Uses PSAPI for the same
// reason the rest of the loader does: Toolhelp module snapshots are not always
// permitted in this environment.
bool FindContainingModule(const void* addr, ModRef* out) {
    HMODULE mods[1024];
    DWORD need = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &need)) return false;
    DWORD count = need / sizeof(HMODULE);
    if (count > 1024) count = 1024;

    unsigned long a = (unsigned long)(ULONG_PTR)addr;
    for (DWORD i = 0; i < count; ++i) {
        MODULEINFO mi;
        ZeroMemory(&mi, sizeof(mi));
        if (!GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi))) continue;
        unsigned long b = (unsigned long)(ULONG_PTR)mi.lpBaseOfDll;
        if (a >= b && a < b + (unsigned long)mi.SizeOfImage) {
            out->base = b;
            out->size = (unsigned long)mi.SizeOfImage;
            const DWORD length = GetModuleBaseNameA(GetCurrentProcess(), mods[i],
                                                     out->name, sizeof(out->name));
            return length && length < sizeof(out->name) - 1u;
        }
    }
    return false;
}

void SetReason(char* out, unsigned cap, const char* text, unsigned long extra) {
    if (!out || !cap) return;
    unsigned n = 0;
    while (text[n] && n + 1 < cap) { out[n] = text[n]; ++n; }
    if (extra != 0xFFFFFFFFul && n + 16 < cap) {
        const char* hex = "0123456789ABCDEF";
        out[n++] = ' ';
        out[n++] = '(';
        out[n++] = '0';
        out[n++] = 'x';
        for (int shift = 28; shift >= 0; shift -= 4) out[n++] = hex[(extra >> shift) & 0xF];
        out[n++] = ')';
    }
    out[n] = '\0';
}

void Printf(char* out, unsigned cap, const char* fmt, ...) {
    if (!out || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    out[cap - 1] = '\0';
}

// How a resolution was obtained, for the reason text a run prints.
enum ResolveRoute { ROUTE_NONE = 0, ROUTE_ADDRESS, ROUTE_RVA, ROUTE_EXPORT };

// Why a resolution failed - and, crucially, whether trying again could help.
enum ResolveStatus {
    RESOLVE_OK = 0,
    RESOLVE_NOT_READY,   // the target is alive but has not published what is needed yet
    RESOLVE_PERMANENT    // the target exists and does not look like the expected one
};

// Enumerate loaded modules through the original process handle rather
// than reopening a PID that could have been recycled. System module names are
// ASCII; game and runtime file paths never pass through this helper.
ModuleLookup LookupHeldModule(HANDLE proc, const char* name, unsigned long* base,
                             unsigned long* size, DWORD* error, unsigned long* count) {
    if (base) *base = 0;
    if (size) *size = 0;
    if (error) *error = 0;
    if (count) *count = 0;
    HMODULE modules[4096];
    DWORD needed = 0;
    if (!EnumProcessModules(proc, modules, sizeof(modules), &needed) ||
        needed > sizeof(modules) || needed % sizeof(HMODULE)) {
        if (error) *error = GetLastError();
        return MODULE_LIST_UNREADABLE;
    }
    const DWORD n = needed / sizeof(HMODULE);
    if (count) *count = n;
    for (DWORD i = 0; i < n; ++i) {
        char leaf[128];
        const DWORD length = GetModuleBaseNameA(proc, modules[i], leaf, sizeof(leaf));
        if (!length || length >= sizeof(leaf) - 1u) {
            if (error) *error = GetLastError();
            return MODULE_LIST_UNREADABLE;
        }
        if (lstrcmpiA(leaf, name)) continue;
        if (size) {
            MODULEINFO info = {};
            if (!GetModuleInformation(proc, modules[i], &info, sizeof(info))) {
                if (error) *error = GetLastError();
                return MODULE_LIST_UNREADABLE;
            }
            *size = static_cast<unsigned long>(info.SizeOfImage);
        }
        if (base) *base = static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(modules[i]));
        return MODULE_FOUND;
    }
    return MODULE_NOT_IN_LIST;
}

const char* RouteName(ResolveRoute r) {
    switch (r) {
        case ROUTE_ADDRESS: return "A";
        case ROUTE_RVA:     return "B";
        case ROUTE_EXPORT:  return "C";
        default:            return "-";
    }
}

// --- route C: the target's own export directory -----------------------------
// Reads `moduleName`'s PE export table out of the TARGET and looks `funcName` up
// there. Returns the function's VA and, when the entry is a forwarder, the name
// of the module it forwards to (in which case the search is repeated once in
// that module). Every byte used - the DOS/NT headers, the data directory, the
// name table, the ordinal table, the address table - is read from the target, so
// no assumption is made about where its modules were loaded.
bool ResolveExportedFunction(HANDLE proc, DWORD pid, bool useHeldTarget, const char* moduleName,
                             const char* funcName, unsigned long* outVa,
                             char* routeOut, unsigned routeCap,
                             char* whyOut, unsigned whyCap, ResolveStatus* statusOut) {
    char module[64];
    char forwardedFunction[128];
    unsigned n = 0;
    while (moduleName[n] && n + 1 < sizeof(module)) { module[n] = moduleName[n]; ++n; }
    module[n] = '\0';

    if (statusOut) *statusOut = RESOLVE_PERMANENT;

    for (int depth = 0; depth < 2; ++depth) {          // one forwarder hop is enough
        unsigned long base = 0, size = 0;
        DWORD lerr = 0;
        unsigned long count = 0;
        ModuleLookup ml = useHeldTarget
            ? LookupHeldModule(proc, module, &base, &size, &lerr, &count)
            : LookupModule(pid, module, &base, &size, &lerr, &count);
        if (ml == MODULE_LIST_UNREADABLE) {
            Printf(whyOut, whyCap, "cannot read the target's module list (error %lu)", lerr);
            if (statusOut) *statusOut = RESOLVE_NOT_READY;
            return false;
        }
        if (ml == MODULE_NOT_IN_LIST) {
            Printf(whyOut, whyCap, "the target does not load %s (%lu module(s) enumerated)",
                   module, count);
            if (statusOut) *statusOut = (count == 0) ? RESOLVE_NOT_READY : RESOLVE_PERMANENT;
            return false;
        }

        unsigned char dos[0x40];
        SIZE_T got = 0;
        if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)base, dos, sizeof(dos), &got) ||
            dos[0] != 'M' || dos[1] != 'Z') {
            Printf(whyOut, whyCap, "cannot read the headers of %s at 0x%08lX", module, base);
            if (statusOut) *statusOut = RESOLVE_NOT_READY;
            return false;
        }
        unsigned long ntOff = *(unsigned long*)(dos + 0x3C);
        if (ntOff == 0 || ntOff > 0x1000) {
            Printf(whyOut, whyCap, "the DOS header of %s names an impossible NT offset", module);
            return false;
        }

        unsigned char nt[0x108];
        if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + ntOff), nt, sizeof(nt), &got)) {
            Printf(whyOut, whyCap, "cannot read the NT headers of %s", module);
            if (statusOut) *statusOut = RESOLVE_NOT_READY;
            return false;
        }
        if (*(unsigned long*)nt != 0x00004550ul) {                              // "PE\0\0"
            Printf(whyOut, whyCap, "%s has no PE signature where its headers claim one", module);
            return false;
        }
        if (*(unsigned short*)(nt + 24) != 0x010Bu) {                           // PE32
            Printf(whyOut, whyCap, "%s is not a 32-bit PE image", module);
            return false;
        }
        const unsigned char* opt = nt + 24;
        unsigned long exportRva = *(unsigned long*)(opt + 0x60);            // DataDirectory[0].VirtualAddress
        unsigned long exportSize = *(unsigned long*)(opt + 0x64);
        if (exportRva == 0 || exportSize < 0x28) {
            Printf(whyOut, whyCap, "%s has no export directory", module);
            return false;
        }

        unsigned char dir[0x28];
        if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + exportRva), dir, sizeof(dir), &got)) {
            Printf(whyOut, whyCap, "cannot read the export directory of %s", module);
            if (statusOut) *statusOut = RESOLVE_NOT_READY;
            return false;
        }
        unsigned long numNames = *(unsigned long*)(dir + 0x18);
        unsigned long funcsRva = *(unsigned long*)(dir + 0x1C);
        unsigned long namesRva = *(unsigned long*)(dir + 0x20);
        unsigned long ordsRva = *(unsigned long*)(dir + 0x24);
        if (numNames == 0 || numNames > 0x10000 || !funcsRva || !namesRva || !ordsRva) {
            Printf(whyOut, whyCap, "the export directory of %s is malformed", module);
            return false;
        }

        unsigned long want = 0;
        while (funcName[want]) ++want;

        bool found = false;
        unsigned long funcRva = 0;
        for (unsigned long i = 0; i < numNames && !found; ++i) {
            unsigned long nameRva = 0;
            if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + namesRva + i * 4),
                                   &nameRva, 4, &got) || !nameRva) {
                continue;
            }
            char name[64];
            if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + nameRva), name, sizeof(name) - 1,
                                   &got) || got == 0) {
                continue;
            }
            name[sizeof(name) - 1] = '\0';
            unsigned k = 0;
            while (k < want && name[k] == funcName[k]) ++k;
            if (k != want || name[want] != '\0') continue;

            unsigned short ord = 0;
            if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + ordsRva + i * 2), &ord, 2, &got)) {
                continue;
            }
            if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + funcsRva + (unsigned long)ord * 4),
                                   &funcRva, 4, &got)) {
                continue;
            }
            found = true;
        }
        if (!found || funcRva == 0) {
            Printf(whyOut, whyCap, "%s does not export %s", module, funcName);
            return false;
        }

        // A function RVA inside the export directory is a forwarder string.
        if (funcRva >= exportRva && funcRva < exportRva + exportSize) {
            char fwd[128];
            if (!ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)(base + funcRva), fwd, sizeof(fwd) - 1,
                                   &got) || got == 0) {
                Printf(whyOut, whyCap, "cannot read the forwarder string in %s", module);
                if (statusOut) *statusOut = RESOLVE_NOT_READY;
                return false;
            }
            fwd[sizeof(fwd) - 1] = '\0';
            const char* dot = 0;
            for (const char* p = fwd; *p; ++p) if (*p == '.') dot = p;
            if (!dot) {
                Printf(whyOut, whyCap, "%s forwards %s to an unreadable name", module, funcName);
                return false;
            }
            unsigned m = 0;
            for (const char* p = fwd; p < dot && m + 1 < sizeof(module); ++p) module[m++] = *p;
            if (m + 5 < sizeof(module)) {
                if (m < 4 || module[m - 4] != '.') { module[m++] = '.'; }
                module[m++] = 'd'; module[m++] = 'l'; module[m++] = 'l';
            }
            module[m] = '\0';
            // fwd is local to this iteration. Preserve the export name until
            // the next iteration instead of retaining a pointer into fwd.
            const unsigned functionLength = static_cast<unsigned>(lstrlenA(dot + 1));
            if (!functionLength || functionLength >= sizeof(forwardedFunction)) {
                SetReason(whyOut, whyCap, "forwarded export name is invalid", 0xFFFFFFFFul);
                return false;
            }
            lstrcpynA(forwardedFunction, dot + 1, sizeof(forwardedFunction));
            funcName = forwardedFunction;
            continue;
        }

        *outVa = base + funcRva;
        if (routeOut && routeCap) {
            const char* text = (depth == 0) ? "resolved by the target's export table (route C)"
                                            : "resolved by the target's export table via a forwarder (route C)";
            unsigned j = 0;
            while (text[j] && j + 1 < routeCap) { routeOut[j] = text[j]; ++j; }
            routeOut[j] = '\0';
        }
        if (statusOut) *statusOut = RESOLVE_OK;
        return true;
    }
    return false;
}

// Resolves the selected LoadLibrary entry inside the target using the three routes above.
bool ResolveRemoteLoadLibrary(HANDLE proc, DWORD pid, const char* exportName,
                              bool useHeldTarget, unsigned long* outAddr,
                              char* reasonOut, unsigned reasonCap,
                              ResolveRoute* routeUsed, ResolveStatus* statusOut) {
    if (routeUsed) *routeUsed = ROUTE_NONE;
    if (statusOut) *statusOut = RESOLVE_PERMANENT;

    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    FARPROC pLoad = k32 ? GetProcAddress(k32, exportName) : 0;
    if (!pLoad) {
        SetReason(reasonOut, reasonCap, "GetProcAddress(kernel32!LoadLibraryA) failed", 0xFFFFFFFFul);
        return false;
    }

    unsigned char mine[16], theirs[16];
    SIZE_T got = 0;
    bool haveMine = ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(ULONG_PTR)pLoad,
                                      mine, sizeof(mine), &got) != 0;

    // --- route A: identical address in both processes ----------------------
    if (haveMine) {
        if (ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)pLoad, theirs, sizeof(theirs), &got) &&
            memcmp(mine, theirs, sizeof(mine)) == 0) {
            *outAddr = (unsigned long)(ULONG_PTR)pLoad;
            SetReason(reasonOut, reasonCap, "resolved by identical address (route A)", 0xFFFFFFFFul);
            if (routeUsed) *routeUsed = ROUTE_ADDRESS;
            if (statusOut) *statusOut = RESOLVE_OK;
            return true;
        }
    }

    // --- route B: same module, same RVA ------------------------------------
    // Byte-comparison route. A refusal here is a REFUSAL, not a fatal error: it
    // is the signature of an inline hook in the target, which route C handles.
    ModRef home;
    bool haveHome = FindContainingModule((const void*)pLoad, &home);
    const char* whyB = 0;
    if (!haveHome) {
        whyB = "could not identify the module implementing LoadLibraryA";
    } else {
        unsigned long tBase = 0, tSize = 0;
        DWORD lerr = 0;
        unsigned long count = 0;
        ModuleLookup ml = useHeldTarget
            ? LookupHeldModule(proc, home.name, &tBase, &tSize, &lerr, &count)
            : LookupModule(pid, home.name, &tBase, &tSize, &lerr, &count);
        if (ml == MODULE_LIST_UNREADABLE) {
            // An unreadable list can be transient while the target starts.
            // The caller checks liveness before deciding whether to retry.
            Printf(reasonOut, reasonCap,
                   "the target's module list cannot be read (error %lu)", lerr);
            if (statusOut) *statusOut = RESOLVE_NOT_READY;
            return false;
        }
        if (ml == MODULE_NOT_IN_LIST) {
            // An empty list means the target has not published anything yet; a
            // populated list without the implementing module cannot change with
            // time, so it is a permanent identity mismatch, not a retry case.
            if (count == 0) {
                Printf(reasonOut, reasonCap,
                       "the target has not published its module list yet (0 modules enumerated)");
                if (statusOut) *statusOut = RESOLVE_NOT_READY;
            } else {
                Printf(reasonOut, reasonCap,
                       "the target does not load %s, the module that implements LoadLibraryA here "
                       "(%lu module(s) enumerated)", home.name, count);
                if (statusOut) *statusOut = RESOLVE_PERMANENT;
            }
            return false;
        }
        if (tSize != home.size) {
            whyB = "implementation module size differs between processes";
        } else {
            unsigned char myHdr[0x1000], theirHdr[0x1000];
            if (!haveMine ||
                !ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(ULONG_PTR)home.base, myHdr, sizeof(myHdr), &got) ||
                !ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)tBase, theirHdr, sizeof(theirHdr), &got) ||
                memcmp(myHdr, theirHdr, sizeof(myHdr)) != 0) {
                whyB = "implementation module image differs between processes";
            } else {
                unsigned long rva = (unsigned long)(ULONG_PTR)pLoad - home.base;
                unsigned long targetFn = tBase + rva;
                if (ReadProcessMemory(proc, (LPCVOID)(ULONG_PTR)targetFn, theirs, sizeof(theirs), &got) &&
                    memcmp(mine, theirs, sizeof(mine)) == 0) {
                    *outAddr = targetFn;
                    SetReason(reasonOut, reasonCap, "resolved by module RVA (route B)", 0xFFFFFFFFul);
                    if (routeUsed) *routeUsed = ROUTE_RVA;
                    if (statusOut) *statusOut = RESOLVE_OK;
                    return true;
                }
                whyB = "resolved LoadLibraryA prologue differs between processes";
            }
        }
    }

    // --- route C: the target's own export directory ------------------------
    // Reached when the bytes at the entry point do not match, i.e. when
    // something in the target has inline-hooked LoadLibraryA. The address is
    // then resolved structurally from the target's export table instead of by
    // byte comparison, and the loader records which route it used.
    {
        unsigned long exportVa = 0;
        char how[64];
        how[0] = '\0';
        char whyC[192];
        whyC[0] = '\0';
        ResolveStatus stC = RESOLVE_PERMANENT;
        const char* module = haveHome ? home.name : "kernel32.dll";
        if (ResolveExportedFunction(proc, pid, useHeldTarget, module, exportName, &exportVa, how, sizeof(how),
                                    whyC, sizeof(whyC), &stC)) {
            *outAddr = exportVa;
            SetReason(reasonOut, reasonCap, how, 0xFFFFFFFFul);
            if (routeUsed) *routeUsed = ROUTE_EXPORT;
            if (statusOut) *statusOut = RESOLVE_OK;
            return true;
        }
        if (stC == RESOLVE_NOT_READY) {
            SetReason(reasonOut, reasonCap, whyC, 0xFFFFFFFFul);
            if (statusOut) *statusOut = RESOLVE_NOT_READY;
            return false;
        }
        // The structural route failed too. Report which proof refused: the
        // byte-comparison refusal is the informative one, because it is what an
        // inline hook inside the target looks like.
        if (whyB) {
            Printf(reasonOut, reasonCap,
                   "%s, and the target's export table did not yield LoadLibraryA (%s)",
                   whyB, whyC[0] ? whyC : "no export data");
        } else {
            Printf(reasonOut, reasonCap,
                   "could not identify the module implementing LoadLibraryA and the target's "
                   "export table did not yield it (%s)", whyC[0] ? whyC : "no export data");
        }
        if (statusOut) *statusOut = RESOLVE_PERMANENT;
        return false;
    }
}

// When a Win32 step fails, ask the target first whether it is still there: a
// dead process produces ERROR_ACCESS_DENIED / ERROR_INVALID_HANDLE from several
// calls, and reporting those numbers as the cause would hide the real one.
InjectOutcome ClassifyStepFailure(HANDLE proc, DWORD pid, const char* what, DWORD err,
                                  char* reasonOut, unsigned reasonCap) {
    DWORD code = 0, qerr = 0;
    if (QueryTargetStatus(proc, &code, &qerr) == TARGET_EXITED) {
        Printf(reasonOut, reasonCap, "%s, and the target process %lu has exited (exit code %lu)",
               what, (unsigned long)pid, (unsigned long)code);
        return INJECT_TARGET_GONE;
    }
    Printf(reasonOut, reasonCap, "%s (error %lu)", what, (unsigned long)err);
    return INJECT_FAILED;
}

} // namespace

InjectOutcome ResolveWideLoadLibrary(HANDLE proc, DWORD pid, unsigned long* addressOut) {
    if (!proc || !addressOut || GetProcessId(proc) != pid) return INJECT_TARGET_UNREADABLE;
    *addressOut = 0;
    char reason[192] = {};
    ResolveRoute route = ROUTE_NONE;
    ResolveStatus status = RESOLVE_PERMANENT;
    const TargetStatus target = QueryTargetStatus(proc, 0, 0);
    if (target == TARGET_EXITED) return INJECT_TARGET_GONE;
    if (target != TARGET_ALIVE) return INJECT_TARGET_UNREADABLE;
    if (ResolveRemoteLoadLibrary(proc, pid, "LoadLibraryW", true, addressOut,
                                 reason, sizeof(reason), &route, &status)) return INJECT_OK;
    if (QueryTargetStatus(proc, 0, 0) == TARGET_EXITED) return INJECT_TARGET_GONE;
    return status == RESOLVE_NOT_READY ? INJECT_NOT_READY : INJECT_SITE_MISMATCH;
}

// --- outcome text ---------------------------------------------------------

const char* InjectOutcomeName(InjectOutcome o) {
    switch (o) {
        case INJECT_OK:                return "OK";
        case INJECT_ALREADY_LOADED:    return "ALREADY_LOADED";
        case INJECT_TARGET_GONE:       return "TARGET_GONE";
        case INJECT_TARGET_UNREADABLE: return "TARGET_UNREADABLE";
        case INJECT_NOT_READY:         return "NOT_READY";
        case INJECT_SITE_MISMATCH:     return "SITE_MISMATCH";
        case INJECT_MODULE_REFUSED:    return "MODULE_REFUSED";
        case INJECT_FAILED:            return "FAILED";
        default:                       return "NONE";
    }
}

const char* InjectOutcomeNote(InjectOutcome o) {
    switch (o) {
        case INJECT_OK:                return "the module is loaded and this loader put it there";
        case INJECT_ALREADY_LOADED:    return "the module was already loaded; nothing was injected";
        case INJECT_TARGET_GONE:       return "the target process has exited - nothing can be injected into it";
        case INJECT_TARGET_UNREADABLE: return "the target exists but cannot be opened or queried (elevation or protection)";
        case INJECT_NOT_READY:         return "the target is alive but not ready yet; this is the only retryable class";
        case INJECT_SITE_MISMATCH:     return "the target's own modules do not match this loader's; refused by design, retrying cannot help";
        case INJECT_MODULE_REFUSED:    return "the target's LoadLibraryA returned NULL: the module refused to load";
        case INJECT_FAILED:            return "a permanent injection failure unrelated to readiness or identity";
        default:                       return "nothing was attempted";
    }
}

const char* InjectOutcomeCheck(InjectOutcome o) {
    switch (o) {
        case INJECT_OK:
        case INJECT_ALREADY_LOADED:    return "the target's module list, read after the load";
        case INJECT_TARGET_GONE:       return "WaitForSingleObject / GetExitCodeProcess on the target handle";
        case INJECT_TARGET_UNREADABLE: return "OpenProcess / query on the target handle";
        case INJECT_NOT_READY:         return "the target's module list (EnumProcessModules) while the target is alive";
        case INJECT_SITE_MISMATCH:     return "resolution of the target's LoadLibraryA (routes A, B, C)";
        case INJECT_MODULE_REFUSED:    return "the return value of the target's LoadLibraryA";
        case INJECT_FAILED:            return "the injection step that failed (memory, thread or confirmation)";
        default:                       return "no check ran";
    }
}

void InitInjectReport(InjectReport* r, const char* dllPath) {
    if (!r) return;
    r->outcome = INJECT_NONE;
    r->base = 0;
    r->route[0] = '-';
    r->route[1] = '\0';
    r->name[0] = '\0';
    r->sha256[0] = '\0';
    if (!dllPath) return;

    const char* leaf = dllPath;
    for (const char* p = dllPath; *p; ++p) if (*p == '\\' || *p == '/') leaf = p + 1;
    unsigned k = 0;
    while (leaf[k] && k + 1 < sizeof(r->name)) { r->name[k] = leaf[k]; ++k; }
    r->name[k] = '\0';

    // The SHA-256 is part of every per-module report: it is how a run says which
    // bytes were actually loaded, and the live wrapper stages a fresh random name
    // for every module on every run.
    FileSha256Hex(dllPath, r->sha256, sizeof(r->sha256));
}

// --- injection ------------------------------------------------------------

bool InjectLibrary(HANDLE proc, DWORD pid, const char* dllPath, InjectReport* reportOut,
                   char* reasonOut, unsigned reasonCap) {
    InjectReport local;
    InjectReport* report = reportOut ? reportOut : &local;
    InitInjectReport(report, dllPath);
    if (reasonOut && reasonCap) reasonOut[0] = '\0';

    // --- 0. is the target still there? -------------------------------------
    // One check on the handle the loader has held since the target was known to
    // be alive, before anything else is attempted. This is what turns "the game
    // exited 15 s ago" into an immediate, named failure instead of a series of
    // Win32 errors that look transient.
    {
        DWORD code = 0, qerr = 0;
        TargetStatus ts = QueryTargetStatus(proc, &code, &qerr);
        if (ts == TARGET_EXITED) {
            report->outcome = INJECT_TARGET_GONE;
            Printf(reasonOut, reasonCap, "target process %lu has exited (exit code %lu)",
                   (unsigned long)pid, (unsigned long)code);
            return false;
        }
        if (ts != TARGET_ALIVE) {
            report->outcome = INJECT_TARGET_UNREADABLE;
            Printf(reasonOut, reasonCap,
                   "the target process %lu cannot be queried on the loader's handle (error %lu)",
                   (unsigned long)pid, (unsigned long)qerr);
            return false;
        }
    }

    // --- already loaded? ---------------------------------------------------
    {
        const char* leaf = report->name;
        unsigned long existing = 0;
        DWORD lerr = 0;
        unsigned long count = 0;
        ModuleLookup ml = LookupModule(pid, leaf, &existing, 0, &lerr, &count);
        if (ml == MODULE_FOUND) {
            report->outcome = INJECT_ALREADY_LOADED;
            report->base = existing;
            SetReason(reasonOut, reasonCap, "already_loaded", 0xFFFFFFFFul);
            return true;
        }
        if (ml == MODULE_LIST_UNREADABLE) {
            report->outcome = INJECT_NOT_READY;
            Printf(reasonOut, reasonCap,
                   "the target's module list cannot be read (error %lu)", (unsigned long)lerr);
            return false;
        }
        // MODULE_NOT_IN_LIST: proceed. A completely empty list is reported by the
        // resolver as not-ready rather than as a mismatch.
    }

    // --- resolve LoadLibraryA inside the target ----------------------------
    unsigned long targetFn = 0;
    char resolveReason[192];
    resolveReason[0] = '\0';
    ResolveRoute route = ROUTE_NONE;
    ResolveStatus rstatus = RESOLVE_PERMANENT;
    if (!ResolveRemoteLoadLibrary(proc, pid, "LoadLibraryA", false, &targetFn, resolveReason, sizeof(resolveReason),
                                  &route, &rstatus)) {
        report->outcome = (rstatus == RESOLVE_NOT_READY) ? INJECT_NOT_READY : INJECT_SITE_MISMATCH;
        SetReason(reasonOut, reasonCap, resolveReason, 0xFFFFFFFFul);
        return false;
    }
    report->route[0] = RouteName(route)[0];
    report->route[1] = '\0';

    // --- write the DLL path into the target --------------------------------
    unsigned len = 0;
    while (dllPath[len]) ++len;
    ++len;   // include the terminator

    void* remoteBuf = VirtualAllocEx(proc, 0, len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteBuf) {
        report->outcome = ClassifyStepFailure(proc, pid, "VirtualAllocEx failed", GetLastError(),
                                              reasonOut, reasonCap);
        return false;
    }
    SIZE_T written = 0;
    if (!WriteProcessMemory(proc, remoteBuf, dllPath, len, &written) || written != len) {
        DWORD err = GetLastError();
        VirtualFreeEx(proc, remoteBuf, 0, MEM_RELEASE);
        report->outcome = ClassifyStepFailure(proc, pid, "WriteProcessMemory failed", err,
                                              reasonOut, reasonCap);
        return false;
    }

    // --- remote thread -----------------------------------------------------
    HANDLE th = CreateRemoteThread(proc, 0, 0, (LPTHREAD_START_ROUTINE)(ULONG_PTR)targetFn,
                                   remoteBuf, 0, 0);
    if (!th) {
        DWORD err = GetLastError();
        VirtualFreeEx(proc, remoteBuf, 0, MEM_RELEASE);
        report->outcome = ClassifyStepFailure(proc, pid, "CreateRemoteThread failed", err,
                                              reasonOut, reasonCap);
        return false;
    }

    DWORD wr = WaitForSingleObject(th, 30000);
    DWORD remoteModule = 0;
    GetExitCodeThread(th, &remoteModule);
    CloseHandle(th);
    VirtualFreeEx(proc, remoteBuf, 0, MEM_RELEASE);

    // A remote thread that ends without a module handle usually means the target
    // died under it (its threads are terminated with it). Ask the process - do
    // not report "DllMain refused" for a process that is simply gone.
    if (wr != WAIT_OBJECT_0 || remoteModule == 0) {
        DWORD code = 0, qerr = 0;
        if (QueryTargetStatus(proc, &code, &qerr) == TARGET_EXITED) {
            report->outcome = INJECT_TARGET_GONE;
            Printf(reasonOut, reasonCap,
                   "the target process %lu exited while its LoadLibraryA was running "
                   "(exit code %lu)", (unsigned long)pid, (unsigned long)code);
            return false;
        }
    }
    if (wr != WAIT_OBJECT_0) {
        report->outcome = INJECT_FAILED;
        SetReason(reasonOut, reasonCap, "remote LoadLibraryA did not finish within 30s", 0xFFFFFFFFul);
        return false;
    }
    if (remoteModule == 0) {
        report->outcome = INJECT_MODULE_REFUSED;
        SetReason(reasonOut, reasonCap,
                  "LoadLibraryA returned NULL in the target (DllMain refused, or the path was wrong)",
                  0xFFFFFFFFul);
        return false;
    }

    // --- confirm -----------------------------------------------------------
    unsigned long loadedBase = 0;
    DWORD lerr = 0;
    unsigned long count = 0;
    ModuleLookup ml = LookupModule(pid, report->name, &loadedBase, 0, &lerr, &count);
    if (ml != MODULE_FOUND) {
        DWORD code = 0, qerr = 0;
        if (QueryTargetStatus(proc, &code, &qerr) == TARGET_EXITED) {
            report->outcome = INJECT_TARGET_GONE;
            Printf(reasonOut, reasonCap,
                   "the target process %lu exited immediately after loading the module "
                   "(exit code %lu)", (unsigned long)pid, (unsigned long)code);
            return false;
        }
        report->outcome = (ml == MODULE_LIST_UNREADABLE) ? INJECT_NOT_READY : INJECT_FAILED;
        if (ml == MODULE_LIST_UNREADABLE) {
            Printf(reasonOut, reasonCap,
                   "LoadLibraryA reported success but the target's module list cannot be read "
                   "(error %lu)", (unsigned long)lerr);
        } else {
            SetReason(reasonOut, reasonCap,
                      "LoadLibraryA reported success but the module is not in the target's module list",
                      0xFFFFFFFFul);
        }
        return false;
    }

    report->base = loadedBase;
    report->outcome = INJECT_OK;
    // The resolve route is part of the success reason, so every run states which
    // proof it used (the loader self-test asserts on this text).
    {
        char text[224];
        unsigned n = 0;
        const char* a = "injected";
        while (a[n] && n + 1 < sizeof(text)) { text[n] = a[n]; ++n; }
        const char* b = " - ";
        for (unsigned i = 0; b[i] && n + 1 < sizeof(text); ++i) text[n++] = b[i];
        for (unsigned i = 0; resolveReason[i] && n + 1 < sizeof(text); ++i) text[n++] = resolveReason[i];
        text[n] = '\0';
        SetReason(reasonOut, reasonCap, text, 0xFFFFFFFFul);
    }
    return true;
}

} // namespace obl
