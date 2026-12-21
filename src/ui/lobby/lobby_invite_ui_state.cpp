#include "lobby_invite_ui_state.h"

#include <windows.h>

#include <cstring>
#include <cwchar>

namespace lss::ui {

LssGlobalModeV1 ResolveHostModeOnGuestArrival(
    LssGlobalModeV1 current_mode,
    unsigned member_count,
    bool ai_ready) {
    if (member_count >= 2u && current_mode == LSS_MODE_SOLO) {
        return ai_ready ? LSS_MODE_AI : LSS_MODE_VANILLA;
    }
    if (current_mode == LSS_MODE_AI && !ai_ready) {
        return LSS_MODE_VANILLA;
    }
    return current_mode;
}

PromotedAiSlots ComputePromotedAiSlotsOnGuestArrival(
    unsigned member_count,
    LssSlotKindV1 slot0,
    LssSlotKindV1 slot1) {
    PromotedAiSlots out{};
    out.slot0 = slot0;
    out.slot1 = slot1;
    if (member_count <= 1u) {
        return out;
    }
    if (member_count >= 3u) {
        if (slot0 != LSS_SLOT_OPEN) {
            out.slot0 = LSS_SLOT_OPEN;
            out.slot0_promoted = true;
        }
        if (slot1 != LSS_SLOT_OPEN) {
            out.slot1 = LSS_SLOT_OPEN;
            out.slot1_promoted = true;
        }
        return out;
    }
    if (slot0 != LSS_SLOT_OPEN && slot1 != LSS_SLOT_OPEN) {
        out.slot0 = LSS_SLOT_OPEN;
        out.slot0_promoted = true;
    }
    return out;
}

EffectiveHostPauseState ResolveEffectivePauseStateOnGuestArrival(
    LssGlobalModeV1 current_mode,
    unsigned member_count,
    bool ai_ready,
    LssSlotKindV1 slot0,
    LssSlotKindV1 slot1) {
    EffectiveHostPauseState out{};
    out.mode = ResolveHostModeOnGuestArrival(current_mode, member_count, ai_ready);
    out.is_ai_mode = (out.mode == LSS_MODE_AI);
    out.is_solo_mode = (out.mode == LSS_MODE_SOLO);
    out.is_vanilla_or_fs_mode = (out.mode == LSS_MODE_VANILLA);
    if (out.is_ai_mode) {
        const PromotedAiSlots promoted =
            ComputePromotedAiSlotsOnGuestArrival(member_count, slot0, slot1);
        out.open_slot_count =
            (promoted.slot0 == LSS_SLOT_OPEN ? 1 : 0) +
            (promoted.slot1 == LSS_SLOT_OPEN ? 1 : 0);
    }
    return out;
}

LobbyCopyLinkVisibility ComputeLobbyCopyLinkVisibility(
    bool is_host,
    bool readiness_ok,
    bool modal_editor_active,
    bool busy_or_searching,
    bool is_ai_mode,
    bool is_solo_mode,
    bool is_vanilla_or_fs_mode,
    int member_count,
    bool slot0_open,
    bool slot1_open) {
    LobbyCopyLinkVisibility out{};
    if (!readiness_ok || modal_editor_active || busy_or_searching || is_solo_mode) {
        return out;
    }
    if (member_count < 1 || member_count >= 3) {
        return out;
    }
    if (is_ai_mode && is_vanilla_or_fs_mode) {
        return out;
    }
    if (!is_host) {
        out.show1 = false;
        if (member_count == 2) {
            out.show2 = is_vanilla_or_fs_mode || (is_ai_mode && slot0_open && slot1_open);
        }
        return out;
    }
    if (is_ai_mode) {
        if (member_count == 1) {
            out.show1 = slot0_open;
            out.show2 = slot1_open;
        } else if (member_count == 2) {
            out.show1 = false;
            out.show2 = slot0_open && slot1_open;
        }
        return out;
    }
    if (is_vanilla_or_fs_mode) {
        out.show1 = (member_count == 1);
        out.show2 = (member_count == 1 || member_count == 2);
        return out;
    }
    return out;
}

void LobbyCopyLinkCopiedTracker::Reset() {
    active[0] = false;
    active[1] = false;
    expiry_ms[0] = 0u;
    expiry_ms[1] = 0u;
}

void LobbyCopyLinkCopiedTracker::Arm(unsigned slot_index, uint32_t now_ms, uint32_t duration_ms) {
    if (slot_index >= 2u) return;
    if (duration_ms == 0u) {
        active[slot_index] = false;
        expiry_ms[slot_index] = now_ms;
        return;
    }
    active[slot_index] = true;
    expiry_ms[slot_index] = now_ms + duration_ms;
}

bool LobbyCopyLinkCopiedTracker::IsCopied(unsigned slot_index, uint32_t now_ms) {
    if (slot_index >= 2u || !active[slot_index]) return false;
    const int32_t remaining = static_cast<int32_t>(expiry_ms[slot_index] - now_ms);
    if (remaining <= 0) {
        active[slot_index] = false;
        return false;
    }
    return true;
}

bool LobbyCopyLinkCopiedTracker::AnyActive(uint32_t now_ms) {
    const bool a = IsCopied(0u, now_ms);
    const bool b = IsCopied(1u, now_ms);
    return a || b;
}

bool CopyUnicodeTextToClipboard(const wchar_t* text) {
    if (!text || text[0] == L'\0') return false;
    const std::size_t len = std::wcslen(text);
    const std::size_t bytes = (len + 1u) * sizeof(wchar_t);

    bool opened = false;
    for (unsigned attempt = 0u; attempt < 4u; ++attempt) {
        if (OpenClipboard(nullptr) != FALSE) {
            opened = true;
            break;
        }
        if (attempt < 3u) {
            Sleep(10u);
        }
    }
    if (!opened) return false;

    if (EmptyClipboard() == FALSE) {
        CloseClipboard();
        return false;
    }

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hmem) {
        CloseClipboard();
        return false;
    }
    void* locked = GlobalLock(hmem);
    if (!locked) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }
    std::memcpy(locked, text, bytes);
    GlobalUnlock(hmem);

    if (SetClipboardData(CF_UNICODETEXT, hmem) == nullptr) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }

    CloseClipboard();
    return true;
}

} // namespace lss::ui
