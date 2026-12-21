#include "../runtime/game_image/component_contract.h"
#include "../game_state/game_state.h"
#include "../game_state/hook_support.h"

namespace lss {
namespace runtime {
namespace {

// Set before GameStateInitForRuntime: hook installation can precede failure,
// and live hooks remain installed for the process lifetime.
bool g_lobbyValidateCallerContextAttempted = false;

} // namespace

ComponentStatus StartLobbyValidateCallerContext(const RuntimeContext& context) {
    if (!context.runtime_module) return {ComponentState::Failed, "runtime_module_missing"};
    if (g_lobbyValidateCallerContextAttempted) return {ComponentState::Failed, "game_state_already_attempted"};
    g_lobbyValidateCallerContextAttempted = true;
    const bool initialized = lss::game_state::GameStateInitForRuntime(context.runtime_module,
        context.diagnostics, context.diagnostics_directory);
    const bool verified = lss::game_state::ValidateHookEntryPatched() &&
                          lss::game_state::ValidateHookDetourVerified() &&
                          lss::game_state::ValidateHookTrampolineReady();
    if (!initialized || !verified)
        return {ComponentState::Failed, "game_state_validate_hook_inactive"};
    return {ComponentState::Ready, "game_state_validate_hook_active"};
}

ComponentStatus StopLobbyValidateCallerContext() {
    if (!g_lobbyValidateCallerContextAttempted) return {ComponentState::Stopped, "game_state_not_started"};
    // Conservatively retain the image even after failure: an installer may
    // have written a marker before its Validate barrier failed. Closing its
    // logger or freeing code while a game thread can enter it is unsafe.
    return {ComponentState::Failed, "game_state_live_hooks_not_reverted"};
}

} // namespace runtime
} // namespace lss
