// Process discovery, module inspection and small file/hash helpers.
//
// The module list of another process is obtained through PSAPI rather than
// Toolhelp32: CreateToolhelp32Snapshot(TH32CS_SNAPMODULE) can fail with
// ERROR_ACCESS_DENIED depending on how the target was started (observed in this
// project's own environment), while EnumProcessModules works there. Toolhelp is
// kept only as a fallback for the process list and the image path.

#include "loader.h"

#include <tlhelp32.h>
#include <psapi.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

namespace obl {

namespace {

char ToLower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

bool IEquals(const char* a, const char* b) {
    while (*a && *b) {
        if (ToLower(*a) != ToLower(*b)) return false;
        ++a; ++b;
    }
    return *a == *b;
}

const char* BaseNameOf(const char* path) {
    const char* leaf = path;
    for (const char* p = path; *p; ++p) if (*p == '\\' || *p == '/') leaf = p + 1;
    return leaf;
}

// e.g., "LastStand.dll" -> "laststand": other runtime modules name their log
// directory and log file after the lower-cased leaf without the extension.
void StemOf(const char* path, char* out, unsigned cap) {
    const char* leaf = BaseNameOf(path);
    unsigned n = 0;
    for (unsigned i = 0; leaf[i] && leaf[i] != '.' && n + 1 < cap; ++i) {
        char c = leaf[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[n++] = c;
    }
    out[n] = '\0';
}

void CopyStr(char* dst, unsigned cap, const char* src) {
    unsigned i = 0;
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

typedef BOOL (WINAPI *PfnQueryFullProcessImageNameA)(HANDLE, DWORD, LPSTR, PDWORD);

} // namespace

void Out(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
}

void OutAlways(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
}

bool SamePath(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = ToLower(*a);
        char cb = ToLower(*b);
        if (ca == '/') ca = '\\';
        if (cb == '/') cb = '\\';
        if (ca != cb) return false;
        ++a; ++b;
    }
    return *a == *b;
}

bool FindProcessByExeName(const char* exeName, DWORD* pidOut, char* pathOut, unsigned pathCap) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32 pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);

    bool found = false;
    DWORD foundPid = 0;
    if (Process32First(snap, &pe)) {
        do {
            if (IEquals(pe.szExeFile, exeName)) {
                if (found) {
                    CloseHandle(snap);
                    Out("  note: more than one %s is running (pids %lu and %lu); refusing to guess\n",
                        exeName, (unsigned long)foundPid, (unsigned long)pe.th32ProcessID);
                    return false;
                }
                found = true;
                foundPid = pe.th32ProcessID;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    if (!found) return false;

    char path[MAX_PATH * 2];
    path[0] = '\0';
    if (!GetProcessImagePath(foundPid, path, sizeof(path))) return false;

    if (pidOut) *pidOut = foundPid;
    if (pathOut) CopyStr(pathOut, pathCap, path);
    return true;
}

bool GetProcessImagePath(DWORD pid, char* pathOut, unsigned cap) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!p) p = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);

    if (p) {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        PfnQueryFullProcessImageNameA qf = k32
            ? (PfnQueryFullProcessImageNameA)GetProcAddress(k32, "QueryFullProcessImageNameA")
            : 0;
        if (qf) {
            char buf[MAX_PATH * 2];
            DWORD n = sizeof(buf);
            if (qf(p, 0, buf, &n) && n > 0) {
                CopyStr(pathOut, cap, buf);
                CloseHandle(p);
                return true;
            }
        }
        // PSAPI fallback: the main module of the target.
        HMODULE mods[1];
        DWORD need = 0;
        if (EnumProcessModules(p, mods, sizeof(mods), &need) && need >= sizeof(HMODULE)) {
            char buf[MAX_PATH * 2];
            if (GetModuleFileNameExA(p, mods[0], buf, sizeof(buf))) {
                CopyStr(pathOut, cap, buf);
                CloseHandle(p);
                return true;
            }
        }
        CloseHandle(p);
    }

