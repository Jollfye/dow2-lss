#include "hero_callback_binding.h"

#include "../../../../../utils/scoped_bool_flag.h"
#include "../../controls/level_control_bridge.h"
#include "../../controls/movie_callback_payload.h"
#include "native_hero_movie_callbacks.h"
#include "../roster/native_hero_roster.h"

#include <string.h>

namespace lss::dow2 {
namespace {

constexpr unsigned kMaxEditorCallbackPayloadLength = 6u * 10u + 5u;

struct EditorCallbackState {
    unsigned imageBase;
    void* activePanel;
    void* registeredPanel;
    bool levelRegistered;
    bool rewardRegistered;
    bool readyRegistered;
    bool paintRegistered;
    NativeHeroEditorCallbackSink sink;
    NativeHeroHostPaintReadySink hostPaintSink;
};

struct CompanionCancelState {
    unsigned imageBase;
    void* activePanel;
    void* registeredPanel;
    bool registered;
    NativeHeroCancelCallbackSink sink;
};

EditorCallbackState g_editorCallbacks = {};
CompanionCancelState g_cancelCallbacks = {};
bool g_dispatchingEditorCallback = false;

bool ReadStrictDecimalField(const char*& cursor, unsigned* out, bool moreFields) {
    if (!cursor || !out) return false;
    if (cursor[0] == '0' && cursor[1] >= '0' && cursor[1] <= '9') return false;
    return lss::ui::ReadMovieCallbackUnsigned(cursor, out, moreFields);
}

bool PinCallbackModule(const void* address) {
    static bool pinned = false;
    if (pinned) return true;
    HMODULE module = nullptr;
    pinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(address), &module) != FALSE;
    return pinned;
}

void DeliverEditorCallback(void* panel, HeroEditorAction action, const char* nativePayload) {
    if (g_dispatchingEditorCallback || !panel || panel != g_editorCallbacks.activePanel ||
        !g_editorCallbacks.sink || !nativePayload ||
        !IsNativeHeroMoviePanel(g_editorCallbacks.imageBase, panel)) return;

    char payload[kMaxEditorCallbackPayloadLength + 2u] = {};
    if (!CopyNativeMoviePayload(nativePayload, payload, sizeof(payload))) return;

    HeroEditorCallbackEvent event = {};
    if (!DecodeNativeHeroEditorCallback(action, payload, &event)) return;

    const NativeHeroEditorCallbackSink sink = g_editorCallbacks.sink;
    const lss::ScopedBoolFlag scope(g_dispatchingEditorCallback);
    sink(panel, event);
}

void __fastcall OnHeroLevelSelectedNative(void* panel, void*, const char* payload) {
    DeliverEditorCallback(panel, HeroEditorAction::LevelSelected, payload);
}

void __fastcall OnNextWargearHoverNative(void* panel, void*, const char* payload) {
    DeliverEditorCallback(panel, HeroEditorAction::RewardHover, payload);
}

void __fastcall OnHeroReadyNative(void* panel, void*, const char* payload) {
    DeliverEditorCallback(panel, HeroEditorAction::Ready, payload);
}

void __fastcall OnHostPaintReadyNative(void* panel, void*, const char* nativePayload) {
    if (g_dispatchingEditorCallback || !panel || panel != g_editorCallbacks.activePanel ||
        !g_editorCallbacks.hostPaintSink || !nativePayload ||
        !IsNativeHeroMoviePanel(g_editorCallbacks.imageBase, panel)) return;
    char payload[8u] = {};
    if (!CopyNativeMoviePayload(nativePayload, payload, sizeof(payload))) return;
    if (strcmp(payload, "1") != 0) return;

    const NativeHeroHostPaintReadySink sink = g_editorCallbacks.hostPaintSink;
    const lss::ScopedBoolFlag scope(g_dispatchingEditorCallback);
    sink(panel);
}

void __fastcall OnCancelCompanionHeroNative(void* panel, void*, const char* nativePayload) {
    if (g_dispatchingEditorCallback || !panel || panel != g_cancelCallbacks.activePanel ||
        !g_cancelCallbacks.sink || !nativePayload ||
        !IsNativeHeroMoviePanel(g_cancelCallbacks.imageBase, panel)) return;

    char payload[16u] = {};
    if (!CopyNativeMoviePayload(nativePayload, payload, sizeof(payload))) return;

    unsigned owner = 0u;
    if (!DecodeNativeCompanionCancelCallback(payload, &owner)) return;

    const NativeHeroCancelCallbackSink sink = g_cancelCallbacks.sink;
    const lss::ScopedBoolFlag scope(g_dispatchingEditorCallback);
    sink(panel, owner);
}

} // namespace

