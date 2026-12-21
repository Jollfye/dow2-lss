#ifndef LSS_UI_LOBBY_LOBBY_INVITE_UI_STATE_H
#define LSS_UI_LOBBY_LOBBY_INVITE_UI_STATE_H

#include "../../core/session/session_state.h"

#include <cstdint>

namespace lss::ui {

// Resolves the host's effective global mode when party occupancy changes (Variant A):
// - If `member_count >= 2` and `current_mode == LSS_MODE_SOLO`: transitions `SOLO -> AI`
//   when `ai_ready` is true, falling back to `LSS_MODE_VANILLA` only if `!ai_ready`.
// - If `current_mode == LSS_MODE_AI` and `!ai_ready`: falls back to `LSS_MODE_VANILLA`.
// - Otherwise preserves `current_mode` (`SOLO` at `member_count <= 1`, `AI` at 1..3 humans
//   when `ai_ready`, and `VANILLA`/`FINAL STAND` at any member count).
LssGlobalModeV1 ResolveHostModeOnGuestArrival(
    LssGlobalModeV1 current_mode,
    unsigned member_count,
    bool ai_ready);

struct PromotedAiSlots {
    LssSlotKindV1 slot0 = LSS_SLOT_UNKNOWN;
    LssSlotKindV1 slot1 = LSS_SLOT_UNKNOWN;
    bool slot0_promoted = false;
    bool slot1_promoted = false;

    bool Changed() const { return slot0_promoted || slot1_promoted; }
};

// Computes promoted AI companion slot kinds when human guests arrive in AI mode:
// - `member_count <= 1`: preserves both slots untouched.
// - `member_count == 2`:
//   * if `slot0 == LSS_SLOT_OPEN` or `slot1 == LSS_SLOT_OPEN`, preserves both slots;
//   * if neither slot is `OPEN` (0 OPEN), promotes Slot 0 -> `LSS_SLOT_OPEN` and
//     preserves Slot 1 (`CUSTOM`/`RANDOM`/`EMPTY`).
// - `member_count >= 3`: promotes any non-`OPEN` slot to `LSS_SLOT_OPEN`.
PromotedAiSlots ComputePromotedAiSlotsOnGuestArrival(
    unsigned member_count,
    LssSlotKindV1 slot0,
    LssSlotKindV1 slot1);

struct EffectiveHostPauseState {
    LssGlobalModeV1 mode = LSS_MODE_VANILLA;
    bool is_ai_mode = false;
    bool is_solo_mode = false;
    bool is_vanilla_or_fs_mode = false;
    int open_slot_count = 0;
};

// Computes the effective host mode and post-arrival OPEN slot count for invite
// pause/unpause evaluation, even while an active modal editor defers visible
// lobby mode/slot switching:
// - Resolves `mode = ResolveHostModeOnGuestArrival(current_mode, member_count, ai_ready)`.
// - When `mode == LSS_MODE_AI`, applies `ComputePromotedAiSlotsOnGuestArrival` to
//   `slot0`/`slot1` and counts resulting `LSS_SLOT_OPEN` seats (`0`, `1`, or `2`).
// - Otherwise sets `open_slot_count = 0`.
EffectiveHostPauseState ResolveEffectivePauseStateOnGuestArrival(
    LssGlobalModeV1 current_mode,
    unsigned member_count,
    bool ai_ready,
    LssSlotKindV1 slot0,
    LssSlotKindV1 slot1);

struct LobbyCopyLinkVisibility {
    bool show1 = false;
    bool show2 = false;
};

// Computes visibility for the Row 2 (`show1` / ai1copylink_btn) and Row 3
// (`show2` / ai2copylink_btn) Copy Lobby Link share buttons.
//
// Rules:
// - Hidden whenever readiness is false, a modal hero/wargear editor is open,
//   the lobby is busy/searching/counting down, mode is SOLO, or the party is
//   empty/full (member_count < 1 || member_count >= 3).
// - When `is_host == true`:
//   * In AI mode: member_count == 1 shows Row 2 iff slot0_open and Row 3 iff
//     slot1_open; member_count == 2 shows Row 3 only iff both slot0_open && slot1_open.
//   * In VANILLA / FINAL STAND mode: member_count == 1 shows both Row 2 and Row 3;
//     member_count == 2 shows Row 3 only (`show1=false, show2=true`).
// - When `is_host == false` (joined guest):
//   * Row 2 is never shareable (`show1=false`).
//   * When member_count == 2, Row 3 (`show2`) is shown iff the 3rd seat is open:
//     either VANILLA / FINAL STAND or AI with both slot0_open && slot1_open.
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
    bool slot1_open);

// Tracks transient "Link copied!" feedback state (1800 ms per row, wrap-safe).
struct LobbyCopyLinkCopiedTracker {
    static constexpr uint32_t kCopiedDurationMs = 1800u;

    bool active[2] = {false, false};
    uint32_t expiry_ms[2] = {0u, 0u};

    void Reset();
    void Arm(unsigned slot_index, uint32_t now_ms, uint32_t duration_ms = kCopiedDurationMs);
    bool IsCopied(unsigned slot_index, uint32_t now_ms);
    bool AnyActive(uint32_t now_ms);
};

// Copies a NUL-terminated UTF-16 string to the Win32 clipboard (`CF_UNICODETEXT`),
// retrying `OpenClipboard(nullptr)` up to 3 times with 10 ms sleeps on contention.
bool CopyUnicodeTextToClipboard(const wchar_t* text);

} // namespace lss::ui

#endif // LSS_UI_LOBBY_LOBBY_INVITE_UI_STATE_H
