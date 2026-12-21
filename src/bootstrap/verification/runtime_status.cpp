#include "runtime_status.h"
#include "../../variants/lss/runtime/last_stand_runtime.h"
#include <stdio.h>

namespace lss_bootstrap {
namespace {

using lss::runtime::ComponentId;
using lss::runtime::LastStandRuntimePhase;
using lss::runtime::LastStandRuntimeStatusV1;
using lss::runtime::kRuntimeStatusAbiV1;

enum class SnapshotResult { Pending, Ready, Failed, Invalid };

SnapshotResult ReadSnapshot(const volatile LastStandRuntimeStatusV1* view,
                            DWORD pid, const FILETIME& created,
                            RuntimeStatusDetail* detail) {
    // Aligned 32-bit LONG reads are atomic on the required x86 target. The
    // producer publishes with interlocked writes; barriers surround the copy.
    const LONG before = view->sequence;
    if (before & 1) return SnapshotResult::Pending;
    MemoryBarrier();
    LastStandRuntimeStatusV1 copy = {};
    const volatile unsigned char* source =
        reinterpret_cast<const volatile unsigned char*>(view);
    unsigned char* destination = reinterpret_cast<unsigned char*>(&copy);
    for (unsigned i = 0; i < sizeof(copy); ++i) destination[i] = source[i];
    MemoryBarrier();
    const LONG after = view->sequence;
    if (before != after || (after & 1)) return SnapshotResult::Pending;
    if (before == 0) {
        for (unsigned i = 0; i < sizeof(copy); ++i)
            if (destination[i] != 0) return SnapshotResult::Invalid;
        return SnapshotResult::Pending;
    }
    if (copy.sequence != before || copy.abi_version != kRuntimeStatusAbiV1 ||
        copy.struct_size != sizeof(copy) || copy.process_id != pid ||
        copy.process_creation_time.dwHighDateTime != created.dwHighDateTime ||
        copy.process_creation_time.dwLowDateTime != created.dwLowDateTime ||
        copy.component > static_cast<DWORD>(ComponentId::Count)) return SnapshotResult::Invalid;

    unsigned end = 0;
    while (end < sizeof(copy.blocker) && copy.blocker[end]) ++end;
    if (end == sizeof(copy.blocker)) return SnapshotResult::Invalid;
    if (detail) {
        detail->component = copy.component;
        for (unsigned i = 0; i <= end; ++i) detail->blocker[i] = copy.blocker[i];
    }
    switch (static_cast<LastStandRuntimePhase>(copy.phase)) {
        case LastStandRuntimePhase::Starting:
            return end == 0 ? SnapshotResult::Pending : SnapshotResult::Invalid;
        case LastStandRuntimePhase::Ready:
            return end == 0 && copy.component == static_cast<DWORD>(ComponentId::Count)
                ? SnapshotResult::Ready : SnapshotResult::Invalid;
        case LastStandRuntimePhase::Failed:
            return end ? SnapshotResult::Failed : SnapshotResult::Invalid;
        case LastStandRuntimePhase::Stopping:
        case LastStandRuntimePhase::Stopped:
            return SnapshotResult::Failed;
        default:
            return SnapshotResult::Invalid;
    }
}

} // namespace

RuntimeStatusResult WaitForRuntimeStatus(HANDLE process, DWORD timeout_ms,
                                         RuntimeStatusDetail* detail) {
    if (detail) { detail->component = 0; detail->blocker[0] = '\0'; }
    if (!process || !timeout_ms) return RuntimeStatusResult::TargetUnavailable;
    const DWORD pid = GetProcessId(process);
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!pid || !GetProcessTimes(process, &created, &exited, &kernel, &user))
        return RuntimeStatusResult::TargetUnavailable;
    wchar_t name[128] = {};
    const int length = _snwprintf(name, sizeof(name) / sizeof(name[0]),
        LSS_RUNTIME_STATUS_MAPPING_FORMAT, static_cast<unsigned long>(pid),
        static_cast<unsigned long>(created.dwHighDateTime),
        static_cast<unsigned long>(created.dwLowDateTime));
    if (length < 0 || static_cast<unsigned>(length) >= sizeof(name) / sizeof(name[0]))
        return RuntimeStatusResult::TargetUnavailable;

    const DWORD started = GetTickCount();
    HANDLE mapping = 0;
    const volatile LastStandRuntimeStatusV1* view = 0;
    RuntimeStatusResult result = RuntimeStatusResult::Timeout;
    for (;;) {
        const DWORD alive = WaitForSingleObject(process, 0);
        if (alive == WAIT_OBJECT_0) { result = RuntimeStatusResult::TargetExited; break; }
        if (alive != WAIT_TIMEOUT) { result = RuntimeStatusResult::TargetUnavailable; break; }
        if (!mapping) {
            mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
            if (!mapping && GetLastError() != ERROR_FILE_NOT_FOUND) {
                result = RuntimeStatusResult::InvalidRecord; break;
            }
            if (mapping) {
                view = static_cast<const volatile LastStandRuntimeStatusV1*>(
                    MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(LastStandRuntimeStatusV1)));
                if (!view) { result = RuntimeStatusResult::InvalidRecord; break; }
            }
        }
        if (view) {
            const SnapshotResult snapshot = ReadSnapshot(view, pid, created, detail);
            if (snapshot == SnapshotResult::Ready) {
                // Do not report readiness for a process that has just exited.
                const DWORD final_state = WaitForSingleObject(process, 0);
                result = final_state == WAIT_TIMEOUT ? RuntimeStatusResult::Ready :
                         final_state == WAIT_OBJECT_0 ? RuntimeStatusResult::TargetExited :
                                                        RuntimeStatusResult::TargetUnavailable;
                break;
            }
            if (snapshot == SnapshotResult::Failed) { result = RuntimeStatusResult::Failed; break; }
            if (snapshot == SnapshotResult::Invalid) { result = RuntimeStatusResult::InvalidRecord; break; }
        }
        const DWORD elapsed = GetTickCount() - started;
        if (elapsed >= timeout_ms) break;
        const DWORD remaining = timeout_ms - elapsed;
        const DWORD wait = remaining < 50u ? remaining : 50u;
        const DWORD state = WaitForSingleObject(process, wait);
        if (state == WAIT_OBJECT_0) { result = RuntimeStatusResult::TargetExited; break; }
        if (state != WAIT_TIMEOUT) { result = RuntimeStatusResult::TargetUnavailable; break; }
    }
    if (view) UnmapViewOfFile(const_cast<const LastStandRuntimeStatusV1*>(view));
    if (mapping) CloseHandle(mapping);
    return result;
}

} // namespace lss_bootstrap
