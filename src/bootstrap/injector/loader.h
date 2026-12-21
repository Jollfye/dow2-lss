// Shared declarations for supported-game discovery and ordered module loading.
// Target identity, injection outcomes and lifetime checks are explicit below.

#ifndef LSS_BOOTSTRAP_LOADER_H
#define LSS_BOOTSTRAP_LOADER_H

#include <windows.h>

namespace obl {

// --- target identity ------------------------------------------------------
extern const char* kExpectedExePath;
extern const char* kExpectedSha256;
extern const DWORD kSteamAppId;
extern const WORD  kExpectedMachine;   // 0x014C

// --- options --------------------------------------------------------------
// Extra modules load after the game-state module in the supplied order. Argument parsing
// refuses a count above this limit before opening the target or injecting.
const unsigned kMaxExtraDlls = 16;

struct Options {
    bool        launch;          // allow launching via Steam
    bool        detectOnly;      // report only, never inject
    bool        selfTest;        // controlled-target injection test
    bool        quiet;
    const char* gameExe;         // default kExpectedExePath
    const char* gameStateDll;     // default: <loader dir>\LSS.dll
    const char* extraDlls[kMaxExtraDlls];   // --dll, repeatable
    unsigned    extraDllCount;
    const char* targetPath;      // --selfTest only
    DWORD       waitSeconds;     // how long to wait for the process to appear
    // --selfTest only: terminate the controlled target after this many extra
    // modules to check that later injections stop when the target has exited.
    int         selfTestKillAfter;   // -1 = never
};

// --- results --------------------------------------------------------------
enum ResultCode {
    RESULT_SUCCESS = 0,   // hooked, or already hooked
    RESULT_FAILURE = 2,   // fail-closed condition; nothing was injected
    RESULT_WARN    = 3    // injected but not confirmed
};

// --- injection outcomes ---------------------------------------------------
// Injection outcomes distinguish target exit, unreadable state, not-ready
// state and module mismatch without parsing a human-readable message.
// Only INJECT_NOT_READY is transient. Everything else is final: the caller must
// never retry it, and it must be able to tell the classes apart.
enum InjectOutcome {
    INJECT_NONE = 0,          // nothing was attempted
    INJECT_OK,                // the module is loaded, and the loader put it there
    INJECT_ALREADY_LOADED,    // it was already there (also success)
    INJECT_TARGET_GONE,       // the target process has exited: final
    INJECT_TARGET_UNREADABLE, // it exists but cannot be opened/queried: final
    INJECT_NOT_READY,         // alive but not ready yet: the ONE retryable class
    INJECT_SITE_MISMATCH,     // the target's modules do not match this loader's: final
    INJECT_MODULE_REFUSED,    // the target's LoadLibraryA returned NULL: final
    INJECT_FAILED             // any other permanent failure: final
};

const char* InjectOutcomeName(InjectOutcome o);   // "OK", "TARGET_GONE", ...
const char* InjectOutcomeNote(InjectOutcome o);   // one line: what it means
const char* InjectOutcomeCheck(InjectOutcome o);  // the check that decided it

// Per-module injection report: the four facts every --dll must be reported with.
struct InjectReport {
    InjectOutcome outcome;
    unsigned long base;        // remote module base (0 when nothing loaded)
    char          route[8];    // "A", "B", "C" - or "-" when there was no lookup
    char          sha256[80];  // SHA-256 of the file that was loaded
    char          name[96];    // the leaf name the loader loaded
};

void InitInjectReport(InjectReport* r, const char* dllPath);

// --- process utilities ----------------------------------------------------
bool  FindProcessByExeName(const char* exeName, DWORD* pidOut, char* pathOut, unsigned pathCap);
bool  GetProcessImagePath(DWORD pid, char* pathOut, unsigned cap);
bool  IsModuleLoaded(DWORD pid, const char* moduleName, unsigned long* baseOut);
bool  GetModuleInfo(DWORD pid, const char* moduleName, unsigned long* baseOut,
                    unsigned long* sizeOut);
bool  SamePath(const char* a, const char* b);
bool  FileSha256Hex(const char* path, char* hexOut, unsigned cap);
bool  FilePeMachine(const char* path, WORD* machineOut);
bool  RunAndWait(const char* cmdLine, DWORD timeoutMs, DWORD* exitCodeOut);
void  Out(const char* fmt, ...);
void  OutAlways(const char* fmt, ...);

// --- target liveness ------------------------------------------------------
// The loader holds ONE handle to the target for the whole run, opened while the
// target is known to be alive. That handle is what makes "the target is gone"
// answerable at any later moment, cheaply and without another OpenProcess:
// a terminated process object stays usable and becomes signalled, so
// WaitForSingleObject(handle, 0) reports the death immediately.
enum TargetStatus { TARGET_ALIVE = 0, TARGET_EXITED, TARGET_UNKNOWN };

HANDLE       OpenTargetProcess(DWORD pid, char* reasonOut, unsigned reasonCap);
TargetStatus QueryTargetStatus(HANDLE proc, DWORD* exitCodeOut, DWORD* errorOut);
const char*  TargetStatusName(TargetStatus s);

// --- module list of another process ---------------------------------------
// Three outcomes, because they mean three different things and the old single
// bool conflated them (see the injector's history note).
enum ModuleLookup {
    MODULE_FOUND = 0,        // the list was read and holds the module
    MODULE_NOT_IN_LIST,      // the list was read and does NOT hold the module
    MODULE_LIST_UNREADABLE   // the process could not be opened, or its list could not be read
};

ModuleLookup LookupModule(DWORD pid, const char* moduleName, unsigned long* baseOut,
                          unsigned long* sizeOut, DWORD* errorOut, unsigned long* countOut);

// --- launching ------------------------------------------------------------
bool LaunchThroughSteam(const Options& o, char* steamExeOut, unsigned cap);
bool WaitForGameProcess(const Options& o, DWORD* pidOut, char* pathOut, unsigned pathCap);

// --- injection ------------------------------------------------------------
// Verifies the target, refuses to inject twice, loads `dllPath` with
// LoadLibraryA inside the target and reports the remote HMODULE. `proc` is the
// caller-owned target handle from OpenTargetProcess(). The outcome is written to
// *reportOut (when given) and is the ONLY thing the caller may branch on.
bool InjectLibrary(HANDLE proc, DWORD pid, const char* dllPath, InjectReport* reportOut,
                   char* reasonOut, unsigned reasonCap);

// The runtime bootstrap resolves the wide Win32 entry point against its held
// target handle. Only INJECT_NOT_READY is transient; it does not inject anything.
InjectOutcome ResolveWideLoadLibrary(HANDLE proc, DWORD pid, unsigned long* addressOut);

// InjectLibrary with the bounded retry the transient case needs. Retries ONLY
// INJECT_NOT_READY, at most obl::kInjectMaxAttempts times, obl::kInjectAttemptGapMs
// apart, and checks the target's liveness before every attempt - so a target that
// has died fails on the first attempt with TARGET_GONE instead of being retried.
extern const int   kInjectMaxAttempts;    // 10
extern const DWORD kInjectAttemptGapMs;   // 200
bool InjectWithRetry(HANDLE proc, DWORD pid, const char* dllPath, InjectReport* reportOut,
                     char* reasonOut, unsigned reasonCap,
                     int* attemptsOut, unsigned* elapsedMsOut);

// --- log confirmation -----------------------------------------------------
// Searches candidate diagnostics log directories beside the module or target:
//   <dll dir>/LSS/Logs/
//   <target dir>/LSS/Logs/
enum LogVerdict { LOG_NONE, LOG_ABORT, LOG_READY };
LogVerdict CheckGameStateLog(const char* gameStateDll, const char* targetExe, DWORD pid,
                            unsigned waitMs, char* pathOut, unsigned pathCap,
                            char* detailOut, unsigned detailCap);

// A comparison module may log under its original name even when staged
// under a different DLL name. Search the derived path first, then accept
// a per-process module log only when it grew after the pre-injection snapshot.
const unsigned kMaxModuleLogs = 24;

struct ModuleLogBaseline {
    unsigned count;
    char     names[kMaxModuleLogs][128];
    DWORD    sizes[kMaxModuleLogs];
};

void SnapshotModuleLogs(const char* dllPath, DWORD pid, ModuleLogBaseline* out);
bool CheckModuleLog(const char* dllPath, DWORD pid, unsigned waitMs,
                    const ModuleLogBaseline* baseline, char* pathOut, unsigned pathCap);

} // namespace obl

#endif // LSS_BOOTSTRAP_LOADER_H
