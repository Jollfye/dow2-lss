#pragma once

namespace lss::ui {

struct NativeReadFailure {
    const char* reason;
    unsigned observed, expected, context;
};

inline bool RefuseNativeRead(NativeReadFailure* failure, const char* reason,
                             unsigned observed = 0u, unsigned expected = 0u, unsigned context = 0u) {
    if (failure) {
        failure->reason = reason;
        failure->observed = observed;
        failure->expected = expected;
        failure->context = context;
    }
    return false;
}

}  // namespace lss::ui
