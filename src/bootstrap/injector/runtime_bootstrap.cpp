// Runtime bootstrap: one verified runtime image and its operational status.
// The player starts the game; this component never launches Steam or the game.
#include "runtime_bootstrap.h"
#include "loader.h"
#include "../verification/runtime_image.h"
#include "../verification/runtime_status.h"
#include "../verification/supported_game.h"
#include "runtime_build_identity.h" // generated from the actual linked LSS.dll

#include <stdio.h>
#include <tlhelp32.h>
#include <wchar.h>

namespace {

const DWORD kPathCapacity = 520u;
const DWORD kStartupTimeoutMs = 90000u;
// The former helper had an outer wait of game_wait_seconds plus 150 seconds.
const DWORD kBootstrapGraceMs = 150000u;
const unsigned kResolutionAttempts = 10u;
const DWORD kResolutionGapMs = 200u;

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE value = 0) : value_(value) {}
    ~ScopedHandle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    HANDLE get() const { return value_; }
private:
    ScopedHandle(const ScopedHandle&);
    ScopedHandle& operator=(const ScopedHandle&);
    HANDLE value_;
};

// One absolute budget covers the complete in-process bootstrap. Each blocking
// wait below is capped to its remaining time; a failed/indeterminate remote
// thread is never retried. Synchronous Win32 queries cannot be preempted.
class BootstrapDeadline {
public:
    explicit BootstrapDeadline(DWORD game_wait_seconds)
        : start_(GetTickCount()), budget_(game_wait_seconds * 1000u + kBootstrapGraceMs) {}
    DWORD Clamp(DWORD maximum) const {
        const DWORD elapsed = GetTickCount() - start_;
        if (elapsed >= budget_) return 0u;
        const DWORD left = budget_ - elapsed;
        return left < maximum ? left : maximum;
    }
private:
    DWORD start_;
    DWORD budget_;
};

enum class ProcessSearch { None, Found, Multiple, Unavailable };

ProcessSearch FindGame(DWORD* pid) {
    ScopedHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (snapshot.get() == INVALID_HANDLE_VALUE) return ProcessSearch::Unavailable;
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.get(), &entry)) return ProcessSearch::Unavailable;
    unsigned count = 0;
    do {
        if (!lstrcmpiW(entry.szExeFile, L"DOW2.exe")) {
            *pid = entry.th32ProcessID;
            if (++count > 1u) return ProcessSearch::Multiple;
        }
    } while (Process32NextW(snapshot.get(), &entry));
    if (GetLastError() != ERROR_NO_MORE_FILES) return ProcessSearch::Unavailable;
    return count == 1u ? ProcessSearch::Found : ProcessSearch::None;
}

bool ProcessAlive(HANDLE process) { return WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }

bool WaitForGameImage(HANDLE process, const wchar_t* path,
                      const lss_bootstrap::VerifiedImage& image, const BootstrapDeadline& deadline) {
    for (unsigned attempt = 0; attempt < kResolutionAttempts; ++attempt) {
        if (!deadline.Clamp(1u)) return false;
        if (lss_bootstrap::RunningGameMatches(process, path, image)) return true;
        const DWORD wait = deadline.Clamp(kResolutionGapMs);
        if (attempt + 1u == kResolutionAttempts || !wait ||
            WaitForSingleObject(process, wait) != WAIT_TIMEOUT) return false;
    }
    return false;
}

// A not-yet-published module list and LoadLibrary resolution may be retried,
// but no remote thread is ever started a second time in this bootstrap run.
bool ResolveLoadAddress(HANDLE process, DWORD pid, unsigned long* address,
                        const BootstrapDeadline& deadline) {
    for (unsigned attempt = 0; attempt < kResolutionAttempts; ++attempt) {
        if (!deadline.Clamp(1u)) return false;
        const obl::InjectOutcome outcome = obl::ResolveWideLoadLibrary(process, pid, address);
        if (outcome == obl::INJECT_OK) return true;
        if (outcome != obl::INJECT_NOT_READY || attempt + 1u == kResolutionAttempts) return false;
        const DWORD wait = deadline.Clamp(kResolutionGapMs);
        if (!wait || WaitForSingleObject(process, wait) != WAIT_TIMEOUT) return false;
    }
    return false;
}