    // Last resort: Toolhelp module entry.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32 me;
    ZeroMemory(&me, sizeof(me));
    me.dwSize = sizeof(me);
    bool ok = false;
    if (Module32First(snap, &me) && me.szExePath[0]) {
        CopyStr(pathOut, cap, me.szExePath);
        ok = true;
    }
    CloseHandle(snap);
    return ok;
}

// Distinguish an unreadable module list from a readable list without the
// expected module; callers use that distinction for retry and identity.
// Grow the enumeration buffer when the target has more modules than fit.
ModuleLookup LookupModule(DWORD pid, const char* moduleName, unsigned long* baseOut,
                          unsigned long* sizeOut, DWORD* errorOut, unsigned long* countOut) {
    if (baseOut) *baseOut = 0;
    if (sizeOut) *sizeOut = 0;
    if (errorOut) *errorOut = 0;
    if (countOut) *countOut = 0;

    HANDLE p = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!p) p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!p) {
        if (errorOut) *errorOut = GetLastError();
        return MODULE_LIST_UNREADABLE;
    }

    DWORD cap = 1024;
    HMODULE* mods = (HMODULE*)malloc(cap * sizeof(HMODULE));
    if (!mods) {
        CloseHandle(p);
        if (errorOut) *errorOut = ERROR_NOT_ENOUGH_MEMORY;
        return MODULE_LIST_UNREADABLE;
    }

    DWORD count = 0;
    DWORD need = 0;
    bool read = false;
    for (int grow = 0; grow < 4; ++grow) {
        need = 0;
        if (EnumProcessModules(p, mods, cap * sizeof(HMODULE), &need)) {
            count = need / sizeof(HMODULE);
            if (count <= cap) { read = true; break; }
        } else {
            DWORD err = GetLastError();
            // A list larger than the buffer, or a list that grew while it was
            // being read: retry with more room instead of declaring it missing.
            if (err != ERROR_INSUFFICIENT_BUFFER && need <= cap * sizeof(HMODULE)) {
                if (errorOut) *errorOut = err;
                free(mods);
                CloseHandle(p);
                return MODULE_LIST_UNREADABLE;
            }
        }
        if (need > cap * sizeof(HMODULE)) {
            DWORD want = need / sizeof(HMODULE) + 256;
            HMODULE* bigger = (HMODULE*)realloc(mods, want * sizeof(HMODULE));
            if (!bigger) break;
            mods = bigger;
            cap = want;
        } else {
            // The buffer was big enough but the list changed under us: one more
            // attempt with the same buffer is enough, then give up.
            if (grow > 0) { if (errorOut) *errorOut = GetLastError(); break; }
        }
    }
    if (!read) {
        free(mods);
        CloseHandle(p);
        if (errorOut && !*errorOut) *errorOut = GetLastError();
        return MODULE_LIST_UNREADABLE;
    }

    ModuleLookup result = MODULE_NOT_IN_LIST;
    for (DWORD i = 0; i < count; ++i) {
        char full[MAX_PATH * 2];
        if (!GetModuleFileNameExA(p, mods[i], full, sizeof(full))) continue;
        if (IEquals(BaseNameOf(full), moduleName)) {
            if (baseOut) *baseOut = (unsigned long)(ULONG_PTR)mods[i];
            if (sizeOut) {
                MODULEINFO mi;
                ZeroMemory(&mi, sizeof(mi));
                if (GetModuleInformation(p, mods[i], &mi, sizeof(mi)))
                    *sizeOut = (unsigned long)mi.SizeOfImage;
                else
                    *sizeOut = 0;
            }
            result = MODULE_FOUND;
            break;
        }
    }
    if (countOut) *countOut = count;
    free(mods);
    CloseHandle(p);
    return result;
}

