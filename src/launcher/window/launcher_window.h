#ifndef LSS_LAUNCHER_WINDOW_H
#define LSS_LAUNCHER_WINDOW_H

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

namespace lss_launcher {

enum class LauncherAction {
    Refresh, GameSessionPoll, GameDirectoryChanged, LanguageChanged,
    Install, Play, Reinstall, Remove,
    JoinLobby, JoinUriReceived,
    StartupCheck, RemoteUpdate, CancelRemoteUpdate,
    RemoteUpdateCheckDone, RemoteUpdateReadyToSwap,
    WindowClosing
};
enum class LauncherPrimaryAction { Install, Update, Play };
enum class LauncherStatus { Normal, Ready, Warning, Error };
enum class LauncherTheme { Retribution, FinalStand };
enum class LauncherLanguage {
    English, Russian, French, German, Spanish, Italian, Czech, TraditionalChinese, Polish, Hungarian, Count
};

constexpr ULONG_PTR kJoinUriCopyDataMagic = 0x4C534A55u;
constexpr UINT kRemoteUpdateCheckDoneMsg = WM_APP + 3;

struct LauncherViewState {
    std::wstring game_directory;
    std::wstring version_line;
    std::wstring status;
    std::wstring join_input_text;
    uint32_t pending_join_lobby_id{0u};
    bool sync_join_input{false};
    bool auto_trigger_join{false};
    LauncherPrimaryAction primary_action{LauncherPrimaryAction::Install};
    LauncherStatus status_kind{LauncherStatus::Normal};
    LauncherTheme theme{LauncherTheme::Retribution};
    bool can_browse{true};
    bool can_use_primary{false};
    bool can_reinstall{false};
    bool can_remove{false};
    bool busy{false};
    bool waiting_for_game_exit{false};
    LauncherLanguage language{LauncherLanguage::English};
    bool remote_update_action{false};
    bool can_cancel{false};
    bool has_progress{false};
    float progress_fraction{0.0f};
};

struct LauncherRequest {
    LauncherAction action{LauncherAction::Refresh};
    std::wstring game_directory;
    bool remove_settings{false};
    LauncherLanguage language{LauncherLanguage::English};
    std::wstring join_input;
};

struct AutoJoinTriggerState {
    bool pending{false};

    void Arm(bool trigger) {
        if (trigger) pending = true;
    }

    bool IsPending() const { return pending; }

    bool ShouldRefreshOnActivate(bool has_queued_uri) const {
        return !pending && !has_queued_uri;
    }

    bool Consume() {
        if (!pending) return false;
        pending = false;
        return true;
    }

    void Cancel() { pending = false; }
};

inline const wchar_t* LauncherWindowClassName(LauncherTheme theme) {
    return theme == LauncherTheme::FinalStand
        ? L"LastStandLauncherWindow_LSSFS"
        : L"LastStandLauncherWindow_LSS";
}
bool ForwardJoinUriToExistingWindow(LauncherTheme theme, const std::wstring& join_uri);
bool FocusExistingLauncherWindow(LauncherTheme theme);

class LauncherWindow {
public:
    LauncherWindow(const LauncherWindow&) = delete;
    LauncherWindow& operator=(const LauncherWindow&) = delete;

    // Apply state immediately on the UI thread.
    void set_state(LauncherViewState state);

    // Queue the latest state from a worker. Set busy before starting work and
    // release it in the final state. The worker's final call must complete before
    // run_launcher_window returns.
    bool post_state(LauncherViewState state);

    // Notify the UI thread from a worker that the downloaded update is staged and ready to swap.
    bool post_remote_update_ready_to_swap();

    // Return the underlying window handle (UI thread only).
    HWND hwnd() const;

private:
    struct Impl;
    explicit LauncherWindow(Impl& impl) : impl_(impl) {}

    Impl& impl_;

    friend int run_launcher_window(
        HINSTANCE, const wchar_t*, LauncherViewState,
        const std::function<void(LauncherWindow&, const LauncherRequest&)>&,
        bool, unsigned);
};

using LauncherActionHandler = std::function<void(LauncherWindow&, const LauncherRequest&)>;

// The controller receives requests on the UI thread. Refresh is sent on window
// activation. Publish state with the candidate folder after GameDirectoryChanged,
// and with the newly selected language after LanguageChanged.
int run_launcher_window(HINSTANCE instance, const wchar_t* product_title,
                        LauncherViewState initial_state, const LauncherActionHandler& handler,
                        bool no_activate = false, unsigned target_display = 0u);

} // namespace lss_launcher

#endif
