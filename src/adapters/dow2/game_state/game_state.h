// GameState lifecycle.

#ifndef LSS_GAME_STATE_GAME_STATE_H
#define LSS_GAME_STATE_GAME_STATE_H

namespace lss { struct DiagnosticsSettings; }

namespace lss::game_state {

// Opens the log, records the environment, verifies the target build and
// installs the hooks. Returns true only when the Validate detour is active.
bool GameStateInit(const void* dll_instance);

// Unified runtime: optional diagnostics can be disabled without disabling the
// identity/Validate hooks or their TLS-backed caller-context provider. A log
// creation failure also does not replace the verified-hook readiness test.
bool GameStateInitForRuntime(const void* dll_instance,
                            const lss::DiagnosticsSettings& diagnostics,
                            const char* diagnostics_directory_utf8);

// Called from DllMain(PROCESS_DETACH): writes the final events with stack-only
// code and flushes the log.
void GameStateStopFast();

} // namespace lss::game_state

#endif // LSS_GAME_STATE_GAME_STATE_H
