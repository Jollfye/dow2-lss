#ifndef LSS_RUNTIME_VERIFIED_GAME_IMAGE_H
#define LSS_RUNTIME_VERIFIED_GAME_IMAGE_H

#include <windows.h>

namespace lss {
namespace runtime {

// Immutable process-attach evidence produced by the host from the actual main
// module and its Win32 W executable path, before any GameState or feature hook.
// This is not a substitute for each component's pinned SHA, image/PE identity,
// executable-byte, caller and thread guards.
struct VerifiedGameImage {
    HMODULE module;
    ULONG_PTR image_base;
    char sha256[65];
};

// Copies the one startup proof only after it was established for this actual
// process image. On failure clears *out and returns false. The proof is never
// accepted from a caller, an arbitrary path or a second executable image.
bool GetVerifiedGameImage(VerifiedGameImage* out);

} // namespace runtime
} // namespace lss

#endif // LSS_RUNTIME_VERIFIED_GAME_IMAGE_H
