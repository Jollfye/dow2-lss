#include "native_last_stand_installation.h"

#include <cstring>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/runtime/game_image/native_last_stand_manager.h"
#include "../../../../adapters/dow2/runtime/services/native_last_stand_profile_save.h"
#include "../../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/hero_callback_binding.h"
#include "../../../../adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../core/session/session_state.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "last_stand_hero_editor_windows.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../lobby/controls/lss_lobby_callbacks.h"
#include "../../lobby/controls/lss_lobby_pump.h"
#include "../../lobby/start/native_lobby_countdown_chat.h"
#include "../../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../../lobby/party/native_lobby_loadout.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../match/native_game_stop.h"
#include "../../match/native_match_hud.h"
#include "../../results/native_local_debrief.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/catalog/native_wargear_catalogue.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "../game_image/native_game_image.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/lobby_invite_ipc_server.h"
#include "../../../../adapters/dow2/network/open_party_sync.h"
#endif
#include "native_last_stand_tick.h"
#include "../native_settings.h"

namespace lss::ui {

#define LSS_UI_PREPARE_LOG() lss::runtime::LastStandDiagnostics().ShouldLog()
#define Log(...) do { if (LSS_UI_PREPARE_LOG()) LogToRuntime(__VA_ARGS__); } while (0)

const unsigned char kJumpOp = 0xE9u;
unsigned g_refusals = 0;
unsigned g_reverts = 0;
unsigned g_enable = kEnableDefault;
unsigned g_index = kIndexDefault;
unsigned g_persist = kPersistDefault;
unsigned g_slotDiag = kSlotDiagDefault;
unsigned g_nativeAiHeroStage = kNativeAiHeroStageDefault;
const char* g_enableSrc = "default";
const char* g_indexSrc = "default";
const char* g_persistSrc = "default";
const char* g_slotDiagSrc = "default";
const char* g_nativeAiHeroStageSrc = "default";
const char* g_refuseReason = "none";
#if defined(LSS_UNIFIED_RUNTIME)
bool g_unifiedContextValid = false;
#endif
#if defined(LSS_UNIFIED_RUNTIME)
bool g_unifiedPatchAttempted = false;
#endif

const char* const kGuardNames[kGuardCount] = {
    "disabled", "game_image", "image_sha256", "latch_window_bytes", "latch_window_target",
    "windows_overlap", "site_bytes", "resume_bytes", "format_literal", "wrapper_bytes",
    "form_vtable_slot", "site_writable", kStubPageGuard, "stub_reach", "stub_build",
    "patch_took", "frame_null", "frame_unreadable", "form_null", "form_unreadable",
    "form_vtable", "reentrant", "turn_cap", "wrapper_unset", "mode_index",
    "mode_out_of_range", "populate_al", "dropdown_missing",
    "pick_out_of_range", "pick_not_a_mode", "pick_before_populate", "pick_form_not_populated",
    "get_wrapper_unset",
    "tick_site_bytes", "tick_resume_bytes", "tick_printf_pin", "tick_format_literal",
    "tick_stub_page", "tick_stub_build", "tick_stub_reach", "tick_site_writable",
    "tick_patch_took", "tick_no_form", "tick_form_vtable"
};
bool     g_guardLogged[kGuardCount];
unsigned g_guardCounts[kGuardCount];

void Refuse(Guard g, const char* detail) {
    g_refusals++;
    g_guardCounts[g]++;
    const char* why = detail ? detail : "";
    if (!g_guardLogged[g]) {
        g_guardLogged[g] = true;
        Log("LSS_UI REFUSED guard=%s %s", kGuardNames[g], why);
    }
    if (g_refuseReason == 0 || lstrcmpA(g_refuseReason, "none") == 0) g_refuseReason = kGuardNames[g];
}

void ReadConfig() {
    if (!g_unifiedContextValid) return;
    g_enable = 1u;
    g_lobbyModeSelection.AdoptMode(g_unifiedStartupSettings.game_mode == LSS_MODE_SOLO ? 4u :
             (g_unifiedStartupSettings.game_mode == LSS_MODE_AI ? 2u : 0u));
    g_index = 1u;
    g_persist = 1u;
    g_slotDiag = g_unifiedStartupSettings.diagnostics.developer_probes ? 1u : 0u;
    g_nativeAiHeroStage = g_unifiedStartupSettings.native_hero_editor_enabled ? 1u : 0u;
    g_enableSrc = g_modeSrc = g_indexSrc = g_persistSrc = "unified_settings";
    g_slotDiagSrc = g_nativeAiHeroStageSrc = "unified_settings";
}

void AdoptStartupSettings() {
    // Startup runs on the host worker: use only its immutable copied settings.
    // Later edits read the service on the proven game/UI thread.
    g_persistedMode = g_lobbyModeSelection.Mode();
    g_stateSource = "settings";
    lstrcpynA(g_stateSourceWhy, "initial mode from unified settings", sizeof(g_stateSourceWhy));
}

static bool ReadMatchHudHostBank(LssFrozenHostProfileBankV1* bank) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        return lss::open_sync::ReadActiveLocalGuestBank(bank) == LSS_FROZEN_HOST_QUERY_AVAILABLE;
    }
