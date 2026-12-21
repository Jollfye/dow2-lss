#ifndef LSS_DOW2_BACKGROUND_FOCUS_GUARD_H
#define LSS_DOW2_BACKGROUND_FOCUS_GUARD_H

#include <windows.h>

namespace lss {
namespace dow2 {

// Returns true when `-lss-background` is present as a standalone argument.
bool CommandLineHasBackgroundFlag(const wchar_t* command_line);

// Callback table allowing the launcher to verify and patch an early DOW2.exe
// process externally without pulling remote-process Win32 imports into runtime DLLs.
struct BackgroundFocusGuardPatchOps {
    void* context;
    bool (*read_bytes)(void* context, unsigned base, unsigned rva, unsigned length, unsigned char* out);
    bool (*patch_word)(void* context, unsigned va, const unsigned char (&from_bytes)[4],
                       const unsigned char (&to_bytes)[4], bool* out_modified);
    void (*rollback_word)(void* context, unsigned va, const unsigned char (&from_bytes)[4],
                          const unsigned char (&to_bytes)[4]);
};

// Verifies Platform.dll / Spooge.dll on disk and through `ops`, then atomically
// applies all focus/cursor suppression and pre-init WM_SIZE guard slots.
bool ApplyBackgroundFocusGuardWithOps(const wchar_t* platform_path, unsigned platform_base,
                                      const wchar_t* spooge_path, unsigned spooge_base,
                                      const BackgroundFocusGuardPatchOps& ops);

// Installs the opt-in Platform.dll and Spooge.dll background QA guard in-process
// when requested by `-lss-background`. Ordinary player launches leave them untouched.
bool InstallBackgroundFocusGuard();
void RestoreBackgroundFocusGuard();
bool BackgroundFocusGuardInstalled();

} // namespace dow2
} // namespace lss

#endif
