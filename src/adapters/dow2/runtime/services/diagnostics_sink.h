#ifndef LSS_RUNTIME_DIAGNOSTICS_SINK_H
#define LSS_RUNTIME_DIAGNOSTICS_SINK_H

#include "../game_image/component_contract.h"

namespace lss {
namespace runtime {

// The existing GameState permits a 16,384-byte JSON line and has 512 queue
// slots. A record must fit in full, including its final newline; it is never
// truncated by this sink. One bounded queue serves the process-lifetime sink.
enum { kDiagnosticsRecordMax = 16384u, kDiagnosticsQueueRecords = 512u };

enum class DiagnosticChannel : unsigned { Log = 0, Trace = 1 };
enum class DiagnosticsWriteResult : unsigned {
    Queued = 0, NotEnabled, InvalidRecord, RecordTooLong, Busy, QueueFull
};

struct DiagnosticsCounters {
    unsigned queued;
    unsigned written;
    unsigned contention_drops;
    unsigned queue_full_drops;
    unsigned invalid_records;
    unsigned oversized_records;
    unsigned io_failures;
};

struct DiagnosticsState;

// Host-initialized once before component activation. Requested flags are
// independent; trace-only starts an output writer and probe-only does not.
// ShouldLog/ShouldTrace additionally require a usable sink. Guard the entire
// formatting/argument evaluation with the appropriate predicate. Required
// hooks, captures, identity, synchronization and readiness never depend on it.
class DiagnosticsSink {
public:
    bool LogsRequested() const;
    bool TracingRequested() const;
    bool DeveloperProbesEnabled() const;
    bool ShouldLog() const;
    bool ShouldTrace() const;

    // Nonblocking admission: no file I/O or waiting for another writer occurs
    // on the caller. length is the complete byte count (no terminating NUL).
    // The caller must reject a truncated JSON buffer before calling; this sink
    // does not parse JSON. Records with NUL or embedded line breaks are refused.
    // Queued means copied intact, not persisted. The process can exit before a
    // queued record is written; counters expose drops and later I/O failures.
    DiagnosticsWriteResult TryWriteLine(DiagnosticChannel channel, ComponentId component,
                                        const char* record, unsigned length);
    DiagnosticsCounters Counters() const;

private:
    DiagnosticsSink();
    DiagnosticsSink(const DiagnosticsSink&);
    DiagnosticsSink& operator=(const DiagnosticsSink&);
    friend DiagnosticsSink& LastStandDiagnostics();
    friend bool InitializeLastStandDiagnostics(const DiagnosticsSettings&, const char*, const char**);
    DiagnosticsState* state_;
};

// The host calls initialization once, outside loader lock, after resolving an
// absolute UTF-8 LSS\Logs directory. It remains alive after component failure
// while retained hooks can call it. Optional output failure returns false and a
// stable named reason, but never makes runtime identity/readiness fail. No
// shutdown, flush or join is performed from DLL_PROCESS_DETACH.
DiagnosticsSink& LastStandDiagnostics();
bool InitializeLastStandDiagnostics(const DiagnosticsSettings& settings,
                                    const char* diagnostics_directory_utf8,
                                    const char** reason);

} // namespace runtime
} // namespace lss

#endif // LSS_RUNTIME_DIAGNOSTICS_SINK_H
