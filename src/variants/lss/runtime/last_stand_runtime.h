#ifndef LSS_LAST_STAND_RUNTIME_H
#define LSS_LAST_STAND_RUNTIME_H

#include <windows.h>
#include "../../../adapters/dow2/runtime/game_image/component_contract.h"

namespace lss {
namespace runtime {

// Operational startup status shared with the loader. This is not a log and is
// required even in a release with all optional diagnostics disabled. The name is
// formatted with PID, creation-time high DWORD, creation-time low DWORD, in that
// order. Both sides validate the identity against their actual process handles.
#define LSS_RUNTIME_STATUS_MAPPING_FORMAT L"Local\\LSS.RuntimeStatus.v1.%lu.%08lX%08lX"
enum { kRuntimeStatusAbiV1 = 1u, kRuntimeBlockerCapacity = 128u };

enum class LastStandRuntimePhase : LONG {
    Starting = 1, Ready = 2, Failed = 3, Stopping = 4, Stopped = 5
};

// Local gameplay commands are admitted only after every required component is
// ready. This is separate from each component's owner-ready provider leases.
bool LastStandGameplayAdmissionOpen();

struct LastStandRuntimeStatusV1 {
    DWORD abi_version;
    DWORD struct_size;
    volatile LONG sequence;
    DWORD process_id;
    FILETIME process_creation_time;
    LONG phase;                    // LastStandRuntimePhase
    DWORD component;               // ComponentId; Count means the whole host
    char blocker[kRuntimeBlockerCapacity]; // empty except a named failure
};

typedef char LastStandRuntimeStatusV1SizeCheck[
    sizeof(LastStandRuntimeStatusV1) == 160u ? 1 : -1];

// Only the host worker calls this, after the loader lock has been released.
// image is the exact DLL_PROCESS_ATTACH HMODULE, retained for process lifetime.
DWORD WINAPI LastStandRuntimeWorker(LPVOID image);

// Detach notification must remain fast/nonblocking: no waits, joins or promise
// of unloadability while the process-lifetime pinned image owns live hooks.
void LastStandRuntimeProcessDetachFast();

} // namespace runtime
} // namespace lss

extern "C" void __cdecl LssRecordProjectedPartyRowHeroV1(unsigned row, unsigned hero);
extern "C" int __cdecl LssQueryProjectedPartyRowHeroV1(unsigned row, unsigned* out_hero);

#endif // LSS_LAST_STAND_RUNTIME_H