bool GetModuleInfo(DWORD pid, const char* moduleName, unsigned long* baseOut,
                   unsigned long* sizeOut) {
    return LookupModule(pid, moduleName, baseOut, sizeOut, 0, 0) == MODULE_FOUND;
}

bool IsModuleLoaded(DWORD pid, const char* moduleName, unsigned long* baseOut) {
    return GetModuleInfo(pid, moduleName, baseOut, 0);
}

// --- target liveness ------------------------------------------------------

HANDLE OpenTargetProcess(DWORD pid, char* reasonOut, unsigned reasonCap) {
    // SYNCHRONIZE is what makes the handle usable as a liveness probe later: a
    // terminated process object stays open and becomes signalled. If a target
    // refuses that right (it should not: the rights below are far stronger), the
    // handle is still opened and liveness falls back to GetExitCodeProcess.
    const DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                         PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                         SYNCHRONIZE;
    HANDLE p = OpenProcess(access, FALSE, pid);
    if (p) return p;
    DWORD first = GetLastError();
    p = OpenProcess(access & ~(DWORD)SYNCHRONIZE, FALSE, pid);
    if (p) return p;

    if (reasonOut && reasonCap) {
        const char* text = (first == ERROR_INVALID_PARAMETER || GetLastError() == ERROR_INVALID_PARAMETER)
            ? "the target process does not exist (OpenProcess: ERROR_INVALID_PARAMETER)"
            : (first == ERROR_ACCESS_DENIED
                   ? "OpenProcess denied - if the game is elevated, run this loader elevated too"
                   : "OpenProcess failed");
        unsigned n = 0;
        while (text[n] && n + 1 < reasonCap) { reasonOut[n] = text[n]; ++n; }
        if (n + 24 < reasonCap) {
            const char* hex = "0123456789ABCDEF";
            reasonOut[n++] = ' ';
            reasonOut[n++] = '(';
            reasonOut[n++] = 'e';
            reasonOut[n++] = 'r';
            reasonOut[n++] = 'r';
            reasonOut[n++] = ' ';
            for (int shift = 12; shift >= 0; shift -= 4) reasonOut[n++] = hex[(first >> shift) & 0xF];
            reasonOut[n++] = ')';
        }
        reasonOut[n] = '\0';
    }
    return 0;
}

TargetStatus QueryTargetStatus(HANDLE proc, DWORD* exitCodeOut, DWORD* errorOut) {
    if (exitCodeOut) *exitCodeOut = 0;
    if (errorOut) *errorOut = 0;
    if (!proc) {
        if (errorOut) *errorOut = ERROR_INVALID_HANDLE;
        return TARGET_UNKNOWN;
    }

    DWORD wr = WaitForSingleObject(proc, 0);
    if (wr == WAIT_TIMEOUT) return TARGET_ALIVE;
    if (wr == WAIT_OBJECT_0) {
        DWORD code = 0;
        if (GetExitCodeProcess(proc, &code) && exitCodeOut) *exitCodeOut = code;
        return TARGET_EXITED;
    }
    // WAIT_FAILED: either the handle lost SYNCHRONIZE or it is unusable. The
    // exit code still answers the question when the target has exited.
    DWORD code = 0;
    if (GetExitCodeProcess(proc, &code)) {
        if (code == STILL_ACTIVE) return TARGET_ALIVE;
        if (exitCodeOut) *exitCodeOut = code;
        return TARGET_EXITED;
    }
    if (errorOut) *errorOut = GetLastError();
    return TARGET_UNKNOWN;
}

const char* TargetStatusName(TargetStatus s) {
    switch (s) {
        case TARGET_ALIVE:  return "ALIVE";
        case TARGET_EXITED: return "EXITED";
        default:            return "UNKNOWN";
    }
}

// --- module logs ----------------------------------------------------------

