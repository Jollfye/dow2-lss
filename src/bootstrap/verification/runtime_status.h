#ifndef LSS_BOOTSTRAP_RUNTIME_STATUS_H
#define LSS_BOOTSTRAP_RUNTIME_STATUS_H

#include <windows.h>

namespace lss_bootstrap {

enum class RuntimeStatusResult {
    Ready, Failed, TargetExited, TargetUnavailable, InvalidRecord, Timeout
};

struct RuntimeStatusDetail {
    DWORD component;
    char blocker[128];
};

// Reads the host's v1 operational status, independently of optional logging.
// The supplied process handle must be the one verified and used for injection.
RuntimeStatusResult WaitForRuntimeStatus(HANDLE process, DWORD timeout_ms,
                                         RuntimeStatusDetail* detail);

} // namespace lss_bootstrap
#endif
