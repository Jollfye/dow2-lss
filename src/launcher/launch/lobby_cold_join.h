#ifndef LSS_LOBBY_COLD_JOIN_H
#define LSS_LOBBY_COLD_JOIN_H

#include "game_launch_session.h"
#include "../window/launcher_text.h"
#include "../../core/network/lobby_invite_ipc_protocol.h"

#include <cstdint>

namespace lss_launcher {

struct JoinOutcome {
    LauncherMessage message;
    LauncherStatus kind;
};

inline constexpr uint32_t kLauncherJoinIpcTimeoutMs = 4000u;
// Cold-start post-PID polling budget covers LSSFS startup verification, full DOW2 intro
// movies when --no-movies is not passed, Scaleform Main Menu load, and Relic Online login.
inline constexpr uint64_t kColdJoinIpcBudgetMs = 180000u;
inline constexpr uint32_t kColdJoinIpcRetryMs = 500u;

// Strip +connect_lobby so both LSS and LSSFS deliver cold-start lobby IDs exclusively
// over local IPC after online compatibility identity and Relic Online login are ready.
inline LaunchMediaOptions PrepareColdJoinLaunchMedia(const LaunchMediaOptions& media) {
    LaunchMediaOptions prepared = media;
    prepared.connect_lobby_id = 0u;
    return prepared;
}

inline JoinOutcome MapColdJoinLaunchFailure(bool launch_ready,
                                            GameLaunchState launch_state,
                                            DWORD game_pid) {
    if (!launch_ready) {
        if (launch_state == GameLaunchState::SteamAppBusy) {
            return {GameSessionActive, LauncherStatus::Normal};
        }
        if (launch_state == GameLaunchState::GameAlreadyRunning) {
            return {JoinCloseOtherGameFirst, LauncherStatus::Error};
        }
        return {Failed, LauncherStatus::Error};
    }
    if (game_pid == 0u) {
        return {JoinIpcFailed, LauncherStatus::Warning};
    }
    return {JoinRunningGame, LauncherStatus::Ready};
}

struct ColdJoinIpcPollPorts {
    void* context = nullptr;
    uint64_t (*now_ms)(void* context) = nullptr;
    void (*sleep_ms)(void* context, uint32_t duration_ms) = nullptr;
    bool (*is_cancelled)(void* context) = nullptr;
    bool (*is_process_alive)(void* context, DWORD game_pid) = nullptr;
    lss_network::LobbyJoinIpcStatus (*send_join_request)(
        void* context,
        lss_network::InviteModTarget mod_target,
        DWORD game_pid,
        uint32_t lobby_id,
        uint32_t timeout_ms) = nullptr;
    void (*bring_to_foreground)(void* context, DWORD game_pid) = nullptr;
};

inline JoinOutcome PollColdJoinIpcUntilReady(
    const ColdJoinIpcPollPorts& ports,
    lss_network::InviteModTarget mod_target,
    DWORD game_pid,
    uint32_t lobby_id,
    bool background,
    uint64_t budget_ms = kColdJoinIpcBudgetMs,
    uint32_t retry_ms = kColdJoinIpcRetryMs,
    uint32_t per_call_timeout_ms = kLauncherJoinIpcTimeoutMs) {
    if (game_pid == 0u || lobby_id == 0u ||
        !ports.now_ms || !ports.sleep_ms || !ports.is_process_alive || !ports.send_join_request) {
        return {JoinIpcFailed, LauncherStatus::Warning};
    }
    const uint64_t start_ms = ports.now_ms(ports.context);
    for (;;) {
        if (ports.is_cancelled && ports.is_cancelled(ports.context)) {
            return {JoinIpcFailed, LauncherStatus::Warning};
        }
        if (!ports.is_process_alive(ports.context, game_pid)) {
            return {JoinIpcFailed, LauncherStatus::Warning};
        }
        const uint64_t now_ms = ports.now_ms(ports.context);
        const uint64_t elapsed_ms = now_ms >= start_ms ? (now_ms - start_ms) : 0u;
        if (elapsed_ms >= budget_ms) {
            return {JoinIpcFailed, LauncherStatus::Warning};
        }
        const uint64_t remaining_ms = budget_ms - elapsed_ms;
        const uint32_t effective_timeout_ms = per_call_timeout_ms == 0u ? 1u : per_call_timeout_ms;
        const uint32_t call_timeout_ms =
            remaining_ms < static_cast<uint64_t>(effective_timeout_ms)
                ? static_cast<uint32_t>(remaining_ms)
                : effective_timeout_ms;

        const auto ipc = ports.send_join_request(
            ports.context, mod_target, game_pid, lobby_id, call_timeout_ms);
        switch (ipc) {
        case lss_network::LobbyJoinIpcStatus::kOkJoining:
            if (!background && ports.bring_to_foreground) {
                ports.bring_to_foreground(ports.context, game_pid);
            }
            return {JoinRunningGame, LauncherStatus::Ready};
        case lss_network::LobbyJoinIpcStatus::kInMatch:
            return {JoinGameInMatch, LauncherStatus::Warning};
        case lss_network::LobbyJoinIpcStatus::kEditorActive:
            return {JoinEditorActive, LauncherStatus::Warning};
        case lss_network::LobbyJoinIpcStatus::kPipeUnavailable:
        case lss_network::LobbyJoinIpcStatus::kNotReady:
        case lss_network::LobbyJoinIpcStatus::kTimeout: {
            if (ports.is_cancelled && ports.is_cancelled(ports.context)) {
                return {JoinIpcFailed, LauncherStatus::Warning};
            }
            if (!ports.is_process_alive(ports.context, game_pid)) {
                return {JoinIpcFailed, LauncherStatus::Warning};
            }
            const uint64_t after_ms = ports.now_ms(ports.context);
            const uint64_t post_elapsed_ms = after_ms >= start_ms ? (after_ms - start_ms) : 0u;
            if (post_elapsed_ms >= budget_ms) {
                return {JoinIpcFailed, LauncherStatus::Warning};
            }
            const uint64_t post_remaining_ms = budget_ms - post_elapsed_ms;
            const uint32_t sleep_duration_ms =
                post_remaining_ms < static_cast<uint64_t>(retry_ms)
                    ? static_cast<uint32_t>(post_remaining_ms)
                    : retry_ms;
            if (sleep_duration_ms > 0u) {
                ports.sleep_ms(ports.context, sleep_duration_ms);
            }
            break;
        }
        case lss_network::LobbyJoinIpcStatus::kWrongMod:
            return {JoinCloseOtherGameFirst, LauncherStatus::Error};
        case lss_network::LobbyJoinIpcStatus::kInternalError:
        case lss_network::LobbyJoinIpcStatus::kInvalidArgs:
        default:
            return {JoinIpcFailed, LauncherStatus::Warning};
        }
    }
}

} // namespace lss_launcher
#endif
