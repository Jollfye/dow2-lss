#include "last_stand_runtime.h"
#include "hooks/native_last_stand_tick.h"
#include "game_image/native_game_image.h"
#include "../../../adapters/dow2/runtime/services/background_focus_guard.h"
#include "../../../adapters/dow2/runtime/services/hud_scale_guard.h"
#include "../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../adapters/dow2/runtime/game_image/verified_game_image.h"
#include "../../../adapters/dow2/ui/lobby/party/host_lobby_profile_presentation.h"
#include "../../../core/version/product_version.h"

#include <new>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "../../../utils/windows_sha256.h"

#ifndef WC_ERR_INVALID_CHARS
#define WC_ERR_INVALID_CHARS 0x00000080u
#endif

// These are existing same-image providers, not a dynamic symbol registry.
extern "C" int __cdecl LssQuerySessionStateV1(LssSessionStateV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenAiPaintV1(LssU32, LssFrozenAiPaintV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenRandomPaintV1(LssU32, LssU32,
                                                  LssFrozenRandomPaintV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenHostProfileBankV1(LssFrozenHostProfileBankV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenGuestProfileBankV1(LssFrozenHostProfileBankV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenGuestProfileBankAtV1(unsigned, LssFrozenHostProfileBankV1*, LssU32);
extern "C" int __cdecl LssQueryOpenOrigAiSlotV1(unsigned*);
extern "C" int __cdecl LssPollHostOpenSyncReadyV1(void);
extern "C" int __cdecl LssLocalStartMapPendingV1(void);
extern "C" int __cdecl LssQueryOpenAckedGuestUidV1(unsigned*, unsigned*);
extern "C" int __cdecl LssQueryOpenAckedGuestUidsV1(unsigned[2], unsigned[2], unsigned*);
extern "C" int __cdecl LssQueryTwoHumanOpenAiHeroesV1(
    unsigned*, unsigned*, unsigned*, unsigned*, unsigned*, unsigned*);
extern "C" int __cdecl LssQueryMultiHumanOpenAiHeroesV1(
    unsigned*, unsigned*, unsigned[2], unsigned*, unsigned*, unsigned[2], unsigned[2]);
namespace lss::ui {
bool ReadFrozenLocalHostPaint(const LssSessionStateV1&, lss::LocalHostPaint*);
bool ReadFrozenOpenGuestPaint(const LssSessionStateV1&, lss::LocalHostPaint*);
bool ReadFrozenOpenGuestPaintAt(unsigned, const LssSessionStateV1&, lss::LocalHostPaint*);
}
extern "C" int __cdecl LssReadAiCustomGearCells(unsigned, unsigned, unsigned,
                                                const unsigned*, unsigned, unsigned*);
namespace lss::game_state {
extern "C" int __cdecl LssQueryValidateCallerContextV1(
    void*, int, int*, LssValidateCallerContextV1*);
extern "C" int __cdecl LssQueryValidateCallerContextDiagV1(
    void*, int, int*, unsigned, LssValidateCallerContextDiagV1*);
extern "C" int __cdecl LssQueryValidateCallerContextDiagV2(
    void*, int, int*, unsigned, LssValidateCallerContextDiagV2*);
}

namespace lss {
namespace runtime {
namespace {

const DWORD kProviderDrainTimeoutMs = 5000u;
const DWORD kWorkerPollMs = 100u;

volatile LONG g_detaching = 0;
volatile LONG g_interfaceAdmission = 0;
volatile LONG g_gameStateAdmission = 0;
// 0 = starting, 1 = local gameplay admitted, 2 = permanently closed.
volatile LONG g_gameplayAdmission = 0;
volatile LONG g_interfaceLeases = 0;
volatile LONG g_gameStateLeases = 0;
volatile LONG g_gameImageProofReady = 0;
VerifiedGameImage g_verifiedGameImage = {};

HANDLE g_statusMapping = 0;
LastStandRuntimeStatusV1* g_status = 0;
RuntimeContext g_context = {};
LastStandSettings g_startupSettings = {};
char g_installRoot[kSettingsPathMax] = {};
char g_configPath[kSettingsPathMax] = {};
char g_diagnosticsPath[kSettingsPathMax] = {};
alignas(ConfigurationService) unsigned char g_serviceStorage[sizeof(ConfigurationService)];
ConfigurationService* g_service = 0;

typedef ComponentStatus (*StartFn)(const RuntimeContext&);
typedef ComponentStatus (*StopFn)();
struct ComponentEntry { ComponentId id; StartFn start; StopFn stop; };
const ComponentEntry kComponents[] = {
    {ComponentId::LobbyValidateCallerContext, StartLobbyValidateCallerContext, StopLobbyValidateCallerContext},
    {ComponentId::LobbyPlayerValidation, StartLobbyPlayerValidation, StopLobbyPlayerValidation},
    {ComponentId::LobbyStartEligibility, StartLobbyStartEligibility, StopLobbyStartEligibility},
    {ComponentId::LobbyHostRegistration, StartLobbyHostRegistration, StopLobbyHostRegistration},
#if !defined(LSS_LOCAL_PLAY_ONLY)
    {ComponentId::VanillaOnlineIdentity, StartVanillaOnlineIdentity, StopVanillaOnlineIdentity},
#endif
    {ComponentId::LoadingCompanionRows, StartLoadingCompanionRows, StopLoadingCompanionRows},
    {ComponentId::LobbyHeroRaceLookup, StartLobbyHeroRaceLookup, StopLobbyHeroRaceLookup},
    {ComponentId::MatchParticipantIdentity, StartMatchParticipantIdentity, StopMatchParticipantIdentity},
    {ComponentId::LobbyStartSlots, StartLobbyStartSlots, StopLobbyStartSlots},
    {ComponentId::LobbyPartyPresentation, StartLobbyPartyPresentation, StopLobbyPartyPresentation},
    {ComponentId::LoadingCompanionProgress, StartLoadingCompanionProgress, StopLoadingCompanionProgress},
    {ComponentId::LoadingPromptAcknowledger, StartLoadingPromptAcknowledger, StopLoadingPromptAcknowledger},
    {ComponentId::CompanionLoadoutDisplay, StartCompanionLoadoutDisplay, StopCompanionLoadoutDisplay},
    {ComponentId::MatchMissionBridge, StartMatchMissionBridge, StopMatchMissionBridge},
    {ComponentId::LastStandInterface, StartLastStandInterface, StopLastStandInterface}
};
constexpr unsigned kComponentCount = sizeof(kComponents) / sizeof(kComponents[0]);
// Keep the reserved component ID stable when built without online identity.
#if defined(LSS_LOCAL_PLAY_ONLY)
static_assert(kComponentCount + 1u == static_cast<unsigned>(ComponentId::Count));
#else
static_assert(kComponentCount == static_cast<unsigned>(ComponentId::Count));
#endif

bool Detaching() { return InterlockedCompareExchange(&g_detaching, 0, 0) != 0; }

bool CopyUtf8(const wchar_t* source, char* output, unsigned capacity) {
    if (!source || !output || !capacity) return false;
    output[0] = '\0';
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, source, -1,
                               output, static_cast<int>(capacity), 0, 0) > 0;
}

bool ResolvePaths(HMODULE image) {
    wchar_t module[kSettingsPathMax] = {};
    wchar_t game[kSettingsPathMax] = {};
    DWORD moduleLength = GetModuleFileNameW(image, module, kSettingsPathMax);
    DWORD gameLength = GetModuleFileNameW(0, game, kSettingsPathMax);
    if (!moduleLength || moduleLength >= kSettingsPathMax ||
        !gameLength || gameLength >= kSettingsPathMax) return false;

    wchar_t* moduleLeaf = wcsrchr(module, L'\\');
    wchar_t* gameLeaf = wcsrchr(game, L'\\');
    if (!moduleLeaf || !gameLeaf || lstrcmpiW(moduleLeaf + 1, L"LSS.dll") ||
        lstrcmpiW(gameLeaf + 1, L"DOW2.exe")) return false;
    *moduleLeaf = L'\0';
    *gameLeaf = L'\0';
    wchar_t* lssLeaf = wcsrchr(module, L'\\');
    if (!lssLeaf || lstrcmpiW(lssLeaf + 1, L"LSS")) return false;
    *lssLeaf = L'\0';
    if (!*module || lstrcmpiW(module, game) != 0) return false;

    wchar_t config[kSettingsPathMax] = {};
    wchar_t diagnostics[kSettingsPathMax] = {};
    const int configLength = _snwprintf(config, kSettingsPathMax, L"%ls\\LSS\\LSS.ini", module);
    const int diagnosticLength = _snwprintf(diagnostics, kSettingsPathMax, L"%ls\\LSS\\Logs", module);
    if (configLength < 0 || static_cast<unsigned>(configLength) >= kSettingsPathMax ||
        diagnosticLength < 0 || static_cast<unsigned>(diagnosticLength) >= kSettingsPathMax)
        return false;
    return CopyUtf8(module, g_installRoot, sizeof(g_installRoot)) &&
           CopyUtf8(config, g_configPath, sizeof(g_configPath)) &&
           CopyUtf8(diagnostics, g_diagnosticsPath, sizeof(g_diagnosticsPath));
}

const char* RunningEngineHashFailure(char* verifiedHash, unsigned capacity) {
    if (!verifiedHash || capacity < 65u) return "engine_hash_output_invalid";
    verifiedHash[0] = '\0';
    wchar_t path[kSettingsPathMax] = {};
    const DWORD length = GetModuleFileNameW(0, path, kSettingsPathMax);
    if (!length || length >= kSettingsPathMax) return "engine_path_unavailable_or_truncated";
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, 0);
    if (file == INVALID_HANDLE_VALUE) return "engine_image_open_failed";
    char actual[65] = {};
    const char* failure = nullptr;
    if (!lss::ui::Sha256HexOfFile(file, actual)) {
        failure = "engine_sha256_failed";
    } else if (lstrcmpA(actual, lss::ui::kExeSha256) == 0) {
        lstrcpynA(verifiedHash, actual, capacity);
    } else {
        failure = "engine_sha256_mismatch";
    }
    CloseHandle(file);
    return failure;
}

bool CreateStatusMapping() {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return false;
    const DWORD pid = GetCurrentProcessId();
    wchar_t name[128] = {};
    const int length = _snwprintf(name, sizeof(name) / sizeof(name[0]),
        LSS_RUNTIME_STATUS_MAPPING_FORMAT, static_cast<unsigned long>(pid),
        static_cast<unsigned long>(created.dwHighDateTime),
        static_cast<unsigned long>(created.dwLowDateTime));
    if (length < 0 || static_cast<unsigned>(length) >= sizeof(name) / sizeof(name[0])) return false;
    SetLastError(ERROR_SUCCESS);
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0,
                                        sizeof(LastStandRuntimeStatusV1), name);
    if (!mapping) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mapping); return false; }
    LastStandRuntimeStatusV1* status = static_cast<LastStandRuntimeStatusV1*>(
        MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(LastStandRuntimeStatusV1)));
    if (!status) { CloseHandle(mapping); return false; }
    // A newly created mapping is zero-filled. Sequence zero plus an all-zero
    // header is the reader's short initialization window, never readiness.
    InterlockedExchange(&status->sequence, 1);
    MemoryBarrier();
    status->abi_version = kRuntimeStatusAbiV1;
    status->struct_size = sizeof(*status);
    status->process_id = pid;
    status->process_creation_time = created;
    status->phase = static_cast<LONG>(LastStandRuntimePhase::Starting);
    status->component = static_cast<DWORD>(ComponentId::Count);
    MemoryBarrier();
    InterlockedExchange(&status->sequence, 2);
    g_statusMapping = mapping;
    g_status = status;
    return true;
}

void PublishStatus(LastStandRuntimePhase phase, ComponentId component, const char* reason) {
    if (phase == LastStandRuntimePhase::Failed || phase == LastStandRuntimePhase::Stopping ||
        phase == LastStandRuntimePhase::Stopped)
        InterlockedExchange(&g_gameplayAdmission, 2);
    if (!g_status) return;
    InterlockedIncrement(&g_status->sequence); // odd: an update is in progress
    MemoryBarrier();
    g_status->phase = static_cast<LONG>(phase);
    g_status->component = static_cast<DWORD>(component);
    lstrcpynA(g_status->blocker, reason ? reason : "", kRuntimeBlockerCapacity);
    MemoryBarrier();
    InterlockedIncrement(&g_status->sequence); // even: complete snapshot
}

bool PinRuntimeImage(HMODULE expected) {
    HMODULE pinned = 0;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS;
    return GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(&LastStandRuntimeWorker), &pinned) &&
           pinned == expected;
}

const char* LoadConfiguration() {
    g_service = new (g_serviceStorage) ConfigurationService(g_configPath);
    SettingsReport report = {};
    SettingsStatus status = g_service->Load(&report);
    if (status == CONFIG_ABSENT) {
        // A missing configuration starts with the release defaults.
        const LastStandSettings defaults = DefaultLastStandSettings(SETTINGS_RELEASE);
        status = g_service->Commit(defaults, g_service->revision(), &report);
        if (status != CONFIG_OK) {
            switch (status) {
                case CONFIG_UNSAFE_PATH: return "configuration_initial_unsafe_path";
                case CONFIG_RECOVERY_REQUIRED: return "configuration_recovery_required";
                case CONFIG_IO_FAILED: return "configuration_initial_io_failed";
                case CONFIG_CONFLICT: return "configuration_initial_conflict";
                case CONFIG_VALIDATION_REQUIRED: return "configuration_initial_validation_required";
                case CONFIG_INVALID_UPDATE: return "configuration_initial_invalid";
                default: return "configuration_initial_refused";
            }
        }
    }
    // Malformed and future files use the service's safe in-memory
    // defaults. Its status prevents destructive writes to malformed/future data.
    if (status != CONFIG_OK && status != CONFIG_ABSENT && status != CONFIG_MALFORMED &&
        status != CONFIG_FUTURE_VERSION) {
        switch (status) {
            case CONFIG_UNREADABLE: return "configuration_unreadable";
            case CONFIG_UNSAFE_PATH: return "configuration_unsafe_path";
            case CONFIG_RECOVERY_REQUIRED: return "configuration_recovery_required";
            case CONFIG_IO_FAILED: return "configuration_io_failed";
            default: return "configuration_load_refused";
        }
    }
    g_startupSettings = g_service->snapshot();
    g_context.install_root = g_installRoot;
    g_context.configuration_file = g_configPath;
    g_context.configuration = g_service;
    g_context.startup_settings = &g_startupSettings;
    g_context.diagnostics = g_startupSettings.diagnostics;
    const DiagnosticsSettings& d = g_context.diagnostics;
    g_context.diagnostics_directory = (d.logs || d.tracing || d.developer_probes)
        ? g_diagnosticsPath : 0;
    return 0;
}

bool DrainProviderLeases() {
    const DWORD start = GetTickCount();
    while (InterlockedCompareExchange(&g_interfaceLeases, 0, 0) != 0 ||
           InterlockedCompareExchange(&g_gameStateLeases, 0, 0) != 0) {
        if (Detaching() || GetTickCount() - start >= kProviderDrainTimeoutMs) return false;
        Sleep(10);
    }
    return true;
}

void RevokeProviders() {
    InterlockedExchange(&g_gameplayAdmission, 2);
    InterlockedExchange(&g_interfaceAdmission, 0);
    InterlockedExchange(&g_gameStateAdmission, 0);
}

void AppendCleanupReason(char* output, unsigned cap, const char* reason) {
    if (!output || !cap || !reason || !*reason) return;
    const unsigned used = static_cast<unsigned>(lstrlenA(output));
    if (used + 10u >= cap) return;
    lstrcpynA(output + used, ";cleanup=", cap - used);
    const unsigned after = static_cast<unsigned>(lstrlenA(output));
    lstrcpynA(output + after, reason, cap - after);
}

void FailAndQuiesce(ComponentId failedComponent, const char* reason,
                    unsigned attempted, bool missionAttempted) {
    char blocker[kRuntimeBlockerCapacity] = {};
    lstrcpynA(blocker, reason && *reason ? reason : "component_failed", sizeof(blocker));
    RevokeProviders();
    if (missionAttempted) RequestMatchMissionBridgeStop();
    PublishStatus(LastStandRuntimePhase::Failed, failedComponent, blocker);
    if (Detaching()) return;
    if (!DrainProviderLeases()) {
        AppendCleanupReason(blocker, sizeof(blocker), "provider_drain_incomplete");
        PublishStatus(LastStandRuntimePhase::Failed, failedComponent, blocker);
        return;
    }
    // Join the asynchronous installer before tearing down any dependency it
    // might still touch. All calls here are on the worker, never DllMain.
    bool missionStopped = false;
    if (missionAttempted) {
        const ComponentStatus stopped = StopMatchMissionBridge();
        missionStopped = true;
        if (stopped.state != ComponentState::Stopped) {
            AppendCleanupReason(blocker, sizeof(blocker), stopped.reason);
            PublishStatus(LastStandRuntimePhase::Failed, failedComponent, blocker);
            return;
        }
    }
    while (attempted != 0u && !Detaching()) {
        const ComponentEntry& entry = kComponents[--attempted];
        if (missionStopped && entry.id == ComponentId::MatchMissionBridge) continue;
        const ComponentStatus stopped = entry.stop();
        if (stopped.state != ComponentState::Stopped) {
            AppendCleanupReason(blocker, sizeof(blocker), stopped.reason);
            // A still-live consumer can depend on any earlier component. Leave
            // those dependencies installed and the image pinned rather than
            // claiming teardown or dismantling code a callback can still use.
            break;
        }
    }
    PublishStatus(LastStandRuntimePhase::Failed, failedComponent, blocker);
    lss::dow2::RestoreBackgroundFocusGuard();
    lss::dow2::RestoreHudScaleGuard();
}

bool AcquireLease(volatile LONG* gate, volatile LONG* count) {
    if (InterlockedCompareExchange(gate, 0, 0) == 0) return false;
    InterlockedIncrement(count);
    if (InterlockedCompareExchange(gate, 0, 0) != 0) return true;
    InterlockedDecrement(count);
    return false;
}

void LogRuntimeVersionBanner() {
    if (!LastStandDiagnostics().ShouldLog()) return;
    char versionLine[192] = {};
    const int versionLength = _snprintf(
        versionLine, sizeof(versionLine),
        "{\"ev\":\"runtime_version\",\"product\":\"LSS\",\"version\":\"%s\",\"proto\":%u}",
        lss::version::kSemVer, lss::version::kProductProtoV2);
    if (versionLength > 0 && static_cast<unsigned>(versionLength) < sizeof(versionLine)) {
        LastStandDiagnostics().TryWriteLine(
            DiagnosticChannel::Log, ComponentId::LastStandInterface,
            versionLine, static_cast<unsigned>(versionLength));
    }
}

} // namespace

