#include "native_lobby_localization.h"

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/localization/native_localizer.h"
#include "../../../../adapters/dow2/ui/localization/native_localizer_import.h"
#include "../../../../ui/lobby/lobby_text_catalog.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "lss_lobby_callbacks.h"
#include "../lifecycle/native_lobby_lifecycle.h"

namespace lss::ui {
namespace {

using lss::dow2::NativeLastStandMovieValue;
using lss::dow2::NativeLocalizer;

// The dropdown vectors borrow these strings for the lifetime of the module.
LobbyTextCatalog g_lobbyTextCatalog = {};
bool g_inviteLinkLocalized = false;

bool LocalizedLobbyFormReady(unsigned form) {
    return form && form == g_lobbyModeSelection.PopulatedForm() &&
        g_lobbyModeSelection.PopulateAl() == 1 && g_lobbyModeSelection.SelectAl() == 1 &&
        ReadableRange(form, 4u) && *(const unsigned*)form == FormVtableExpected();
}

bool CopyCatalogText(void* context, unsigned id, wchar_t* out, unsigned capacity) {
    return static_cast<const NativeLocalizer*>(context)->Copy(id, out, capacity);
}

struct LobbyTextInvokeArgs {
    const char* method;
    NativeLastStandMovieValue* result;
    const NativeLastStandMovieValue* values;
    int count;
    void* form;
};
static_assert(sizeof(LobbyTextInvokeArgs) == 20u);

unsigned ReadNativeLobbyText(LobbyTextCatalog& catalog, CompanionSlotControls& controls,
                             NativeLocalizer& localizer) {
    unsigned resolved = 0u;
    for (unsigned item = 0u; item < kLobbySlotKindCount; ++item) {
        const wchar_t* label = catalog.LookupSlotKind(item, CopyCatalogText, &localizer);
        if (label) {
            resolved |= 1u << item;
            controls.ApplyLocalizedLabel(item, label);
        }
    }
    for (unsigned item = 0u; item < kLobbyLocaleTextCount; ++item)
        catalog.LookupLobbyText(item, CopyCatalogText, &localizer);
    return resolved;
}

void ReadNativeStartBlockTooltips(LobbyTextCatalog& catalog, NativeLocalizer& localizer) {
    for (unsigned item = 0u; item < kStartBlockTooltipCount; ++item)
        catalog.LookupStartBlockTooltip(item, CopyCatalogText, &localizer);
}

void ReadNativeInviteLinkText(LobbyTextCatalog& catalog, NativeLocalizer& localizer) {
    for (unsigned item = 0u; item < kInviteLinkTextCount; ++item)
        catalog.LookupInviteLinkText(item, CopyCatalogText, &localizer);
    g_inviteLinkLocalized = true;
}

bool InvokeNativeCopyLinkText(unsigned form, const LobbyTextCatalog& catalog) {
    if (!g_base || !form) return false;
    lss::dow2::NativeLastStandLobbyMovie current = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, &current) ||
        reinterpret_cast<unsigned>(current.form) != form) return false;
    const NativeLastStandMovieValue values[2] = {
        NativeLastStandMovieValue::Text(catalog.CopyLinkTooltip()),
        NativeLastStandMovieValue::Text(catalog.LinkCopiedTooltip()),
    };
    return lss::dow2::InvokeNativeLastStandLobbyMovie(
        g_base, current, "Receive_SetLssCopyLinkText", values, 2u);
}

bool InvokeNativeLobbyText(unsigned form, const LobbyTextCatalog& catalog, bool& accepted) {
    accepted = false;
    if (!g_base || !form) return false;
    lss::dow2::NativeLastStandLobbyMovie current = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, &current) ||
        reinterpret_cast<unsigned>(current.form) != form) return false;
    NativeLastStandMovieValue values[kLobbyLocaleTextCount] = {};
    for (unsigned i = 0u; i < kLobbyLocaleTextCount; ++i) {
        const wchar_t* text = catalog.Text(i);
        if (!text || !text[0]) return false;
        values[i] = NativeLastStandMovieValue::Text(text);
    }
    NativeLastStandMovieValue result = {};
    accepted = lss::dow2::InvokeNativeLastStandLobbyMovieResult(
        g_base, current, "Receive_LssLocalizedText", values, kLobbyLocaleTextCount, &result);
    return accepted;
}

}  // namespace

