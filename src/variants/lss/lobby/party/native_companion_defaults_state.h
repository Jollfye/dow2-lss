#pragma once

#include <windows.h>

#include "../../../../core/session/session_state.h"

namespace lss::ui {

// Ephemeral native roster identity, never a PBG lifetime lease.
// Missing gear stays incomplete; this value does not admit Ready or local Start.
struct FreshCustomDefaultIdentityValue {
    bool valid;
    unsigned captureGeneration;
    DWORD captureThread;
    char hero[32];
};

// Origins distinguish absent profiles from invalid or pending settings. Effective
// defaults contain copied values, never native pointers or persisted profiles.
struct NativeCustomDefaultRequest {
    unsigned hero, sourceLevel;
    bool firstIdentity;
};

struct NativeCustomDefaultValue {
    bool valid;
    NativeCustomDefaultRequest request;
    unsigned captureGeneration;
    DWORD captureThread;
    LssSessionSlotV1 tuple;
    unsigned cells[7];
};

}  // namespace lss::ui
