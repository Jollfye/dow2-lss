#pragma once

namespace lss::ui {

const unsigned kLobbySlotKindCount = 4u;
const unsigned kLobbyLocaleTextCount = 8u;
const unsigned kStartBlockTooltipCount = 11u;
const unsigned kInviteLinkTextCount = 4u;
const unsigned kLssStartBlockTooltipBaseId = 65001012u;
const unsigned kLssFsStartBlockTooltipBaseId = 65002012u;
const unsigned kLssInviteLinkTextBaseId = 65001023u;
const unsigned kLssFsInviteLinkTextBaseId = 65002025u;

const unsigned kLssCopyLinkTooltipId = 65001023u;
const unsigned kLssLinkCopiedTooltipId = 65001024u;
const unsigned kLssStaleLobbyTitleId = 65001025u;
const unsigned kLssStaleLobbyBodyId = 65001026u;

const unsigned kLssFsCopyLinkTooltipId = 65002025u;
const unsigned kLssFsLinkCopiedTooltipId = 65002026u;
const unsigned kLssFsStaleLobbyTitleId = 65002027u;
const unsigned kLssFsStaleLobbyBodyId = 65002028u;

inline constexpr wchar_t kCopyLinkTooltipFallback[] = L"Copy invite link";
inline constexpr wchar_t kLinkCopiedTooltipFallback[] = L"Link copied!";
inline constexpr wchar_t kStaleLobbyTitleFallback[] = L"Lobby Unavailable";
inline constexpr wchar_t kStaleLobbyBodyFallback[] =
    L"This lobby no longer exists or is already closed.";

// The adapter supplies a synchronous, validated copy of one native resource.
typedef bool (*LobbyTextLookup)(void* context, unsigned id, wchar_t* out, unsigned cap);

// One zero-initialized instance lives for the module lifetime on the UI thread.
// Returned pointers remain valid for native vectors and movie publication.
class LobbyTextCatalog {
public:
    bool BeginNativeAttempt(bool testEngine);
    void SetStartBlockBaseId(unsigned baseId);
    void SetInviteLinkBaseId(unsigned baseId);
    const wchar_t* LookupSlotKind(unsigned item, LobbyTextLookup lookup, void* context);
    void LookupLobbyText(unsigned item, LobbyTextLookup lookup, void* context);
    void LookupStartBlockTooltip(unsigned item, LobbyTextLookup lookup, void* context);
    void LookupInviteLinkText(unsigned item, LobbyTextLookup lookup, void* context);
    const wchar_t* Text(unsigned item) const;
    const wchar_t* StartBlockTooltip(unsigned item) const;
    const wchar_t* InviteLinkText(unsigned item) const;
    const wchar_t* CopyLinkTooltip() const;
    const wchar_t* LinkCopiedTooltip() const;
    const wchar_t* StaleLobbyTitle() const;
    const wchar_t* StaleLobbyBody() const;
    unsigned NativeMask() const;

private:
    static constexpr unsigned kSlotKindTextCap = 256u;
    static constexpr unsigned kLobbyLocaleTextCap = 512u;
    wchar_t slotKindNativeLabels_[kLobbySlotKindCount][kSlotKindTextCap];
    bool nativeAttempted_;
    wchar_t lobbyNativeTexts_[kLobbyLocaleTextCount][kLobbyLocaleTextCap];
    const wchar_t* lobbyTexts_[kLobbyLocaleTextCount];
    wchar_t startBlockNativeTexts_[kStartBlockTooltipCount][kLobbyLocaleTextCap];
    const wchar_t* startBlockTexts_[kStartBlockTooltipCount];
    wchar_t inviteLinkNativeTexts_[kInviteLinkTextCount][kLobbyLocaleTextCap];
    const wchar_t* inviteLinkTexts_[kInviteLinkTextCount];
    unsigned nativeMask_;
    unsigned startBlockBaseId_;
    unsigned inviteLinkBaseId_;
};

}  // namespace lss::ui