bool LastStandGameplayAdmissionOpen() {
    return InterlockedCompareExchange(&g_gameplayAdmission, 0, 0) == 1;
}

bool GetVerifiedGameImage(VerifiedGameImage* out) {
    if (!out) return false;
    ZeroMemory(out, sizeof(*out));
    if (InterlockedCompareExchange(&g_gameImageProofReady, 0, 0) == 0 ||
        !g_verifiedGameImage.module || GetModuleHandleW(0) != g_verifiedGameImage.module)
        return false;
    *out = g_verifiedGameImage;
    return true;
}

LastStandInterfaceProviderLease::LastStandInterfaceProviderLease()
    : providers_(), acquired_(AcquireLease(&g_interfaceAdmission, &g_interfaceLeases)) {
    if (!acquired_) return;
    providers_.query_session = &LssQuerySessionStateV1;
    providers_.poll_editable = &LssPollEditableSessionV1;
    providers_.query_frozen_ai_paint = &LssQueryFrozenAiPaintV1;
    providers_.query_frozen_random_paint = &LssQueryFrozenRandomPaintV1;
    providers_.query_frozen_host_profile_bank = &LssQueryFrozenHostProfileBankV1;
    providers_.read_frozen_host_paint = &lss::ui::ReadFrozenLocalHostPaint;
    providers_.read_custom_gear_cells = &LssReadAiCustomGearCells;
    providers_.read_host_lobby_context = &LssReadHostLobbyContext;
    providers_.read_guest_lobby_context = &LssReadGuestLobbyContext;
    providers_.read_guest_lobby_context_at = &LssReadGuestLobbyContextAt;
    providers_.query_frozen_guest_profile_bank = &LssQueryFrozenGuestProfileBankV1;
    providers_.query_frozen_guest_profile_bank_at = &LssQueryFrozenGuestProfileBankAtV1;
    providers_.read_frozen_guest_paint = &lss::ui::ReadFrozenOpenGuestPaint;
    providers_.read_frozen_guest_paint_at = &lss::ui::ReadFrozenOpenGuestPaintAt;
    providers_.record_projected_party_row_hero = &LssRecordProjectedPartyRowHeroV1;
    providers_.query_projected_party_row_hero = &LssQueryProjectedPartyRowHeroV1;
    providers_.query_open_orig_ai_slot = &LssQueryOpenOrigAiSlotV1;
    providers_.poll_host_open_sync_ready = &LssPollHostOpenSyncReadyV1;
    providers_.poll_local_map_pending = &LssLocalStartMapPendingV1;
    providers_.query_open_acked_guest_uid = &LssQueryOpenAckedGuestUidV1;
    providers_.query_open_acked_guest_uids = &LssQueryOpenAckedGuestUidsV1;
    providers_.query_two_human_open_ai_heroes = &LssQueryTwoHumanOpenAiHeroesV1;
    providers_.query_multi_human_open_ai_heroes = &LssQueryMultiHumanOpenAiHeroesV1;
}
LastStandInterfaceProviderLease::~LastStandInterfaceProviderLease() {
    if (acquired_) InterlockedDecrement(&g_interfaceLeases);
}