namespace {

void LogsDirOf(const char* dllPath, char* out, unsigned cap) {
    unsigned n = 0;
    for (unsigned i = 0; dllPath[i] && n + 1 < cap; ++i) out[n++] = dllPath[i];
    out[n] = '\0';
    int cut = -1;
    for (unsigned i = 0; out[i]; ++i) if (out[i] == '\\' || out[i] == '/') cut = (int)i;
    if (cut >= 0) out[cut + 1] = '\0';
}

void CopyStr2(char* dst, unsigned cap, const char* src) {
    if (!dst || cap == 0u) return;
    if (!src) { dst[0] = '\0'; return; }
    unsigned i = 0;
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

// Every <dir>\*_logs\*-<pid>.log that currently exists, with its size. The
// directory component is enumerated first because WIN32_FIND_DATA reports only
// the file name: a wildcard that spans directories cannot rebuild the path.
struct ModuleLogSet {
    unsigned count;
    char     keys[kMaxModuleLogs][160];   // "<stem>_logs\<file>" - the identity used for diffing
    char     paths[kMaxModuleLogs][MAX_PATH * 2];
    DWORD    sizes[kMaxModuleLogs];
};

void ScanModuleLogs(const char* dllPath, DWORD pid, ModuleLogSet* out) {
    out->count = 0;
    char dir[MAX_PATH * 2];
    LogsDirOf(dllPath, dir, sizeof(dir));

    char dirPattern[MAX_PATH * 2];
    _snprintf(dirPattern, sizeof(dirPattern), "%s*_logs", dir);
    dirPattern[sizeof(dirPattern) - 1] = '\0';

    char leafPattern[64];
    _snprintf(leafPattern, sizeof(leafPattern), "*-%lu.log", (unsigned long)pid);
    leafPattern[sizeof(leafPattern) - 1] = '\0';

    WIN32_FIND_DATAA dd;
    HANDLE dh = FindFirstFileA(dirPattern, &dd);
    if (dh == INVALID_HANDLE_VALUE) return;
    do {
        if (!(dd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        char sub[MAX_PATH * 2];
        _snprintf(sub, sizeof(sub), "%s%s\\", dir, dd.cFileName);
        sub[sizeof(sub) - 1] = '\0';

        char pattern[MAX_PATH * 2];
        _snprintf(pattern, sizeof(pattern), "%s%s", sub, leafPattern);
        pattern[sizeof(pattern) - 1] = '\0';

        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (out->count >= kMaxModuleLogs) break;
            _snprintf(out->paths[out->count], sizeof(out->paths[0]), "%s%s", sub, fd.cFileName);
            out->paths[out->count][sizeof(out->paths[0]) - 1] = '\0';
            _snprintf(out->keys[out->count], sizeof(out->keys[0]), "%s\\%s", dd.cFileName,
                      fd.cFileName);
            out->keys[out->count][sizeof(out->keys[0]) - 1] = '\0';
            out->sizes[out->count] = fd.nFileSizeLow;
            out->count++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    } while (FindNextFileA(dh, &dd));
    FindClose(dh);
}

} // namespace

void SnapshotModuleLogs(const char* dllPath, DWORD pid, ModuleLogBaseline* out) {
    if (!out) return;
    out->count = 0;
    ModuleLogSet set;
    ScanModuleLogs(dllPath, pid, &set);
    for (unsigned i = 0; i < set.count && i < kMaxModuleLogs; ++i) {
        CopyStr2(out->names[i], sizeof(out->names[0]), set.keys[i]);
        out->sizes[i] = set.sizes[i];
        out->count++;
    }
}

bool CheckModuleLog(const char* dllPath, DWORD pid, unsigned waitMs,
                    const ModuleLogBaseline* baseline, char* pathOut, unsigned pathCap) {
    if (pathOut && pathCap) pathOut[0] = '\0';

    char dir[MAX_PATH * 2];
    LogsDirOf(dllPath, dir, sizeof(dir));

    // (1) the module's own convention when it was injected under its own name:
    // <dir>\<stem>_logs\<stem>-<pid>.log
    char stem[64];
    StemOf(dllPath, stem, sizeof(stem));
    char exact[MAX_PATH * 2];
    _snprintf(exact, sizeof(exact), "%s%s_logs\\%s-%lu.log", dir, stem, stem,
              (unsigned long)pid);
    exact[sizeof(exact) - 1] = '\0';

    DWORD start = GetTickCount();
    for (;;) {
        if (GetFileAttributesA(exact) != INVALID_FILE_ATTRIBUTES) {
            CopyStr2(pathOut, pathCap, exact);
            return true;
        }

        // (2) any <dir>\*_logs\*-<pid>.log whose size GREW since the snapshot:
        // a module injected under a staged name writes into its own hard-coded
        // directory, so the derived name above never matches it. Growth (not
        // existence) keeps an older log of the same pid out of the answer.
        ModuleLogSet now;
        ScanModuleLogs(dllPath, pid, &now);
        for (unsigned i = 0; i < now.count; ++i) {
            DWORD was = 0;
            bool known = false;
            if (baseline) {
                for (unsigned b = 0; b < baseline->count; ++b) {
                    if (_stricmp(baseline->names[b], now.keys[i]) == 0) {
                        known = true;
                        was = baseline->sizes[b];
                        break;
                    }
                }
            }
            if (known && now.sizes[i] <= was) continue;   // unchanged: not this injection
            CopyStr2(pathOut, pathCap, now.paths[i]);
            return true;
        }

        if (GetTickCount() - start > waitMs) return false;
        Sleep(200);
    }
}

bool FileSha256Hex(const char* path, char* hexOut, unsigned cap) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE) return false;

    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            unsigned char buf[64 * 1024];
            DWORD read = 0;
            ok = true;
            while (ReadFile(f, buf, sizeof(buf), &read, 0) && read > 0) {
                if (!CryptHashData(hash, buf, read, 0)) { ok = false; break; }
            }
            if (ok) {
                unsigned char digest[32];
                DWORD len = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0)) {
                    static const char* d = "0123456789ABCDEF";
                    unsigned o = 0;
                    for (DWORD i = 0; i < len && o + 2 < cap; ++i) {
                        hexOut[o++] = d[(digest[i] >> 4) & 0xf];
                        hexOut[o++] = d[digest[i] & 0xf];
                    }
                    hexOut[o] = '\0';
                } else {
                    ok = false;
                }
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    CloseHandle(f);
    return ok;
}