// Refuse a pre-existing same-leaf image; its loaded bytes cannot be established
// by looking up the current path alone. The normal launcher starts a fresh game.
bool NoRuntimeLoaded(HANDLE process, const BootstrapDeadline& deadline) {
    for (unsigned attempt = 0; attempt < kResolutionAttempts; ++attempt) {
        if (!deadline.Clamp(1u)) return false;
        unsigned count = 0;
        HMODULE module = 0;
        wchar_t path[kPathCapacity] = {};
        if (lss_bootstrap::FindRuntimeModule(process, &count, &module, path, kPathCapacity))
            return count == 0;
        const DWORD wait = deadline.Clamp(kResolutionGapMs);
        if (attempt + 1u == kResolutionAttempts || !wait ||
            WaitForSingleObject(process, wait) != WAIT_TIMEOUT) return false;
    }
    return false;
}

enum class LoadResult { Loaded, Failed, Unconfirmed };

LoadResult LoadRuntime(HANDLE process, unsigned long address, const wchar_t* path,
                       const lss_bootstrap::VerifiedImage& image, const BootstrapDeadline& deadline) {
    if (!deadline.Clamp(1u)) return LoadResult::Unconfirmed;
    const SIZE_T bytes = (wcslen(path) + 1u) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(process, 0, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) return LoadResult::Failed;
    SIZE_T written = 0;
    if (!WriteProcessMemory(process, remote, path, bytes, &written) || written != bytes) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return LoadResult::Failed;
    }
    if (!deadline.Clamp(1u)) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return LoadResult::Unconfirmed;
    }
    ScopedHandle thread(CreateRemoteThread(process, 0, 0,
        reinterpret_cast<LPTHREAD_START_ROUTINE>(static_cast<ULONG_PTR>(address)), remote, 0, 0));
    if (!thread.get()) {
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return LoadResult::Failed;
    }
    HANDLE waits[2] = { thread.get(), process };
    const DWORD wait = deadline.Clamp(30000u);
    const DWORD state = wait ? WaitForMultipleObjects(2, waits, FALSE, wait) : WAIT_TIMEOUT;
    if (state != WAIT_OBJECT_0) {
        // The remote thread might still use the string. Keep its allocation in
        // the target until process exit; never retry after an indeterminate load.
        return state == WAIT_OBJECT_0 + 1u ? LoadResult::Failed : LoadResult::Unconfirmed;
    }
    DWORD remote_module = 0;
    const bool have_module = GetExitCodeThread(thread.get(), &remote_module) && remote_module != 0;
    const bool released = VirtualFreeEx(process, remote, 0, MEM_RELEASE) != 0;
    if (!have_module || !released || !ProcessAlive(process)) return LoadResult::Failed;

    unsigned count = 0;
    HMODULE module = 0;
    wchar_t actual[kPathCapacity] = {};
    wchar_t full[kPathCapacity] = {};
    const bool verified = lss_bootstrap::FindRuntimeModule(process, &count, &module, actual, kPathCapacity) &&
           count == 1u && reinterpret_cast<ULONG_PTR>(module) == remote_module &&
           lss_bootstrap::FullPath(actual, full, kPathCapacity) && lstrcmpiW(full, path) == 0 &&
           image.MatchesPath(full) && image.MatchesMappedImage(process, module) &&
           ProcessAlive(process);
    return verified ? LoadResult::Loaded : LoadResult::Failed;
}

