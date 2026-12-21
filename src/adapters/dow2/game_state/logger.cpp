#include "logger.h"
#include "jsonbuf.h"

#include <windows.h>

#include "../runtime/services/diagnostics_sink.h"

namespace lss::game_state {
namespace {

volatile LONG g_sequence = 0;
volatile LONG g_dropped = 0;
volatile LONG g_trace_requested = 1;
DWORD g_started = 0;
char g_directory[lss::kSettingsPathMax] = {};

void QueueGameStateRecord(const char* line) {
    lss::runtime::DiagnosticsSink& sink = lss::runtime::LastStandDiagnostics();
    if (!line || !LoggerTracingEnabled()) return;
    unsigned length = 0u;
    while (length < lss::runtime::kDiagnosticsRecordMax && line[length]) ++length;
    if (length == lss::runtime::kDiagnosticsRecordMax ||
        (length == lss::runtime::kDiagnosticsRecordMax - 1u && line[length - 1u] != '\n')) {
        sink.TryWriteLine(lss::runtime::DiagnosticChannel::Trace,
            lss::runtime::ComponentId::GameState, line,
            lss::runtime::kDiagnosticsRecordMax);
        InterlockedIncrement(&g_dropped);
        return;
    }
    if (length && line[length - 1u] == '\n') --length;
    if (length < 2u || line[0] != '{' || line[length - 1u] != '}') {
        sink.TryWriteLine(lss::runtime::DiagnosticChannel::Trace,
            lss::runtime::ComponentId::GameState, 0, 0);
        InterlockedIncrement(&g_dropped);
        return;
    }
    if (sink.TryWriteLine(lss::runtime::DiagnosticChannel::Trace,
            lss::runtime::ComponentId::GameState, line, length) !=
        lss::runtime::DiagnosticsWriteResult::Queued) {
        InterlockedIncrement(&g_dropped);
    }
}

} // namespace

bool LoggerStart(const void*) { return false; }
void LoggerBeginRuntime() { g_started = GetTickCount(); }
bool LoggerStartAt(const char* directory) {
    if (directory) lstrcpynA(g_directory, directory, sizeof(g_directory));
    return lss::runtime::LastStandDiagnostics().ShouldLog() ||
           lss::runtime::LastStandDiagnostics().ShouldTrace();
}
void LoggerStop() {}
void LoggerFlushClose(const char*) {}
bool LoggerEnabled() { return LoggerTracingEnabled(); }
void LoggerSetTracingEnabled(bool enabled) {
    InterlockedExchange(&g_trace_requested, enabled ? 1 : 0);
}
bool LoggerTracingEnabled() {
    return InterlockedCompareExchange(&g_trace_requested, 0, 0) != 0 &&
           lss::runtime::LastStandDiagnostics().ShouldTrace();
}
void LogLine(const char* line) { QueueGameStateRecord(line); }
void LogDirect(const char* line) { QueueGameStateRecord(line); }
unsigned LoggerNextSeq() { return static_cast<unsigned>(InterlockedIncrement(&g_sequence)); }
unsigned long LoggerNowMs() { return GetTickCount() - g_started; }
void LoggerWallClock(char* out, unsigned outSize) {
    if (!out || !outSize) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char text[40] = {};
    wsprintfA(text, "%04u-%02u-%02u %02u:%02u:%02u.%03u",
              static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
              static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
              static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
              static_cast<unsigned>(st.wMilliseconds));
    lstrcpynA(out, text, outSize);
}
const char* LoggerPath() { return g_directory; }
const char* LoggerDirSource() { return "runtime_diagnostics_sink"; }
unsigned long LoggerDropped() { return static_cast<unsigned long>(InterlockedCompareExchange(&g_dropped, 0, 0)); }

} // namespace lss::game_state