bool FilePeMachine(const char* path, WORD* machineOut) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE) return false;

    unsigned char hdr[0x400];
    DWORD read = 0;
    bool ok = false;
    if (ReadFile(f, hdr, sizeof(hdr), &read, 0) && read >= 0x40) {
        if (hdr[0] == 'M' && hdr[1] == 'Z') {
            DWORD lfanew = *(DWORD*)(hdr + 0x3C);
            if (lfanew + 0x40 < read && hdr[lfanew] == 'P' && hdr[lfanew + 1] == 'E') {
                *machineOut = *(WORD*)(hdr + lfanew + 4);
                ok = true;
            }
        }
    }
    CloseHandle(f);
    return ok;
}

bool RunAndWait(const char* cmdLine, DWORD timeoutMs, DWORD* exitCodeOut) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    char mutableCmd[1024];
    unsigned i = 0;
    while (cmdLine[i] && i + 1 < sizeof(mutableCmd)) { mutableCmd[i] = cmdLine[i]; ++i; }
    mutableCmd[i] = '\0';

    if (!CreateProcessA(0, mutableCmd, 0, 0, FALSE, 0, 0, 0, &si, &pi)) return false;
    DWORD wr = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (exitCodeOut) *exitCodeOut = code;
    return wr == WAIT_OBJECT_0;
}

} // namespace obl
