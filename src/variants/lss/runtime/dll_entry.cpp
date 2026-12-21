#include "last_stand_runtime.h"

// DllMain records the real image handle and queues one worker; initialization,
// verified hooks, provider admission and teardown never wait under loader lock.
extern "C" BOOL WINAPI DllMain(HINSTANCE image, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(image);
        HANDLE worker = CreateThread(0, 0, &lss::runtime::LastStandRuntimeWorker,
                                     image, 0, 0);
        if (!worker) return FALSE;
        CloseHandle(worker);
    } else if (reason == DLL_PROCESS_DETACH) {
        lss::runtime::LastStandRuntimeProcessDetachFast();
    }
    return TRUE;
}
