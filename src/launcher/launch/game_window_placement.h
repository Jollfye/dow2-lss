#ifndef LSS_GAME_WINDOW_PLACEMENT_H
#define LSS_GAME_WINDOW_PLACEMENT_H

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace lss_launcher {

enum class CancellableWaitOutcome : uint8_t {
    Completed = 0,
    Cancelled,
    TimedOut
};

inline bool IsLaunchWaitCancelled(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load(std::memory_order_acquire);
}

// Sleeps up to `duration_ms` in bounded `slice_ms` steps, returning false immediately
// if `*cancel` becomes true.
inline bool SleepLaunchWaitCancellable(DWORD duration_ms,
                                       const std::atomic<bool>* cancel,
                                       DWORD slice_ms = 25u) {
    if (IsLaunchWaitCancelled(cancel)) return false;
    if (duration_ms == 0u) return true;
    const DWORD effective_slice = slice_ms == 0u ? 1u : slice_ms;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        if (IsLaunchWaitCancelled(cancel)) return false;
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = now >= start ? (now - start) : 0u;
        if (elapsed >= static_cast<ULONGLONG>(duration_ms)) return true;
        const ULONGLONG remaining = static_cast<ULONGLONG>(duration_ms) - elapsed;
        const DWORD step = remaining < static_cast<ULONGLONG>(effective_slice)
            ? static_cast<DWORD>(remaining)
            : effective_slice;
        Sleep(step);
    }
}

// Polls `poll_fn()` repeatedly until it returns true, `*cancel` becomes true, or
// `budget_ms` expires. Checks `*cancel` before every poll and sleep slice.
template <typename PollFn>
inline CancellableWaitOutcome PollLaunchWaitUntil(DWORD budget_ms,
                                                  DWORD poll_interval_ms,
                                                  const std::atomic<bool>* cancel,
                                                  PollFn&& poll_fn) {
    if (IsLaunchWaitCancelled(cancel)) return CancellableWaitOutcome::Cancelled;
    if (budget_ms == 0u) return CancellableWaitOutcome::TimedOut;
    const DWORD effective_interval = poll_interval_ms == 0u ? 1u : poll_interval_ms;
    const ULONGLONG start = GetTickCount64();
    for (;;) {
        if (IsLaunchWaitCancelled(cancel)) return CancellableWaitOutcome::Cancelled;
        if (poll_fn()) return CancellableWaitOutcome::Completed;
        if (IsLaunchWaitCancelled(cancel)) return CancellableWaitOutcome::Cancelled;
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = now >= start ? (now - start) : 0u;
        if (elapsed >= static_cast<ULONGLONG>(budget_ms)) return CancellableWaitOutcome::TimedOut;
        const ULONGLONG remaining = static_cast<ULONGLONG>(budget_ms) - elapsed;
        const DWORD sleep_step = remaining < static_cast<ULONGLONG>(effective_interval)
            ? static_cast<DWORD>(remaining)
            : effective_interval;
        if (!SleepLaunchWaitCancellable(sleep_step, cancel)) {
            return CancellableWaitOutcome::Cancelled;
        }
    }
}

// Finds the launched DOW2.exe matching `game_exe_path`, verifies DOW2.exe,
// Platform.dll, and Spooge.dll, and applies the focus/cursor/WM_SIZE guard before window show.
bool ApplyEarlyBackgroundFocusGuardForGame(const wchar_t* game_exe_path,
                                           DWORD wait_seconds,
                                           DWORD* out_pid,
                                           const std::atomic<bool>* cancel = nullptr);

// Waits for the launched DOW2.exe matching `game_exe_path` without applying the focus guard.
bool WaitForGameProcess(const wchar_t* game_exe_path,
                        DWORD wait_seconds,
                        DWORD* out_pid,
                        const std::atomic<bool>* cancel = nullptr);

// Waits until `pid`'s main visible windowed frame finishes initializing and moves it
// onto the requested 1-based Windows display (or secondary display when 0), keeping bottom Z-order if requested.
bool MoveGameWindowToDisplay(DWORD pid,
                             DWORD wait_seconds,
                             unsigned target_display = 0u,
                             bool keep_bottom = true,
                             const std::atomic<bool>* cancel = nullptr);

} // namespace lss_launcher

#endif
