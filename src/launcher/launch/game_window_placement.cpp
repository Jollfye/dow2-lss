#include "game_window_placement.h"

#include "../../adapters/dow2/runtime/services/background_focus_guard.h"
#include "../../bootstrap/verification/supported_game.h"
#include "../../utils/windows_display.h"
#include "../../utils/windows_sha256.h"

#include <limits.h>
#include <tlhelp32.h>
#include <cstring>
#include <cwchar>

#ifndef TH32CS_SNAPMODULE32
#define TH32CS_SNAPMODULE32 0x00000010
#endif

namespace lss_launcher {
namespace {

constexpr wchar_t kGameExe[] = L"DOW2.exe";
constexpr wchar_t kGameWindowTitle[] = L"Dawn of War II";
constexpr wchar_t kPlatformDll[] = L"Platform.dll";
constexpr wchar_t kSpoogeDll[] = L"Spooge.dll";
constexpr char kGameSha[] = LSS_SUPPORTED_GAME_SHA256;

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

bool NormalizedFullPath(const wchar_t* input, wchar_t* out, DWORD capacity) {
    const DWORD length = GetFullPathNameW(input, capacity, out, nullptr);
    return length > 0u && length < capacity;
}

LONG WordFromBytes(const unsigned char (&bytes)[4]) {
    LONG value = 0;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool ReadBytesRemote(void* context, unsigned base, unsigned rva, unsigned length, unsigned char* buffer) {
    HANDLE process = static_cast<HANDLE>(context);
    if (!process || rva > UINT_MAX - length || base > UINT_MAX - (rva + length)) return false;
    SIZE_T read = 0u;
    return ReadProcessMemory(process, reinterpret_cast<LPCVOID>(base + rva), buffer, length, &read) != FALSE &&
        read == length;
}

bool WritePatchWordRemote(void* context, unsigned va, const unsigned char (&fromBytes)[4],
                          const unsigned char (&toBytes)[4], bool* outModified) {
    HANDLE process = static_cast<HANDLE>(context);
    if (outModified) *outModified = false;
    if (!process || (va & 3u) != 0u) return false;
    const LONG expectedWord = WordFromBytes(fromBytes);
    const LONG replacementWord = WordFromBytes(toBytes);

    LONG current = 0;
    SIZE_T read = 0u;
    void* const target = reinterpret_cast<void*>(va);
    if (!ReadProcessMemory(process, target, &current, 4u, &read) || read != 4u) return false;
    if (current == replacementWord) return true;
    if (current != expectedWord) return false;

    DWORD oldProtect = 0u;
    if (!VirtualProtectEx(process, target, 4u, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    SIZE_T written = 0u;
    const BOOL ok = WriteProcessMemory(process, target, &replacementWord, 4u, &written);
    const BOOL flushed = ok ? FlushInstructionCache(process, target, 4u) : FALSE;
    DWORD ignoredProtect = 0u;
    (void)VirtualProtectEx(process, target, 4u, oldProtect, &ignoredProtect);
    if (ok && written == 4u && flushed != FALSE) {
        if (outModified) *outModified = true;
        return true;
    }
    return false;
}

void RollbackPatchWordRemote(void* context, unsigned va, const unsigned char (&fromBytes)[4],
                             const unsigned char (&toBytes)[4]) {
    (void)WritePatchWordRemote(context, va, fromBytes, toBytes, nullptr);
}

struct ModuleSnapshot {
    bool sawProcess;
    bool foundGame;
    bool foundPlatform;
    bool foundSpooge;
    wchar_t gameExePath[MAX_PATH];
    wchar_t platformPath[MAX_PATH];
    wchar_t spoogePath[MAX_PATH];
    unsigned platformBase;
    unsigned spoogeBase;
};

bool InspectProcessModules(DWORD pid, const wchar_t* expectedGameFullPath, ModuleSnapshot* out) {
    *out = {};
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) {
        return false;
    }
    out->sawProcess = true;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    BOOL has = Module32FirstW(snap, &entry);
    while (has) {
        if (_wcsicmp(entry.szModule, kGameExe) == 0) {
            wchar_t full[MAX_PATH] = {};
            if (NormalizedFullPath(entry.szExePath, full, ARRAYSIZE(full)) &&
                _wcsicmp(full, expectedGameFullPath) == 0) {
                std::wcsncpy(out->gameExePath, full, ARRAYSIZE(out->gameExePath) - 1u);
                out->gameExePath[ARRAYSIZE(out->gameExePath) - 1u] = L'\0';
                out->foundGame = true;
            }
        } else if (_wcsicmp(entry.szModule, kPlatformDll) == 0) {
            wchar_t full[MAX_PATH] = {};
            if (NormalizedFullPath(entry.szExePath, full, ARRAYSIZE(full))) {
                std::wcsncpy(out->platformPath, full, ARRAYSIZE(out->platformPath) - 1u);
                out->platformPath[ARRAYSIZE(out->platformPath) - 1u] = L'\0';
                out->platformBase = reinterpret_cast<unsigned>(entry.modBaseAddr);
                out->foundPlatform = out->platformBase != 0u;
            }
        } else if (_wcsicmp(entry.szModule, kSpoogeDll) == 0) {
            wchar_t full[MAX_PATH] = {};
            if (NormalizedFullPath(entry.szExePath, full, ARRAYSIZE(full))) {
                std::wcsncpy(out->spoogePath, full, ARRAYSIZE(out->spoogePath) - 1u);
                out->spoogePath[ARRAYSIZE(out->spoogePath) - 1u] = L'\0';
                out->spoogeBase = reinterpret_cast<unsigned>(entry.modBaseAddr);
                out->foundSpooge = out->spoogeBase != 0u;
            }
        }
        has = Module32NextW(snap, &entry);
    }
    CloseHandle(snap);
    return out->foundGame && out->foundPlatform && out->foundSpooge &&
        SameGameDirectoryFile(out->gameExePath, out->platformPath, kPlatformDll) &&
        SameGameDirectoryFile(out->gameExePath, out->spoogePath, kSpoogeDll);
}

bool FindRunningGamePid(DWORD* outPid) {
    *outPid = 0u;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W item{};
    item.dwSize = sizeof(item);
    BOOL ok = Process32FirstW(snap, &item);
    while (ok) {
        if (_wcsicmp(item.szExeFile, kGameExe) == 0) {
            *outPid = item.th32ProcessID;
            CloseHandle(snap);
            return true;
        }
        ok = Process32NextW(snap, &item);
    }
    CloseHandle(snap);
    return false;
}

bool FindVerifiedGameProcess(const wchar_t* game_exe_path, DWORD wait_seconds,
                             DWORD desiredAccess, bool requireGuardModules,
                             wchar_t (&outFullExpected)[MAX_PATH],
                             DWORD* outPid, HANDLE* outProcess, ModuleSnapshot* outMods,
                             const std::atomic<bool>* cancel) {
    if (outPid) *outPid = 0u;
    if (outProcess) *outProcess = nullptr;
    if (outMods) *outMods = {};
    if (IsLaunchWaitCancelled(cancel)) return false;
    if (!game_exe_path || !*game_exe_path || wait_seconds == 0u) return false;
    if (!NormalizedFullPath(game_exe_path, outFullExpected, ARRAYSIZE(outFullExpected))) return false;
    if (!VerifyFileSha256(outFullExpected, kGameSha)) return false;
    if (IsLaunchWaitCancelled(cancel)) return false;

    const DWORD budgetMs = wait_seconds > (MAXDWORD / 1000u) ? MAXDWORD : wait_seconds * 1000u;
    bool found = false;
    bool terminalExit = false;
    HANDLE openedProcess = nullptr;
    ModuleSnapshot foundMods{};

    (void)PollLaunchWaitUntil(budgetMs, 5u, cancel, [&]() -> bool {
        if (!openedProcess) {
            DWORD pid = 0u;
            if (!FindRunningGamePid(&pid)) return false;
            if (outPid) *outPid = pid;
            openedProcess = OpenProcess(desiredAccess, FALSE, pid);
            if (!openedProcess) return false;
        }
        if (WaitForSingleObject(openedProcess, 0u) != WAIT_TIMEOUT) {
            CloseHandle(openedProcess);
            openedProcess = nullptr;
            terminalExit = true;
            return true;
        }
        const DWORD pid = GetProcessId(openedProcess);
        ModuleSnapshot mods{};
        const bool haveAllModules = InspectProcessModules(pid, outFullExpected, &mods);
        if (requireGuardModules ? !haveAllModules : !mods.foundGame) {
            return false;
        }
        foundMods = mods;
        found = true;
        return true;
    });

    if (!found || terminalExit || IsLaunchWaitCancelled(cancel)) {
        if (openedProcess) CloseHandle(openedProcess);
        return false;
    }
    if (outMods) *outMods = foundMods;
    if (outProcess) {
        *outProcess = openedProcess;
    } else if (openedProcess) {
        CloseHandle(openedProcess);
    }
    return true;
}

struct WindowSearch {
    DWORD pid;
    HWND hwnd;
};

BOOL CALLBACK FindReadyGameWindow(HWND hwnd, LPARAM lparam) {
    auto* const search = reinterpret_cast<WindowSearch*>(lparam);
    DWORD ownerPid = 0u;
    if (!GetWindowThreadProcessId(hwnd, &ownerPid) || ownerPid != search->pid) return TRUE;
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    if ((GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) == 0L) return TRUE;
    wchar_t title[64] = {};
    if (!GetWindowTextW(hwnd, title, ARRAYSIZE(title)) || std::wcscmp(title, kGameWindowTitle) != 0) return TRUE;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return TRUE;
    if ((client.right - client.left) <= 900 || (client.bottom - client.top) <= 600) return TRUE;
    search->hwnd = hwnd;
    return FALSE;
}

bool ProcessAlive(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!h) return false;
    const DWORD wait = WaitForSingleObject(h, 0u);
    CloseHandle(h);
    return wait == WAIT_TIMEOUT;
}

} // namespace

bool WaitForGameProcess(const wchar_t* game_exe_path,
                        DWORD wait_seconds,
                        DWORD* out_pid,
                        const std::atomic<bool>* cancel) {
    wchar_t fullExpectedGame[MAX_PATH] = {};
    return FindVerifiedGameProcess(
        game_exe_path, wait_seconds, PROCESS_QUERY_INFORMATION | SYNCHRONIZE, false,
        fullExpectedGame, out_pid, nullptr, nullptr, cancel);
}

bool ApplyEarlyBackgroundFocusGuardForGame(const wchar_t* game_exe_path,
                                           DWORD wait_seconds,
                                           DWORD* out_pid,
                                           const std::atomic<bool>* cancel) {
    wchar_t fullExpectedGame[MAX_PATH] = {};
    HANDLE process = nullptr;
    ModuleSnapshot mods{};
    if (!FindVerifiedGameProcess(
            game_exe_path, wait_seconds,
            PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION | SYNCHRONIZE,
            true, fullExpectedGame, out_pid, &process, &mods, cancel)) {
        return false;
    }
    if (IsLaunchWaitCancelled(cancel)) {
        CloseHandle(process);
        return false;
    }

    const lss::dow2::BackgroundFocusGuardPatchOps ops{
        process,
        &ReadBytesRemote,
        &WritePatchWordRemote,
        &RollbackPatchWordRemote,
    };
    const bool patchedOk = lss::dow2::ApplyBackgroundFocusGuardWithOps(
        mods.platformPath, mods.platformBase, mods.spoogePath, mods.spoogeBase, ops);
    CloseHandle(process);
    return patchedOk;
}

bool MoveGameWindowToDisplay(DWORD pid,
                             DWORD wait_seconds,
                             unsigned target_display,
                             bool keep_bottom,
                             const std::atomic<bool>* cancel) {
    if (!pid || wait_seconds == 0u || IsLaunchWaitCancelled(cancel)) return false;
    RECT targetMon{};
    bool haveTarget = false;
    if (target_display != 0u) {
        haveTarget = lss::win32::FindDisplayWorkArea(target_display, &targetMon);
        if (!haveTarget && keep_bottom) {
            haveTarget = lss::win32::FindSecondaryMonitorWorkArea(&targetMon);
        }
    } else {
        haveTarget = lss::win32::FindSecondaryMonitorWorkArea(&targetMon);
    }
    if (!haveTarget || IsLaunchWaitCancelled(cancel)) return false;

    const int targetX = targetMon.left + 40;
    const int targetY = targetMon.top + 40;
    const HWND insertAfter = keep_bottom ? HWND_BOTTOM : nullptr;
    const UINT swpFlags = keep_bottom
        ? (SWP_NOSIZE | SWP_NOACTIVATE)
        : (SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    const DWORD budgetMs = wait_seconds > (MAXDWORD / 1000u) ? MAXDWORD : wait_seconds * 1000u;
    HWND readyHwnd = nullptr;
    bool processExited = false;
    const CancellableWaitOutcome waitOutcome =
        PollLaunchWaitUntil(budgetMs, 20u, cancel, [&]() -> bool {
            if (!ProcessAlive(pid)) {
                processExited = true;
                return true;
            }
            WindowSearch search{pid, nullptr};
            EnumWindows(&FindReadyGameWindow, reinterpret_cast<LPARAM>(&search));
            if (search.hwnd) {
                readyHwnd = search.hwnd;
                return true;
            }
            return false;
        });

    if (waitOutcome != CancellableWaitOutcome::Completed || processExited || !readyHwnd) {
        return false;
    }
    if (!SleepLaunchWaitCancellable(50u, cancel)) return false;
    const BOOL moved = SetWindowPos(
        readyHwnd, insertAfter, targetX, targetY, 0, 0, swpFlags);
    const DWORD confirmDelaysMs[2] = {400u, 1000u};
    for (DWORD delayMs : confirmDelaysMs) {
        if (!SleepLaunchWaitCancellable(delayMs, cancel)) break;
        if (!ProcessAlive(pid) || !IsWindow(readyHwnd)) break;
        RECT rect{};
        if (GetWindowRect(readyHwnd, &rect) &&
            (rect.left < targetMon.left || rect.left >= targetMon.right ||
             rect.top < targetMon.top || rect.top >= targetMon.bottom)) {
            SetWindowPos(
                readyHwnd, insertAfter, targetX, targetY, 0, 0, swpFlags);
        }
    }
    return moved != FALSE;
}

} // namespace lss_launcher
