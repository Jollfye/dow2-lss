#include "guest_lobby_projection.h"

#include <cstring>

#include "../../core/network/party_sync_protocol.h"
#include "lobby_mode_selection.h"

namespace lss::ui {
namespace {

void CopyBoundedToken(char* dst, size_t dstCap, const char* src) {
    if (!dst || dstCap == 0u) return;
    dst[0] = '\0';
    if (!src) return;
    size_t n = std::strlen(src);
    if (n >= dstCap) n = dstCap - 1u;
    if (n > 0u) std::memcpy(dst, src, n);
    dst[n] = '\0';
}

} // namespace

unsigned SlotItemFromKind(unsigned kind) {
    if (kind == LSS_SLOT_AI_RANDOM) return 1u;
    if (kind == LSS_SLOT_AI_CUSTOM) return 2u;
    if (kind == LSS_SLOT_OPEN) return 4u;
    return 3u;
}

LssSlotKindV1 SlotKindFromItem(unsigned item) {
    if (item == 1u) return LSS_SLOT_AI_RANDOM;
    if (item == 2u) return LSS_SLOT_AI_CUSTOM;
    if (item == 4u) return LSS_SLOT_OPEN;
    return LSS_SLOT_EMPTY;
}

PartySlotLayoutProjection ComputePartySlotLayout(unsigned memberCount,
                                                 bool localIsHost,
                                                 unsigned slot0Item,
                                                 unsigned slot1Item) {
    PartySlotLayoutProjection layout = {};
    (void)localIsHost;
    if (memberCount >= 3u && slot0Item == 4u && slot1Item == 4u) {
        layout.hideRow1 = false;
        layout.swapRows = false;
        layout.hideOpenArrows[0] = true;
        layout.hideOpenArrows[1] = true;
        return layout;
    }
    if (memberCount == 2u) {
        layout.hideRow1 = (slot0Item == 4u || slot1Item == 4u);
        layout.swapRows = (slot1Item == 4u && slot0Item != 4u);
        layout.hideOpenArrows[0] = (slot0Item == 4u);
        layout.hideOpenArrows[1] = (slot1Item == 4u && slot0Item != 4u);
    } else if (memberCount >= 3u) {
        layout.hideRow1 = (slot0Item == 4u || slot1Item == 4u);
        layout.swapRows = (slot1Item == 4u && slot0Item != 4u);
        layout.hideOpenArrows[0] = (slot0Item == 4u);
        layout.hideOpenArrows[1] = (slot1Item == 4u);
    }
    return layout;
}

GuestLobbyViewProjection ProjectGuestLobbyView(const GuestLobbyViewInput& input) {
    GuestLobbyViewProjection proj = {};
    proj.mirroredHeroIdx[0] = 0xFFu;
    proj.mirroredHeroIdx[1] = 0xFFu;
    if (!input.isGuest) {
        proj.showLevelDropdowns = true;
        return proj;
    }

    proj.guestReadOnly = true;
    proj.hideCustomEditHint = true;
    proj.showLevelDropdowns = false;
    const bool hostAi = input.hostCompat && input.hostGlobalMode == LSS_MODE_AI;
    proj.desiredMode = hostAi ? LSS_MODE_AI : LSS_MODE_VANILLA;
    proj.modeItem = (proj.desiredMode == LSS_MODE_AI) ? 2u : 0u;
    proj.aiCompositionBlocked = (proj.desiredMode == LSS_MODE_AI);
    proj.partyInviteAllowed = (proj.desiredMode == LSS_MODE_VANILLA);

    LssSessionStateV1& mirrored = proj.mirroredSession;
    mirrored.abi_version = LSS_SESSION_STATE_ABI_V1;
    mirrored.struct_size = static_cast<LssU32>(sizeof(mirrored));
    mirrored.phase = LSS_SESSION_EDITABLE;
    mirrored.start_kind = LSS_START_NONE;
    mirrored.global_mode = proj.desiredMode;
    mirrored.legacy_mode = (proj.desiredMode == LSS_MODE_AI) ? 2u : 0u;
    mirrored.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;

    if (proj.desiredMode == LSS_MODE_AI) {
        if (input.hostSlotsValid) {
            bool hasCustomSlot = false;
            bool allCustomReady = true;
            for (unsigned s = 0u; s < 2u; ++s) {
                const GuestLobbyHostSlotInput& src = input.hostSlots[s];
                LssSessionSlotV1& dst = mirrored.slots[s];
                dst.kind = static_cast<LssSlotKindV1>(src.kind);
                dst.fields = LSS_SLOT_HAS_KIND;
                if (dst.kind == LSS_SLOT_AI_RANDOM || dst.kind == LSS_SLOT_AI_CUSTOM) {
                    dst.level = (src.level >= 1u && src.level <= 20u) ? src.level : 20u;
                    dst.fields |= LSS_SLOT_HAS_LEVEL;
                }
                if (dst.kind == LSS_SLOT_AI_CUSTOM) {
                    hasCustomSlot = true;
                    if (src.heroIndex < lss::open_sync::kMaxSyncedHeroCount) {
                        proj.mirroredHeroIdx[s] = src.heroIndex;
                        const char* token = (src.heroIndex < lss::kHeroCount)
                            ? lss::HeroToken(src.heroIndex) : nullptr;
                        if (token) {
                            CopyBoundedToken(dst.hero, sizeof(dst.hero), token);
                            dst.fields |= LSS_SLOT_HAS_HERO;
                        }
                    }
                    if ((src.hasCells || src.customReady) &&
                        src.gearCount <= LSS_FROZEN_HOST_GEAR_MAX &&
                        src.heroIndex < lss::open_sync::kMaxSyncedHeroCount) {
                        dst.gear_count = src.gearCount;
                        dst.fields |= LSS_SLOT_HAS_GEAR;
                        for (unsigned k = 0u; k < src.gearCount; ++k) {
                            dst.gear[k] = src.gear[k];
                            proj.mirroredCells[s][k] = src.cells[k];
                        }
                        proj.mirroredHasCells[s] = src.hasCells;
                        proj.mirroredCustomReady[s] = src.customReady;
                    }
                    if (!proj.mirroredCustomReady[s]) allCustomReady = false;
                }
                proj.slotItems[s] = SlotItemFromKind(dst.kind);
                proj.slotLevels[s] = (dst.fields & LSS_SLOT_HAS_LEVEL) ? dst.level : 20u;
            }
            if (hasCustomSlot && allCustomReady) {
                mirrored.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
            }
        } else {
            mirrored.slots[0].kind = LSS_SLOT_OPEN;
            mirrored.slots[0].fields = LSS_SLOT_HAS_KIND;
            mirrored.slots[1].kind = LSS_SLOT_OPEN;
            mirrored.slots[1].fields = LSS_SLOT_HAS_KIND;
            proj.slotItems[0] = SlotItemFromKind(mirrored.slots[0].kind);
            proj.slotItems[1] = SlotItemFromKind(mirrored.slots[1].kind);
            proj.slotLevels[0] = 20u;
            proj.slotLevels[1] = 20u;
        }
        const PartySlotLayoutProjection layout = ComputePartySlotLayout(
            input.memberCount, false, proj.slotItems[0], proj.slotItems[1]);
        proj.hideRow1 = layout.hideRow1;
        proj.swapRows = layout.swapRows;
        proj.hideOpenArrows[0] = layout.hideOpenArrows[0];
        proj.hideOpenArrows[1] = layout.hideOpenArrows[1];
    }

    return proj;
}

bool ShouldRepaintGuestMirror(const GuestMirrorRepaintState& state,
                              unsigned form,
                              unsigned movie,
                              unsigned selectCount,
                              const GuestLobbyViewProjection& proj,
                              unsigned companionControls) {
    return !state.active ||
        state.form != form ||
        state.movie != movie ||
        state.selectCount != selectCount ||
        state.syncedMode != proj.desiredMode ||
        state.syncedSlotItems[0] != proj.slotItems[0] ||
        state.syncedSlotItems[1] != proj.slotItems[1] ||
        state.syncedSlotLevels[0] != proj.slotLevels[0] ||
        state.syncedSlotLevels[1] != proj.slotLevels[1] ||
        state.syncedHideRow1 != proj.hideRow1 ||
        state.syncedSwapRows != proj.swapRows ||
        state.syncedLockBothOpen != (proj.hideOpenArrows[0] && proj.hideOpenArrows[1]) ||
        state.syncedCompanionControls != companionControls;
}

bool MirroredCellsChanged(bool initialized,
                          const bool prevHasCells[2],
                          const bool prevCustomReady[2],
                          const unsigned prevCells[2][LSS_FROZEN_HOST_GEAR_MAX],
                          const GuestLobbyViewProjection& proj) {
    if (!initialized) return true;
    for (unsigned s = 0u; s < 2u; ++s) {
        if (prevHasCells[s] != proj.mirroredHasCells[s] ||
            prevCustomReady[s] != proj.mirroredCustomReady[s]) {
            return true;
        }
        for (unsigned k = 0u; k < LSS_FROZEN_HOST_GEAR_MAX; ++k) {
            if (prevCells[s][k] != proj.mirroredCells[s][k]) return true;
        }
    }
    return false;
}

} // namespace lss::ui