int Run(const wchar_t* game_input, const wchar_t* runtime_input, DWORD wait_seconds) {
    using namespace lss_bootstrap;
    if (!game_input || !runtime_input || wait_seconds < 5u || wait_seconds > 3600u) return 2;
    const BootstrapDeadline deadline(wait_seconds);
    if (lss::bootstrap::kRuntimeIdentityComplete != 1u || !lss::bootstrap::kRuntimeImageSize) {
        puts("The game files could not be verified. Please restore the complete LSS package.");
        return 2;
    }
    wchar_t game[kPathCapacity] = {};
    wchar_t runtime[kPathCapacity] = {};
    if (!FullPath(game_input, game, kPathCapacity) ||
        !FullPath(runtime_input, runtime, kPathCapacity) || !RuntimePathForGame(game, runtime)) {
        puts("The game installation path is not supported. Please select the game folder again.");
        return 2;
    }
    VerifiedImage game_image;
    VerifiedImage runtime_image;
    if (!game_image.Open(game, LSS_SUPPORTED_GAME_SHA256, 0, false) ||
        !runtime_image.Open(runtime, lss::bootstrap::kRuntimeImageSha256,
                            lss::bootstrap::kRuntimeImageSize, true)) {
        puts("The game or LSS files could not be verified. Please restore the matching files.");
        return 2;
    }

    puts("Waiting for the game to start...");
    const DWORD started = GetTickCount();
    DWORD pid = 0;
    for (;;) {
        if (!deadline.Clamp(1u)) return 3;
        const ProcessSearch found = FindGame(&pid);
        if (found == ProcessSearch::Found) break;
        if (found == ProcessSearch::Multiple || found == ProcessSearch::Unavailable) {
            puts("The game process could not be identified. Close the game and try again.");
            return 2;
        }
        if (GetTickCount() - started >= wait_seconds * 1000u || !deadline.Clamp(1u)) {
            puts("The game did not start in time. Please try again.");
            return 3;
        }
        const DWORD pause = deadline.Clamp(200u);
        if (!pause) return 3;
        Sleep(pause);
    }
    const DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                         PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE;
    ScopedHandle process(OpenProcess(access, FALSE, pid));
    if (!process.get() || GetProcessId(process.get()) != pid || !ProcessAlive(process.get()) ||
        !WaitForGameImage(process.get(), game, game_image, deadline)) {
        puts("The running game could not be verified. Close it and try again.");
        return deadline.Clamp(1u) ? 2 : 3;
    }
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(process.get(), &created, &exited, &kernel, &user) ||
        (!created.dwHighDateTime && !created.dwLowDateTime)) {
        puts("The running game could not be identified. Close it and try again.");
        return 2;
    }
    if (!NoRuntimeLoaded(process.get(), deadline)) {
        puts("LSS could not start in this game session. Close the game and try again.");
        return deadline.Clamp(1u) ? 2 : 3;
    }
    unsigned long address = 0;
    if (!ResolveLoadAddress(process.get(), pid, &address, deadline) || !address ||
        !RunningGameMatches(process.get(), game, game_image) || !NoRuntimeLoaded(process.get(), deadline)) {
        puts("LSS could not start in this game session. Close the game and try again.");
        return deadline.Clamp(1u) ? 2 : 3;
    }
    const LoadResult loaded = LoadRuntime(process.get(), address, runtime, runtime_image, deadline);
    if (loaded == LoadResult::Unconfirmed) {
        puts("LSS did not confirm startup. Close the game and try again.");
        return 3;
    }
    if (loaded != LoadResult::Loaded) {
        puts("LSS could not start in this game session. Close the game and try again.");
        return 2;
    }
    puts("Starting Last Stand Solo...");
    RuntimeStatusDetail detail = {};
    const DWORD status_wait = deadline.Clamp(kStartupTimeoutMs);
    if (!status_wait) return 3;
    const RuntimeStatusResult status = WaitForRuntimeStatus(process.get(), status_wait, &detail);
    if (status == RuntimeStatusResult::Ready) {
        if (!deadline.Clamp(1u)) return 3;
        puts("Last Stand Solo is ready.");
        return 0;
    }
    if (status == RuntimeStatusResult::Timeout) {
        puts("LSS did not confirm it was ready in time. Close the game and try again.");
        return 3;
    }
    puts("LSS could not finish starting. Close the game and try again.");
    return 2;
}

} // namespace

namespace lss_bootstrap {

BootstrapResult RunVerifiedRuntime(const wchar_t* game, const wchar_t* runtime,
                                   unsigned game_wait_seconds) {
    const int result = Run(game, runtime, game_wait_seconds);
    return result == 0 ? BootstrapResult::Ready :
           result == 3 ? BootstrapResult::Unconfirmed : BootstrapResult::Failed;
}

} // namespace lss_bootstrap