void TryNativeSlotKindLabels(unsigned form) {
    // Consume the first non-test attempt before checking the native context.
    if (!g_lobbyTextCatalog.BeginNativeAttempt(NativeRuntimeUsesSyntheticEngine())) return;
    const char* reason = "image_identity";
    unsigned resolved = 0u;
    do {
        if (!NativeRuntimeImageVerified()) break;
        reason = "lobby_engine_thread";
        if (!NativeLobbyHandlerOnEngineThread() || !g_companionSlotControls.Built() ||
            !LocalizedLobbyFormReady(form)) break;
        reason = "localizer_identity_or_import";
        NativeLocalizer api = {};
        if (!ResolveNativeLocalizer(&api)) break;
        reason = "per_string";
        resolved = ReadNativeLobbyText(g_lobbyTextCatalog, g_companionSlotControls, api);
        ReadNativeStartBlockTooltips(g_lobbyTextCatalog, api);
        ReadNativeInviteLinkText(g_lobbyTextCatalog, api);
    } while (0);
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        LogToRuntime("LSS_UI SLOT_KIND_LOCALIZATION reason=%s native=%u,%u,%u,%u fallback=per_string "
            "lobby_native_mask=0x%02X", reason, resolved & 1u, (resolved >> 1u) & 1u,
            (resolved >> 2u) & 1u, (resolved >> 3u) & 1u, g_lobbyTextCatalog.NativeMask());
    }
}

void EnsureLssInviteLinkLocalization(unsigned imageBase) {
    if (g_inviteLinkLocalized || NativeRuntimeUsesSyntheticEngine() || !imageBase) return;
    NativeLocalizer api = lss::dow2::BindNativeLocalizer(imageBase);
    if (!api.construct || !api.destroy || !api.cstr || !api.lookup || !api.readable) return;
    ReadNativeInviteLinkText(g_lobbyTextCatalog, api);
}

const wchar_t* LssCopyLinkTooltip() {
    return g_lobbyTextCatalog.CopyLinkTooltip();
}

const wchar_t* LssLinkCopiedTooltip() {
    return g_lobbyTextCatalog.LinkCopiedTooltip();
}

const wchar_t* LssStaleLobbyTitle() {
    return g_lobbyTextCatalog.StaleLobbyTitle();
}

const wchar_t* LssStaleLobbyBody() {
    return g_lobbyTextCatalog.StaleLobbyBody();
}

void PublishLobbyLocalizedText(unsigned form) {
    if (NativeRuntimeUsesSyntheticEngine() || sizeof(NativeLastStandMovieValue) != 16u ||
        !NativeRuntimeImageVerified() || !NativeLobbyHandlerOnEngineThread() ||
        !LocalizedLobbyFormReady(form)) return;
    EnsureLssInviteLinkLocalization(g_base);
    bool accepted = false;
    if (!InvokeNativeLobbyText(form, g_lobbyTextCatalog, accepted)) return;
    (void)InvokeNativeCopyLinkText(form, g_lobbyTextCatalog);
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        LogToRuntime("LSS_UI LOBBY_LOCALIZATION invoke_al=%u native_mask=0x%02X values=%u "
            "source=visible_populate refresh=movie", accepted ? 1u : 0u,
            g_lobbyTextCatalog.NativeMask(), kLobbyLocaleTextCount);
    }
}

const wchar_t* StartBlockTooltipForReason(lss::AiStartBlockReason reason) {
    switch (reason) {
    case lss::AiStartBlockReason::None: return L"";
    case lss::AiStartBlockReason::OpenUnjoined: return g_lobbyTextCatalog.StartBlockTooltip(0u);
    case lss::AiStartBlockReason::GuestModChecking: return g_lobbyTextCatalog.StartBlockTooltip(1u);
    case lss::AiStartBlockReason::GuestMissingMod: return g_lobbyTextCatalog.StartBlockTooltip(2u);
    case lss::AiStartBlockReason::GuestVersionOlder: return g_lobbyTextCatalog.StartBlockTooltip(3u);
    case lss::AiStartBlockReason::GuestVersionNewer: return g_lobbyTextCatalog.StartBlockTooltip(4u);
    case lss::AiStartBlockReason::GuestDifferentMod: return g_lobbyTextCatalog.StartBlockTooltip(5u);
    case lss::AiStartBlockReason::GuestEditing: return g_lobbyTextCatalog.StartBlockTooltip(6u);
    case lss::AiStartBlockReason::NeedOpenSlotForTwoHumans: return g_lobbyTextCatalog.StartBlockTooltip(7u);
    case lss::AiStartBlockReason::TooManyHumans: return g_lobbyTextCatalog.StartBlockTooltip(8u);
    case lss::AiStartBlockReason::DualEmpty:
    case lss::AiStartBlockReason::DualOpen:
    case lss::AiStartBlockReason::InvalidComposition:
    default:
        return g_lobbyTextCatalog.StartBlockTooltip(9u);
    }
}

const wchar_t* GuestHostControlsStartTooltip() {
    return g_lobbyTextCatalog.StartBlockTooltip(10u);
}

}  // namespace lss::ui
