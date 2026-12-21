#include "diagnostics_sink.h"

#include <string.h>
#include <wchar.h>

namespace lss {
namespace runtime {

struct DiagnosticRecord {
    unsigned length;
    char text[kDiagnosticsRecordMax];
};

struct DiagnosticsState {
    volatile LONG initialized;
    volatile LONG logs_requested;
    volatile LONG tracing_requested;
    volatile LONG probes_requested;
    volatile LONG output_ready;
    volatile LONG queued;
    volatile LONG written;
    volatile LONG contention_drops;
    volatile LONG queue_full_drops;
    volatile LONG invalid_records;
    volatile LONG oversized_records;
    volatile LONG io_failures;
    CRITICAL_SECTION queue_lock;
    HANDLE file;
    HANDLE event;
    HANDLE writer;
    unsigned head, tail, count;
    DiagnosticRecord records[kDiagnosticsQueueRecords];
};

namespace {

DiagnosticsState g_state = {};
const unsigned kDirectoryGuardMax = 260u;

LONG AtomicRead(volatile LONG* value) { return InterlockedCompareExchange(value, 0, 0); }

void CloseDirectoryGuards(HANDLE* handles, unsigned count) {
    while (count) CloseHandle(handles[--count]);
}

bool HoldDirectory(const wchar_t* path, HANDLE* handles, unsigned* count) {
    if (*count >= kDirectoryGuardMax) return false;
    HANDLE directory = CreateFileW(path, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, 0);
    if (directory == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (!GetFileInformationByHandle(directory, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(directory);
        return false;
    }
    handles[(*count)++] = directory;
    return true;
}

// Hold each ancestor without delete sharing while the output is opened. The
// host supplies the absolute game-root/LSS/Logs path; reject device, reparse,
// relative or noncanonical paths and do not fall back to a different folder.
bool HoldDiagnosticsDirectories(const wchar_t* input, wchar_t* directory,
                                unsigned capacity, HANDLE* handles, unsigned* count) {
    *count = 0u;
    if (!input || !*input) return false;
    const unsigned length = static_cast<unsigned>(wcslen(input));
    if (length < 8u || length >= capacity) return false;
    const DWORD canonicalLength = GetFullPathNameW(input, capacity, directory, 0);
    if (!canonicalLength || canonicalLength >= capacity || lstrcmpiW(directory, input) != 0)
        return false;
    for (unsigned i = 0u; i < length; ++i)
        if (directory[i] == L'/' || directory[i] == L'*' || directory[i] == L'?' ||
            (directory[i] == L':' && i != 1u)) return false;
    const wchar_t* logs = wcsrchr(directory, L'\\');
    if (!logs || lstrcmpiW(logs + 1, L"Logs") != 0) return false;
    wchar_t* prior = const_cast<wchar_t*>(logs);
    *prior = L'\0';
    const wchar_t* lss = wcsrchr(directory, L'\\');
    const bool namedLss = lss && lstrcmpiW(lss + 1, L"LSS") == 0;
    *prior = L'\\';
    if (!namedLss) return false;

    unsigned rootEnd = 0u;
    if (((directory[0] >= L'A' && directory[0] <= L'Z') ||
         (directory[0] >= L'a' && directory[0] <= L'z')) &&
        directory[1] == L':' && directory[2] == L'\\') {
        rootEnd = 3u;
    } else if (directory[0] == L'\\' && directory[1] == L'\\' &&
               directory[2] != L'?' && directory[2] != L'.') {
        wchar_t* serverEnd = wcschr(directory + 2, L'\\');
        wchar_t* shareEnd = serverEnd ? wcschr(serverEnd + 1, L'\\') : 0;
        if (!serverEnd || serverEnd == directory + 2 || !shareEnd || shareEnd == serverEnd + 1)
            return false;
        rootEnd = static_cast<unsigned>(shareEnd - directory) + 1u;
    } else return false;

    wchar_t savedRoot = directory[rootEnd];
    directory[rootEnd] = L'\0';
    const bool rootHeld = HoldDirectory(directory, handles, count);
    directory[rootEnd] = savedRoot;
    if (!rootHeld) return false;

    unsigned start = rootEnd;
    for (unsigned i = rootEnd; i <= length; ++i) {
        if (directory[i] != L'\\' && directory[i] != L'\0') continue;
        if (i == start || directory[i - 1u] == L' ' || directory[i - 1u] == L'.') {
            CloseDirectoryGuards(handles, *count); *count = 0u; return false;
        }
        const wchar_t saved = directory[i];
        directory[i] = L'\0';
        bool okay = true;
        if (!saved && !CreateDirectoryW(directory, 0) && GetLastError() != ERROR_ALREADY_EXISTS)
            okay = false;
        if (okay) okay = HoldDirectory(directory, handles, count);
        directory[i] = saved;
        if (!okay) { CloseDirectoryGuards(handles, *count); *count = 0u; return false; }
        start = i + 1u;
    }
    return true;
}

DWORD WINAPI DiagnosticsWriter(LPVOID parameter) {
    DiagnosticsState* state = static_cast<DiagnosticsState*>(parameter);
    for (;;) {
        if (WaitForSingleObject(state->event, INFINITE) != WAIT_OBJECT_0) {
            InterlockedIncrement(&state->io_failures);
            InterlockedExchange(&state->output_ready, 0);
            return 1u;
        }
        for (;;) {
            DiagnosticRecord record;
            EnterCriticalSection(&state->queue_lock);
            const bool present = state->count != 0u;
            if (present) {
                const DiagnosticRecord& source = state->records[state->head];
                record.length = source.length;
                memcpy(record.text, source.text, source.length);
                state->head = (state->head + 1u) % kDiagnosticsQueueRecords;
                --state->count;
            }
            LeaveCriticalSection(&state->queue_lock);
            if (!present) break;
            DWORD written = 0u;
            if (!WriteFile(state->file, record.text, record.length, &written, 0) ||
                written != record.length) {
                InterlockedIncrement(&state->io_failures);
                InterlockedExchange(&state->output_ready, 0);
                return 1u;
            }
            InterlockedIncrement(&state->written);
        }
    }
}

bool OpenOutput(DiagnosticsState* state, const char* directoryUtf8, const char** reason) {
    wchar_t input[kSettingsPathMax] = {};
    if (!directoryUtf8 || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            directoryUtf8, -1, input, kSettingsPathMax)) {
        if (reason) *reason = "diagnostics_path_invalid";
        return false;
    }
    HANDLE guards[kDirectoryGuardMax] = {};
    unsigned guardCount = 0u;
    wchar_t directory[kSettingsPathMax] = {};
    if (!HoldDiagnosticsDirectories(input, directory, kSettingsPathMax, guards, &guardCount)) {
        if (reason) *reason = "diagnostics_directory_unavailable";
        return false;
    }
    FILETIME created, exited, kernel, user;
    wchar_t path[kSettingsPathMax] = {};
    bool valid = GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) != 0;
    int length = valid ? _snwprintf(path, kSettingsPathMax,
        L"%ls\\last-stand-%lu-%08lX%08lX.log", directory,
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long>(created.dwHighDateTime),
        static_cast<unsigned long>(created.dwLowDateTime)) : -1;
    valid = valid && length > 0 && static_cast<unsigned>(length) < kSettingsPathMax;
    HANDLE file = valid ? CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, 0) : INVALID_HANDLE_VALUE;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (file != INVALID_HANDLE_VALUE && (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))) {
        CloseHandle(file); file = INVALID_HANDLE_VALUE;
    }
    CloseDirectoryGuards(guards, guardCount);
    if (file == INVALID_HANDLE_VALUE) {
        if (reason) *reason = "diagnostics_file_open_failed";
        return false;
    }
    state->file = file;
    InitializeCriticalSection(&state->queue_lock);
    state->event = CreateEventW(0, FALSE, FALSE, 0);
    if (state->event) state->writer = CreateThread(0, 0, &DiagnosticsWriter, state, 0, 0);
    if (!state->writer) {
        if (state->event) CloseHandle(state->event);
        CloseHandle(state->file);
        state->event = 0; state->file = 0;
        DeleteCriticalSection(&state->queue_lock);
        if (reason) *reason = "diagnostics_writer_start_failed";
        return false;
    }
    InterlockedExchange(&state->output_ready, 1);
    return true;
}

} // namespace