#endif
    return NativeLobbyPreviewBindings().session.ReadHostProfileBank(bank, sizeof(*bank)) == LSS_FROZEN_HOST_QUERY_AVAILABLE;
}

#if !defined(LSS_LOCAL_PLAY_ONLY)
static void OpenPartySyncLogAdapter(const char* text) {
    if (text && LSS_UI_PREPARE_LOG()) LogToRuntime("%s", text);
}
#endif

bool Install() {
    ReadConfig();
    Log("LSS_UI_CONFIG enable=%u mode=%u dd_index=%u persist=%u slot_diag=%u "
        "native_ai_hero_stage=%u src=%s mode_src=%s index_src=%s persist_src=%s "
        "slot_diag_src=%s native_ai_hero_stage_src=%s (compiled defaults enable=%u mode=%u "
        "dd_index=%u persist=%u slot_diag=%u native_ai_hero_stage=%u)",
        g_enable, g_lobbyModeSelection.Mode(), g_index, g_persist, g_slotDiag, g_nativeAiHeroStage,
        g_enableSrc, g_modeSrc, g_indexSrc, g_persistSrc, g_slotDiagSrc,
        g_nativeAiHeroStageSrc, kEnableDefault, kModeDefault, kIndexDefault,
        kPersistDefault, kSlotDiagDefault, kNativeAiHeroStageDefault);
    if (g_enable != 1u) {
        Refuse(kGuardDisabled, "interface disabled");
        Log("LSS_UI DISARMED enable=%u (no site byte written, no page allocated, no engine "
            "function called)", g_enable);
        return false;
    }
    if (!VerifyNativeGameImageLayout()) { Refuse(kGuardGameImage, "the host is not the analysed DOW2.exe"); return false; }
    g_gameImage = true;
    if (!VerifyNativeGameImageSha256()) {
        char d[1024] = {};
        if (LSS_UI_PREPARE_LOG()) wsprintfA(d, "sha256=%s want=%s src=%s", g_seenSha256[0] ? g_seenSha256 : "(none)",
                  kExeSha256, g_shaSrc);
        Refuse(kGuardImageSha256, d);
        return false;
    }
    Log("LSS_UI IDENTITY sha256=%s src=%s base=0x%08X", g_seenSha256, g_shaSrc, g_base);

    // Adopt the runtime startup snapshot after verifying the game image.
    AdoptStartupSettings();

    if (!g_testEngine && !NativeCountdownChatPinsOk()) {
        Refuse(kGuardSiteBytes, "native local-start chat boundary pins"); return false;
    }
    if (!g_testEngine && !NativeGameStopPinsOk()) {
        Refuse(kGuardSiteBytes, "native game-stop boundary pins"); return false;
    }
    if (!g_testEngine && g_nativeAiHeroStage == 1u && !NativeLobbyWargearHoverPinsOk()) {
        Refuse(kGuardSiteBytes, "native lobby item-hover boundary pins"); return false;
    }
    if (!NativeDebriefPinsOk()) {
        Refuse(kGuardFormVtableSlot, "BindingLastStandDebrief::OnActivate slot4");
        return false;
    }
    if (g_testEngine) {
        Refuse(kGuardSiteWritable, "synthetic engine");
        return false;
    }

    // Retain one shared executable stub page for GameStop, CountdownChat,
    // WargearHover, and MatchHudProjection after retiring legacy lobby detours.
    constexpr unsigned kSharedStubAnchorSiteVa = 0x0049049Au;
    constexpr unsigned kSharedStubAnchorResumeVa = 0x004904A0u;
    char pageDetail[512];
    pageDetail[0] = '\0';
    const bool collectPageDetail = LSS_UI_PREPARE_LOG();
    void* page = AllocStubPageFor(NativeRuntimeVa(kSharedStubAnchorSiteVa),
                                  (unsigned)(ULONG_PTR)&::lss::ui::StartLssLobbyPump,
                                  NativeRuntimeVa(kSharedStubAnchorResumeVa),
                                  collectPageDetail ? pageDetail : 0,
                                  collectPageDetail ? sizeof(pageDetail) : 0u);
    if (!page) {
        Refuse(kGuardStubPage, pageDetail[0] ? pageDetail : "no page in rel32 reach");
        return false;
    }
    const unsigned stubVa = (unsigned)(ULONG_PTR)page;
    Log("LSS_UI STUB page=0x%08X site=0x%08X span=0x%08X delta=%u side=%s free=1 reach=1 "
        "candidates=%u in_reach=%u occupied=%u alloc_failed=%u rejected_by_field=site:%u call:%u "
        "resume:%u", stubVa, NativeRuntimeVa(kSharedStubAnchorSiteVa), kStubWalkSpan, g_stubStats.delta,
        StubSideName(g_stubStats.side), g_stubStats.candidates, g_stubStats.inReach,
        g_stubStats.occupied, g_stubStats.allocFailed, g_stubStats.rejectSite,
        g_stubStats.rejectCall, g_stubStats.rejectResume);
#if defined(LSS_UNIFIED_RUNTIME)
    g_unifiedPatchAttempted = true;
#endif
    g_stubMem = page;
    g_stubVa = stubVa;
    g_installed = true;

    if (!InstallNativeGameStop() || !InstallNativeCountdownChat() || !InstallNativeLobbyWargearHover()) {
#if !defined(LSS_UNIFIED_RUNTIME)
        Uninstall();
#endif
        return false;
    }

    if (!InstallNativeDebrief()) {
#if !defined(LSS_UNIFIED_RUNTIME)
        Uninstall();
#endif
        Refuse(kGuardPatchTook, "debrief activation vtable slot");
        return false;
    }
    if (!StartLssLobbyPump(g_base)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        Uninstall();
#endif
        Refuse(kGuardStubPage, "lobby UI pump startup");
        return false;
    }
    Log("LSS_UI INSTALL installed=1 stub=0x%08X form_vtable=0x%08X dd_index=%u mode=%u items=%u "
        "persist=%u pump=1",
        stubVa, FormVtableExpected(), g_index, g_lobbyModeSelection.Mode(), kItemCount, g_persist);
    // Mandatory behavior is installed regardless of optional logs/probes.
    // An unavailable clean preflight leaves the native display; an attempted
    // patch whose exact restoration is unknown remains a safety refusal.
    const unsigned hud = InstallMatchHudProjection({
        kNativeWargearCatalogue, kImageBase + lss::dow2::kLastStandManagerRva, kNativeWargearLevelGetterVa,
        []() -> unsigned { return NativeLobbyLifecycleBindings().engineThread; }, ReadMatchHudHostBank
    });
    Log("LSS_UI MATCH_HUD_LEVEL_HOOK status=%s", hud == 1u ? "installed" :
        hud == 0u ? "unavailable" : "restore_unverified");
    if (hud == 2u) {
        Refuse(kGuardPatchTook, "match HUD projection restore unverified");
        return false;
    }
#if !defined(LSS_LOCAL_PLAY_ONLY)
    const lss::open_sync::OpenPartySyncRuntimePorts syncPorts = {
        g_stubVa, kStubPageBytes, &OpenPartySyncLogAdapter
    };
    if (!lss::open_sync::InstallOpenPartySyncHook(g_base, syncPorts)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        Uninstall();
#endif
        Refuse(kGuardPatchTook, "OpenPartySync Arbiter hook");
        return false;
    }
    const bool inviteIpcOk = lss_network::StartLobbyInviteIpcServer(
        lss_network::InviteModTarget::kLss, static_cast<uint32_t>(GetCurrentProcessId()));
    const bool staleHookOk = lss_network::InstallStaleInviteErrorHook(g_base);
    Log("LSS_UI INVITE_LINK_RUNTIME ipc=%u stale_hook=%u",
        inviteIpcOk ? 1u : 0u, staleHookOk ? 1u : 0u);
#endif
    if (!g_testEngine && !lss::dow2::InstallNativeLastStandProfileSave(g_base)) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
        lss_network::StopLobbyInviteIpcServer();
        (void)lss_network::RemoveStaleInviteErrorHook();
#endif
        Refuse(kGuardPatchTook, "Last Stand profile storage");
        return false;
    }
    return true;
}