GameStateProviderLease::GameStateProviderLease()
    : providers_(), acquired_(AcquireLease(&g_gameStateAdmission, &g_gameStateLeases)) {
    if (!acquired_) return;
    providers_.query_validate = &lss::game_state::LssQueryValidateCallerContextV1;
    providers_.query_validate_diag_v1 = &lss::game_state::LssQueryValidateCallerContextDiagV1;
    providers_.query_validate_diag_v2 = &lss::game_state::LssQueryValidateCallerContextDiagV2;
}
GameStateProviderLease::~GameStateProviderLease() {
    if (acquired_) InterlockedDecrement(&g_gameStateLeases);
}

DWORD WINAPI LastStandRuntimeWorker(LPVOID image) {
    g_context.runtime_module = static_cast<HMODULE>(image);
    if (!CreateStatusMapping()) return 1u;
    Sleep(1000); // preserve the accepted game-state initialization delay after DLL attachment
    if (Detaching()) return 1u;
    if (!g_context.runtime_module || !ResolvePaths(g_context.runtime_module)) {
        PublishStatus(LastStandRuntimePhase::Failed, ComponentId::Count, "runtime_path_mismatch");
        return 1u;
    }
    const char* engineFailure = RunningEngineHashFailure(g_verifiedGameImage.sha256,
                                                           sizeof(g_verifiedGameImage.sha256));
    if (engineFailure) {
        PublishStatus(LastStandRuntimePhase::Failed, ComponentId::Count, engineFailure);
        return 1u;
    }
    g_verifiedGameImage.module = GetModuleHandleW(0);
    if (!g_verifiedGameImage.module) {
        PublishStatus(LastStandRuntimePhase::Failed, ComponentId::Count, "engine_main_module_unavailable");
        return 1u;
    }
    g_verifiedGameImage.image_base = reinterpret_cast<ULONG_PTR>(g_verifiedGameImage.module);
    MemoryBarrier();
    InterlockedExchange(&g_gameImageProofReady, 1);
    const char* configFailure = LoadConfiguration();
    if (configFailure) {
        PublishStatus(LastStandRuntimePhase::Failed, ComponentId::Count, configFailure);
        return 1u;
    }
    if (!PinRuntimeImage(g_context.runtime_module)) {
        PublishStatus(LastStandRuntimePhase::Failed, ComponentId::Count, "runtime_image_pin_failed");
        return 1u;
    }
    // Optional output is never a readiness condition. The sink owns its
    // process-lifetime writer, including after a failed component start.
    const char* diagnosticsReason = 0;
    InitializeLastStandDiagnostics(g_context.diagnostics, g_context.diagnostics_directory,
                                   &diagnosticsReason);
    unsigned attempted = 0u;
    bool missionAttempted = false;
    bool missionPending = false;
    LogRuntimeVersionBanner();
    (void)lss::dow2::InstallBackgroundFocusGuard();
    (void)lss::dow2::InstallHudScaleGuard(static_cast<unsigned>(g_verifiedGameImage.image_base));
    for (unsigned i = 0u; i < kComponentCount; ++i) {
        if (Detaching()) return 1u;
        const ComponentEntry& entry = kComponents[i];
        PublishStatus(LastStandRuntimePhase::Starting, entry.id, 0);
        attempted = i + 1u; // even a failed start can own partial writes
        if (entry.id == ComponentId::MatchMissionBridge) missionAttempted = true;
        const ComponentStatus started = entry.start(g_context);
        if (started.state == ComponentState::Pending && entry.id == ComponentId::MatchMissionBridge) {
            missionPending = true;
            continue;
        }
        if (started.state != ComponentState::Ready) {
            FailAndQuiesce(entry.id, started.reason, attempted, missionAttempted);
            return 1u;
        }
        if (entry.id == ComponentId::LobbyValidateCallerContext) InterlockedExchange(&g_gameStateAdmission, 1);
        if (entry.id == ComponentId::LastStandInterface) InterlockedExchange(&g_interfaceAdmission, 1);
    }
    while (missionPending && !Detaching()) {
        const ComponentStatus status = PollMatchMissionBridge();
        if (status.state == ComponentState::Ready) { missionPending = false; break; }
        if (status.state != ComponentState::Pending) {
            FailAndQuiesce(ComponentId::MatchMissionBridge, status.reason, attempted, missionAttempted);
            return 1u;
        }
        Sleep(kWorkerPollMs);
    }
    if (Detaching()) return 1u;
    if (InterlockedCompareExchange(&g_gameplayAdmission, 1, 0) != 0) {
        // Detach closes the one-shot gate before it publishes the detach flag.
        // Do not start teardown in that interval or publish a false Ready.
        return 1u;
    }
    if (Detaching()) return 1u;
    PublishStatus(LastStandRuntimePhase::Ready, ComponentId::Count, 0);
    return 0u;
}

void LastStandRuntimeProcessDetachFast() {
    InterlockedExchange(&g_gameplayAdmission, 2);
    InterlockedExchange(&g_detaching, 1);
}

} // namespace runtime
} // namespace lss