DiagnosticsSink::DiagnosticsSink() : state_(&g_state) {}

DiagnosticsSink& LastStandDiagnostics() {
    static DiagnosticsSink sink;
    return sink;
}

bool InitializeLastStandDiagnostics(const DiagnosticsSettings& settings,
                                    const char* directory, const char** reason) {
    if (reason) *reason = "diagnostics_already_initialized";
    DiagnosticsState* state = LastStandDiagnostics().state_;
    if (InterlockedCompareExchange(&state->initialized, 1, 0) != 0) return false;
    InterlockedExchange(&state->logs_requested, settings.logs ? 1 : 0);
    InterlockedExchange(&state->tracing_requested, settings.tracing ? 1 : 0);
    InterlockedExchange(&state->probes_requested, settings.developer_probes ? 1 : 0);
    if (!settings.logs && !settings.tracing) {
        if (reason) *reason = "diagnostics_output_disabled";
        return true;
    }
    if (!OpenOutput(state, directory, reason)) return false;
    if (reason) *reason = "diagnostics_output_ready";
    return true;
}

bool DiagnosticsSink::LogsRequested() const { return AtomicRead(&state_->logs_requested) != 0; }
bool DiagnosticsSink::TracingRequested() const { return AtomicRead(&state_->tracing_requested) != 0; }
bool DiagnosticsSink::DeveloperProbesEnabled() const { return AtomicRead(&state_->probes_requested) != 0; }
bool DiagnosticsSink::ShouldLog() const {
    return LogsRequested() && AtomicRead(&state_->output_ready) != 0;
}
bool DiagnosticsSink::ShouldTrace() const {
    return TracingRequested() && AtomicRead(&state_->output_ready) != 0;
}