bool DecodeNativeHeroEditorCallback(HeroEditorAction action, const char* payload,
                                    HeroEditorCallbackEvent* out) {
    if (!out) return false;
    *out = {};
    if (!payload) return false;

    const size_t length = strnlen(payload, kMaxEditorCallbackPayloadLength + 1u);
    if (!length || length > kMaxEditorCallbackPayloadLength) return false;

    unsigned fieldCount = 0u;
    switch (action) {
        case HeroEditorAction::LevelSelected:
            fieldCount = 5u;
            break;
        case HeroEditorAction::RewardHover:
            fieldCount = 6u;
            break;
        case HeroEditorAction::Ready:
            fieldCount = 4u;
            break;
        default:
            return false;
    }

    unsigned fields[6] = {};
    const char* cursor = payload;
    for (unsigned index = 0u; index < fieldCount; ++index) {
        if (!ReadStrictDecimalField(cursor, &fields[index], index + 1u < fieldCount))
            return false;
    }

    const unsigned mode = fields[0];
    const unsigned owner = fields[1];
    const unsigned nativeItem = fields[2];
    const unsigned displayedLevel = fields[3];
    if ((mode != 1u && mode != 2u) || !owner || nativeItem >= kNativeHeroSelectorCapacity ||
        !displayedLevel || displayedLevel > lss::ui::kSlotLevelMax)
        return false;

    HeroEditorCallbackEvent parsed = {};
    parsed.action = action;
    parsed.mode = mode;
    parsed.owner = owner;
    parsed.nativeItem = nativeItem;

    if (action == HeroEditorAction::LevelSelected) {
        const unsigned requestedLevel = fields[4];
        if (!requestedLevel || requestedLevel > lss::ui::kSlotLevelMax || requestedLevel == displayedLevel)
            return false;
        parsed.previousLevel = displayedLevel;
        parsed.level = requestedLevel;
    } else if (action == HeroEditorAction::RewardHover) {
        const unsigned rewardId = fields[4];
        const unsigned show = fields[5];
        if (!rewardId || show > 1u) return false;
        parsed.level = displayedLevel;
        parsed.rewardId = rewardId;
        parsed.show = show != 0u;
    } else {
        parsed.level = displayedLevel;
    }

    *out = parsed;
    return true;
}

bool DecodeNativeCompanionCancelCallback(const char* payload, unsigned* ownerOut) {
    if (ownerOut) *ownerOut = 0u;
    if (!payload || !ownerOut) return false;
    const size_t length = strnlen(payload, 12u);
    if (!length || length > 10u) return false;
    unsigned owner = 0u;
    const char* cursor = payload;
    if (!ReadStrictDecimalField(cursor, &owner, false) || !owner) return false;
    *ownerOut = owner;
    return true;
}

bool BindNativeHeroEditorCallbacks(unsigned imageBase, void* panel,
                                   NativeHeroEditorCallbackSink sink,
                                   NativeHeroHostPaintReadySink hostPaintSink) {
    if (g_dispatchingEditorCallback || !imageBase || !panel || !sink ||
        !IsNativeHeroMoviePanel(imageBase, panel))
        return false;
    if (!PinCallbackModule(reinterpret_cast<const void*>(&OnHeroLevelSelectedNative))) return false;

    if (g_editorCallbacks.registeredPanel != panel) {
        g_editorCallbacks.registeredPanel = panel;
        g_editorCallbacks.levelRegistered = false;
        g_editorCallbacks.rewardRegistered = false;
        g_editorCallbacks.readyRegistered = false;
        g_editorCallbacks.paintRegistered = false;
    }

    if (!g_editorCallbacks.levelRegistered) {
        g_editorCallbacks.levelRegistered = RegisterNativeHeroMovieCallback(
            imageBase, panel, kLssHeroLevelSelectedCallback, &OnHeroLevelSelectedNative);
        if (!g_editorCallbacks.levelRegistered) return false;
    }
    if (!g_editorCallbacks.rewardRegistered) {
        g_editorCallbacks.rewardRegistered = RegisterNativeHeroMovieCallback(
            imageBase, panel, kLssNextWargearHoverCallback, &OnNextWargearHoverNative);
        if (!g_editorCallbacks.rewardRegistered) return false;
    }
    if (!g_editorCallbacks.readyRegistered) {
        g_editorCallbacks.readyRegistered = RegisterNativeHeroMovieCallback(
            imageBase, panel, kLssHeroReadyCallback, &OnHeroReadyNative);
        if (!g_editorCallbacks.readyRegistered) return false;
    }
    if (hostPaintSink && !g_editorCallbacks.paintRegistered) {
        g_editorCallbacks.paintRegistered = RegisterNativeHeroMovieCallback(
            imageBase, panel, kLssHostPaintReadyCallback, &OnHostPaintReadyNative);
        if (!g_editorCallbacks.paintRegistered) return false;
    }

    g_editorCallbacks.imageBase = imageBase;
    g_editorCallbacks.activePanel = panel;
    g_editorCallbacks.sink = sink;
    g_editorCallbacks.hostPaintSink = hostPaintSink;
    return true;
}

void ClearNativeHeroEditorCallbacks(void* panel) {
    if (panel && panel != g_editorCallbacks.activePanel) return;
    g_editorCallbacks.imageBase = 0u;
    g_editorCallbacks.activePanel = nullptr;
    g_editorCallbacks.sink = nullptr;
    g_editorCallbacks.hostPaintSink = nullptr;
}

bool BindNativeCompanionCancelCallback(unsigned imageBase, void* panel,
                                       NativeHeroCancelCallbackSink sink) {
    if (g_dispatchingEditorCallback || !imageBase || !panel || !sink ||
        !IsNativeHeroMoviePanel(imageBase, panel))
        return false;
    if (!PinCallbackModule(reinterpret_cast<const void*>(&OnCancelCompanionHeroNative))) return false;

    if (g_cancelCallbacks.registeredPanel != panel) {
        g_cancelCallbacks.registeredPanel = panel;
        g_cancelCallbacks.registered = false;
    }
    if (!g_cancelCallbacks.registered) {
        g_cancelCallbacks.registered = RegisterNativeHeroMovieCallback(
            imageBase, panel, kLssCancelCompanionHeroCallback, &OnCancelCompanionHeroNative);
        if (!g_cancelCallbacks.registered) return false;
    }

    g_cancelCallbacks.imageBase = imageBase;
    g_cancelCallbacks.activePanel = panel;
    g_cancelCallbacks.sink = sink;
    return true;
}

void ClearNativeCompanionCancelCallback(void* panel) {
    if (panel && panel != g_cancelCallbacks.activePanel) return;
    g_cancelCallbacks.imageBase = 0u;
    g_cancelCallbacks.activePanel = nullptr;
    g_cancelCallbacks.sink = nullptr;
}

} // namespace lss::dow2
