#include "lobby_text_catalog.h"

namespace lss::ui {
namespace {

const wchar_t* const kLobbyLocaleFallbacks[kLobbyLocaleTextCount] = {
    L"Face relentless waves of enemies, alone or alongside your companions. "
    L"Hold your ground and fight to the last. How long will you survive?",
    L"Start",
    L"Start a match on the selected map.",
    L"Random race and hero.\nA hero will be chosen when the battle begins.",
    L"Random hero wargear.\nA random loadout will be chosen for the hero.",
    L"Empty race and hero.\nNo hero will enter the battle from this slot.",
    L"Empty wargear.\nNo hero will enter the battle from this slot.",
    L"Select race and hero."
};
const wchar_t* const kLobbyTooltipReferences[6] = {
    L"$65001001", L"$65001002", L"$65001003",
    L"$65001004", L"$65001005", L"$65001006"
};
const wchar_t* const kStartBlockTooltipFallbacks[kStartBlockTooltipCount] = {
    L"Invite a player with the LSS mod to the OPEN slot, or switch the slot to EMPTY / AI.",
    L"Checking LSS mod compatibility for the player in the OPEN slot...",
    L"The player in the OPEN slot does not have the LSS mod. Invite a player with LSS or switch to VANILLA.",
    L"The player in the OPEN slot is using an older version of LSS. Update both clients to the same version.",
    L"The player in the OPEN slot is using a newer version of LSS. Update both clients to the same version.",
    L"The player in the OPEN slot is running a different mod variant (LSS / LSSFS). Use matching builds.",
    L"Please wait: the player in the OPEN slot is currently customizing their hero or wargear.",
    L"Switch enough companion slots to OPEN for all players in the party.",
    L"AI mode supports at most 3 players. Switch the mode to VANILLA.",
    L"Finish configuring the CUSTOM slot or choose a valid slot combination.",
    L"Only the party host can change lobby settings or start the match."
};
const wchar_t* const kStartBlockTooltipReferences[kStartBlockTooltipCount] = {
    L"$65001012", L"$65001013", L"$65001014", L"$65001015", L"$65001016",
    L"$65001017", L"$65001018", L"$65001019", L"$65001020", L"$65001021",
    L"$65001022"
};
const wchar_t* const kLssFsStartBlockTooltipFallbacks[kStartBlockTooltipCount] = {
    L"Invite a player with the LSSFS mod to the OPEN slot, or switch the slot to EMPTY / AI.",
    L"Checking LSSFS mod compatibility for the player in the OPEN slot...",
    L"The player in the OPEN slot does not have the LSSFS mod. Invite a player with LSSFS or switch to FINAL STAND.",
    L"The player in the OPEN slot is using an older version of LSSFS. Update both clients to the same version.",
    L"The player in the OPEN slot is using a newer version of LSSFS. Update both clients to the same version.",
    L"The player in the OPEN slot is running a different mod variant. Use matching LSSFS builds.",
    L"Please wait: the player in the OPEN slot is currently customizing their hero or wargear.",
    L"Switch enough companion slots to OPEN for all players in the party.",
    L"AI mode supports at most 3 players. Switch the mode to FINAL STAND.",
    L"Finish configuring the CUSTOM slot or choose a valid slot combination.",
    L"Only the party host can change lobby settings or start the match."
};
const wchar_t* const kLssFsStartBlockTooltipReferences[kStartBlockTooltipCount] = {
    L"$65002012", L"$65002013", L"$65002014", L"$65002015", L"$65002016",
    L"$65002017", L"$65002018", L"$65002019", L"$65002020", L"$65002021",
    L"$65002022"
};
const wchar_t* const kInviteLinkTextFallbacks[kInviteLinkTextCount] = {
    kCopyLinkTooltipFallback,
    kLinkCopiedTooltipFallback,
    kStaleLobbyTitleFallback,
    kStaleLobbyBodyFallback
};

unsigned EffectiveStartBlockBaseId(unsigned configured) {
    return configured == kLssFsStartBlockTooltipBaseId
        ? kLssFsStartBlockTooltipBaseId
        : kLssStartBlockTooltipBaseId;
}

unsigned EffectiveInviteLinkBaseId(unsigned configured, unsigned startBlockBaseId) {
    if (configured == kLssFsInviteLinkTextBaseId) return kLssFsInviteLinkTextBaseId;
    if (configured == kLssInviteLinkTextBaseId) return kLssInviteLinkTextBaseId;
    return startBlockBaseId == kLssFsStartBlockTooltipBaseId
        ? kLssFsInviteLinkTextBaseId
        : kLssInviteLinkTextBaseId;
}

}  // namespace

bool LobbyTextCatalog::BeginNativeAttempt(bool testEngine) {
    if (testEngine || nativeAttempted_) return false;
    nativeAttempted_ = true;
    return true;
}

void LobbyTextCatalog::SetStartBlockBaseId(unsigned baseId) {
    startBlockBaseId_ = EffectiveStartBlockBaseId(baseId);
    for (unsigned i = 0u; i < kStartBlockTooltipCount; ++i)
        startBlockTexts_[i] = 0;
}

void LobbyTextCatalog::SetInviteLinkBaseId(unsigned baseId) {
    inviteLinkBaseId_ = baseId == kLssFsInviteLinkTextBaseId
        ? kLssFsInviteLinkTextBaseId
        : kLssInviteLinkTextBaseId;
    for (unsigned i = 0u; i < kInviteLinkTextCount; ++i)
        inviteLinkTexts_[i] = 0;
}

const wchar_t* LobbyTextCatalog::LookupSlotKind(unsigned item, LobbyTextLookup lookup,
                                                void* context) {
    if (item >= kLobbySlotKindCount || !lookup ||
        !lookup(context, 65001007u + item, slotKindNativeLabels_[item], kSlotKindTextCap))
        return 0;
    return slotKindNativeLabels_[item];
}

void LobbyTextCatalog::LookupLobbyText(unsigned item, LobbyTextLookup lookup, void* context) {
    if (item >= kLobbyLocaleTextCount || !lookup) return;
    const unsigned id = item == 0u ? 65001011u : (item == 1u ? 508000u :
                        65001001u + item - 2u);
    if (lookup(context, id, lobbyNativeTexts_[item], kLobbyLocaleTextCap)) {
        nativeMask_ |= 1u << item;
        lobbyTexts_[item] = item < 2u ? lobbyNativeTexts_[item] :
                            kLobbyTooltipReferences[item - 2u];
    }
}

void LobbyTextCatalog::LookupStartBlockTooltip(unsigned item, LobbyTextLookup lookup,
                                             void* context) {
    if (item >= kStartBlockTooltipCount || !lookup) return;
    const unsigned baseId = EffectiveStartBlockBaseId(startBlockBaseId_);
    if (lookup(context, baseId + item, startBlockNativeTexts_[item], kLobbyLocaleTextCap)) {
        startBlockTexts_[item] = (baseId == kLssFsStartBlockTooltipBaseId)
            ? kLssFsStartBlockTooltipReferences[item]
            : kStartBlockTooltipReferences[item];
    }
}

void LobbyTextCatalog::LookupInviteLinkText(unsigned item, LobbyTextLookup lookup,
                                            void* context) {
    if (item >= kInviteLinkTextCount || !lookup) return;
    const unsigned baseId = EffectiveInviteLinkBaseId(inviteLinkBaseId_, startBlockBaseId_);
    if (lookup(context, baseId + item, inviteLinkNativeTexts_[item], kLobbyLocaleTextCap)) {
        inviteLinkTexts_[item] = inviteLinkNativeTexts_[item];
    }
}

const wchar_t* LobbyTextCatalog::Text(unsigned item) const {
    if (item >= kLobbyLocaleTextCount) return 0;
    return lobbyTexts_[item] ? lobbyTexts_[item] : kLobbyLocaleFallbacks[item];
}

const wchar_t* LobbyTextCatalog::StartBlockTooltip(unsigned item) const {
    if (item >= kStartBlockTooltipCount) return 0;
    if (startBlockTexts_[item]) return startBlockTexts_[item];
    return EffectiveStartBlockBaseId(startBlockBaseId_) == kLssFsStartBlockTooltipBaseId
        ? kLssFsStartBlockTooltipFallbacks[item]
        : kStartBlockTooltipFallbacks[item];
}

const wchar_t* LobbyTextCatalog::InviteLinkText(unsigned item) const {
    if (item >= kInviteLinkTextCount) return 0;
    return inviteLinkTexts_[item] ? inviteLinkTexts_[item] : kInviteLinkTextFallbacks[item];
}

const wchar_t* LobbyTextCatalog::CopyLinkTooltip() const {
    return InviteLinkText(0u);
}

const wchar_t* LobbyTextCatalog::LinkCopiedTooltip() const {
    return InviteLinkText(1u);
}

const wchar_t* LobbyTextCatalog::StaleLobbyTitle() const {
    return InviteLinkText(2u);
}

const wchar_t* LobbyTextCatalog::StaleLobbyBody() const {
    return InviteLinkText(3u);
}

unsigned LobbyTextCatalog::NativeMask() const { return nativeMask_; }

}  // namespace lss::ui