DiagnosticsWriteResult DiagnosticsSink::TryWriteLine(DiagnosticChannel channel,
    ComponentId component, const char* record, unsigned length) {
    if ((channel == DiagnosticChannel::Log && !ShouldLog()) ||
        (channel == DiagnosticChannel::Trace && !ShouldTrace())) return DiagnosticsWriteResult::NotEnabled;
    if ((channel != DiagnosticChannel::Log && channel != DiagnosticChannel::Trace) ||
        static_cast<unsigned>(component) >= static_cast<unsigned>(ComponentId::Count) ||
        !record || !length) {
        InterlockedIncrement(&state_->invalid_records);
        return DiagnosticsWriteResult::InvalidRecord;
    }
    if (length >= kDiagnosticsRecordMax) {
        InterlockedIncrement(&state_->oversized_records);
        return DiagnosticsWriteResult::RecordTooLong;
    }
    for (unsigned i = 0u; i < length; ++i) {
        if (!record[i] || record[i] == '\r' || record[i] == '\n') {
            InterlockedIncrement(&state_->invalid_records);
            return DiagnosticsWriteResult::InvalidRecord;
        }
    }
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, record,
                             static_cast<int>(length), 0, 0)) {
        InterlockedIncrement(&state_->invalid_records);
        return DiagnosticsWriteResult::InvalidRecord;
    }
    if (!TryEnterCriticalSection(&state_->queue_lock)) {
        InterlockedIncrement(&state_->contention_drops);
        return DiagnosticsWriteResult::Busy;
    }
    if (state_->count == kDiagnosticsQueueRecords) {
        LeaveCriticalSection(&state_->queue_lock);
        InterlockedIncrement(&state_->queue_full_drops);
        return DiagnosticsWriteResult::QueueFull;
    }
    DiagnosticRecord& destination = state_->records[state_->tail];
    memcpy(destination.text, record, length);
    destination.text[length] = '\n';
    destination.length = length + 1u;
    state_->tail = (state_->tail + 1u) % kDiagnosticsQueueRecords;
    ++state_->count;
    LeaveCriticalSection(&state_->queue_lock);
    InterlockedIncrement(&state_->queued);
    if (!SetEvent(state_->event)) {
        InterlockedIncrement(&state_->io_failures);
        InterlockedExchange(&state_->output_ready, 0);
    }
    return DiagnosticsWriteResult::Queued;
}

DiagnosticsCounters DiagnosticsSink::Counters() const {
    DiagnosticsCounters counters = {};
    counters.queued = static_cast<unsigned>(AtomicRead(&state_->queued));
    counters.written = static_cast<unsigned>(AtomicRead(&state_->written));
    counters.contention_drops = static_cast<unsigned>(AtomicRead(&state_->contention_drops));
    counters.queue_full_drops = static_cast<unsigned>(AtomicRead(&state_->queue_full_drops));
    counters.invalid_records = static_cast<unsigned>(AtomicRead(&state_->invalid_records));
    counters.oversized_records = static_cast<unsigned>(AtomicRead(&state_->oversized_records));
    counters.io_failures = static_cast<unsigned>(AtomicRead(&state_->io_failures));
    return counters;
}

} // namespace runtime
} // namespace lss
