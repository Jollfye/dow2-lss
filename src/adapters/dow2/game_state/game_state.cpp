#include "game_state.h"
#include "build_profile.h"
#include "../runtime/game_image/component_contract.h"
#include "hook_support.h"
#include "jsonbuf.h"
#include "logger.h"

#include <windows.h>

namespace lss::game_state {

namespace {
const char kDllName[] = "LSS.dll";
const char kVersion[] = "1.0.0";
} // namespace

static bool GameStateInitWithPolicy(const void* dll_instance,
                                   bool logs, bool tracing,
                                   bool require_log, const char* runtime_log_dir) {
    LoggerBeginRuntime();
    LoggerSetTracingEnabled(tracing);
    if (logs || tracing) {
        const bool started = require_log ? LoggerStart(dll_instance) : LoggerStartAt(runtime_log_dir);
        if (!started && require_log) return false;
    }

    if (LoggerTracingEnabled()) {
        char ts[40];
        LoggerWallClock(ts, sizeof(ts));
        JsonBuf j;
        j.raw("{\"ev\":\"game_state_start\",");
        j.kvStr("dll", kDllName);
        j.kvStr("version", kVersion);
        j.kvDec("t_ms", 0);
        j.kvStr("ts", ts);
        j.kvDec("pid", (long long)GetCurrentProcessId());
        j.kvDec("tid", (long long)GetCurrentThreadId());
        j.kvStr("log", LoggerPath());
        j.kvStr("log_dir_source", LoggerDirSource());
        j.kvHex("main_module", (unsigned long)(ULONG_PTR)GetModuleHandleA(0));
        j.kvStr("target", "DOW2.exe 3.19.0.0 (PE32/x86)");
        j.kvStr("target_sha256", kExpectedSha256);
        j.kvHex("analysed_image_base", kAnalysedImageBase);
        j.kvStr("mode", "read_only_validation_gate");
        j.closeObject();
        LogLine(j.c_str());
    }

    bool ok = HooksInstall();

    {
        bool patched = ValidateHookEntryPatched();
        bool verified = ValidateHookDetourVerified();
        bool trampoline = ValidateHookTrampolineReady();
        bool chain = patched && verified && trampoline;
        if (LoggerTracingEnabled()) {
            JsonBuf j;
            j.raw("{\"ev\":\"game_state_ready\",");
            j.kvBool("validate_entry_patched", patched);
            j.kvBool("validate_detour_target_verified", verified);
            j.kvBool("body_trampoline_ready", trampoline);
            j.kvBool("validate_hook_active", chain);
            j.kvBool("module_base_expected", ModuleBaseExpected());
            j.kvHex("module_base", ModuleBase());
            j.closeObject();
            LogLine(j.c_str());
        }
        if (!chain) ok = false;
    }
    return ok;
}

bool GameStateInit(const void* dll_instance) {
    return GameStateInitWithPolicy(dll_instance, true, true, true, 0);
}

bool GameStateInitForRuntime(const void* dll_instance,
                            const lss::DiagnosticsSettings& diagnostics,
                            const char* diagnostics_directory_utf8) {
    (void)diagnostics_directory_utf8;
    return GameStateInitWithPolicy(dll_instance, diagnostics.logs, diagnostics.tracing,
                                  false, diagnostics_directory_utf8);
}

void GameStateStopFast() {
    if (!LoggerTracingEnabled()) {
        LoggerFlushClose(0);
        return;
    }
    char ts[40];
    LoggerWallClock(ts, sizeof(ts));
    JsonBuf j;
    j.raw("{\"ev\":\"game_state_stop\",");
    j.kvStr("reason", "process_detach");
    j.kvStr("ts", ts);
    j.kvDec("t_ms", (long long)LoggerNowMs());
    j.kvDec("validate_calls", (long long)ValidateCallCount());
    j.kvDec("startgame_validates", (long long)StartGameValidateCount());
    j.kvDec("validate_lines_truncated", (long long)ValidateTruncatedLineCount());
    j.kvDec("log_lines_dropped", (long long)LoggerDropped());
    j.closeObject();
    LoggerFlushClose(j.c_str());
}

} // namespace lss::game_state