void Uninstall() {
    const auto& lifecycle = NativeLobbyLifecycleBindings();
    ResetNativeCompanionInventorySession();
    ResetNativeHostInventorySession();
    if (!RestoreMatchHudProjection()) {
        Log("LSS_UI MATCH_HUD_LEVEL_HOOK uninstall_deferred=restore_not_exact");
        return;
    }
    if (LssHostHeroEditorActive() || LssCompanionHeroEditorActive()) {
        if (!lifecycle.engineThread || GetCurrentThreadId() != lifecycle.engineThread) {
            Log("LSS_UI HERO_UNINSTALL deferred=active_owner_wrong_thread");
            return;
        }
        ResetLssHostHeroEditor();
        ResetLssCompanionHeroEditor();
        if (LssHostHeroEditorActive() || LssCompanionHeroEditorActive()) {
            Log("LSS_UI HERO_UNINSTALL deferred=cleanup_incomplete");
            return;
        }
    }
    if (!RestoreNativeGameStop()) {
        Log("LSS_UI LIFECYCLE game_stop_uninstall_deferred=restore_not_exact");
        return;
    }
    if (!RestoreNativeLobbyWargearHover()) {
        Log("LSS_UI AI_ITEM_HOVER uninstall_deferred=restore_not_exact");
        return;
    }
    g_lobbyLocalStartCountdown.Close("uninstall");
    if (!RestoreNativeCountdownChat()) {
        Log("LSS_UI LOCAL_START_CHAT uninstall_deferred=restore_not_exact");
        return;
    }
#if !defined(LSS_LOCAL_PLAY_ONLY)
    lss_network::StopLobbyInviteIpcServer();
    if (!lss_network::RemoveStaleInviteErrorHook()) {
        Log("LSS_UI STALE_INVITE_HOOK uninstall_deferred=restore_not_exact");
        return;
    }
    if (!lss::open_sync::RestoreOpenPartySyncHook()) {
        Log("OPEN_PARTY_SYNC uninstall_deferred=restore_not_exact");
        return;
    }
#endif
    RetireAiCustomGearCells();
    (void)UnbindLssCompanionPaint();
    StopLssLobbyPump();
    RestoreNativeDebrief();
    g_installed = false;
    Log("LSS_UI SUMMARY hits=%u turns=%u visible_turns=%u populates=%u selects=%u gets=%u "
        "slot_populates=%u,%u slot_selects=%u,%u slot_gets=%u composition_rejects=%u "
        "populate_al=%d select_al=%d dropdown_missing=%u reentrancy=%u refusals=%u "
        "reverts=%u sha256=%s dd_index=%u "
        "mode=%u enable=%u persist=%u picks=%u state_source=%s written=%d installed=0 page_kept=%u "
        "populated_form=0x%08X reason=%s ticks=%u tick_reads=%u tick_changed=%u tick_unchanged=%u "
        "tick_skipped=%u tick_idle=%u",
        g_hits, g_turns, g_visibleTurns, g_populates, g_selects, g_gets,
        g_slotPopulates[0], g_slotPopulates[1], g_slotSelects[0], g_slotSelects[1],
        g_slotGets, g_slotCompositionRejects,
        g_lobbyModeSelection.PopulateAl(), g_lobbyModeSelection.SelectAl(),
        g_missing, lifecycle.reentrancy, g_refusals, g_reverts,
        g_seenSha256[0] ? g_seenSha256 : "(none)",
        g_index, g_lobbyModeSelection.Mode(), g_enable, g_persist, g_picks,
        g_stateSource, g_lobbyModeSelection.WrittenItem(),
        g_stubMem ? 1u : 0u, g_lobbyModeSelection.PopulatedForm(), g_refuseReason, g_ticks, g_tickReads, g_tickChanged,
        g_tickUnchanged, g_tickSkipped, g_tickIdle);
    for (unsigned i = 0; i < kGuardCount; ++i)
        if (g_guardCounts[i]) Log("LSS_UI REFUSED_TOTAL guard=%s n=%u", kGuardNames[i], g_guardCounts[i]);
    // the stub page is deliberately kept: a thread could be inside the stub while the site is
    // restored, and the process exit releases it (the same choice the loading prompt acknowledger makes).
}


}  // namespace lss::ui
