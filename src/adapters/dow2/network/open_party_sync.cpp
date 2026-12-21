#include "open_party_sync.h"

#include <cstring>

#if defined(LSS_UNIFIED_RUNTIME) && !defined(LSS_LOCAL_PLAY_ONLY)
#include <stdio.h>
#include <stdarg.h>
#include <windows.h>

#include "../runtime/game_image/native_memory_guard.h"
#endif

namespace lss::open_sync {
namespace {

inline constexpr uint8_t kMagic[4] = {'L', 'S', 'S', 'O'};
inline constexpr unsigned kNetworkManagerRva = 0x00F35030u;
inline constexpr unsigned kArbiterEnvelopeVectorOffset = 0x10u;
inline constexpr unsigned kArbiterEnvelopeCountOffset = 0x18u;
inline constexpr unsigned kArbiterEnvelopeItemStride = 0x20u;
inline constexpr unsigned kArbiterEnvelopeItemMax = 64u;
inline constexpr unsigned kArbiterItemPayloadOffset = 0x10u;
inline constexpr unsigned kArbiterItemSizeOffset = 0x18u;
inline constexpr unsigned char kArbiterPrologueBytes[kArbiterOnMessageSteal] = {
    0x55u, 0x8Bu, 0xECu, 0x83u, 0xE4u, 0xF8u,
};
inline constexpr unsigned char kArbiterResumeBytes[2] = {0x6Au, 0xFFu};

void WriteRel32(unsigned char* slot, unsigned fromNext, unsigned target) {
    const unsigned rel = static_cast<unsigned>(
        static_cast<int>(static_cast<long long>(target) - static_cast<long long>(fromNext)));
    for (unsigned i = 0u; i < 4u; ++i)
        slot[i] = static_cast<unsigned char>((rel >> (8u * i)) & 0xFFu);
}

bool FitsRel32Local(unsigned fromNext, unsigned target) {
    const long long diff = static_cast<long long>(target) - static_cast<long long>(fromNext);
    return diff >= -2147483647LL && diff <= 2147483647LL;
}

bool MatchesRemotePartyMember(const lss::dow2::NativeLastStandPartySnapshot& party,
                              unsigned hostUidLo, unsigned hostUidHi,
                              unsigned lo, unsigned hi) {
    if (!IsValidAccountUid(lo, hi) || (lo == hostUidLo && hi == hostUidHi)) return false;
    for (unsigned i = 0u; i < party.memberCount && i < 3u; ++i) {
        if (party.members[i].uidLo == lo && party.members[i].uidHi == hi) return true;
    }
    return false;
}

enum class FrozenPartyMembers { Confirmed, Incomplete, Changed };

FrozenPartyMembers CompareFrozenMembers(const lss::dow2::NativeLastStandPartySnapshot& party,
                                        const SyncSnapshotV3Payload& snapshot) {
    if (snapshot.guestCount == 0u || snapshot.guestCount > kMaxSyncedGuests || party.memberCount != 1u + snapshot.guestCount) return FrozenPartyMembers::Changed;
    const CompactPeerSlot* seats[] = {&snapshot.hostSlot, &snapshot.guestSlots[0], &snapshot.guestSlots[1]};
    unsigned seen = 0u;
    for (unsigned i = 0u; i < party.memberCount; ++i) {
        const auto& member = party.members[i];
        if (!IsValidAccountUid(member.uidLo, member.uidHi)) continue;
        unsigned seat = 0u;
        while (seat < party.memberCount &&
               (member.uidLo != seats[seat]->uidLo || member.uidHi != seats[seat]->uidHi)) ++seat;
        if (seat == party.memberCount) return FrozenPartyMembers::Changed;
        seen |= 1u << seat;
    }
    return seen == (1u << party.memberCount) - 1u ? FrozenPartyMembers::Confirmed : FrozenPartyMembers::Incomplete;
}

bool FindRemotePartyMemberUid(const lss::dow2::NativeLastStandPartySnapshot& party,
                              unsigned hostUidLo, unsigned hostUidHi,
                              unsigned* loOut, unsigned* hiOut) {
    if (!loOut || !hiOut) return false;
    *loOut = 0u;
    *hiOut = 0u;
    for (unsigned i = 0u; i < party.memberCount && i < 3u; ++i) {
        const unsigned lo = party.members[i].uidLo;
        const unsigned hi = party.members[i].uidHi;
        if (IsValidAccountUid(lo, hi) && (lo != hostUidLo || hi != hostUidHi)) {
            if (hostUidLo == 0u && hostUidHi == 0u && party.memberCount >= 2u && i == 0u) continue;
            *loOut = lo;
            *hiOut = hi;
            return true;
        }
    }
    if (party.memberCount >= 2u && IsValidAccountUid(party.members[1].uidLo, party.members[1].uidHi)) {
        *loOut = party.members[1].uidLo;
        *hiOut = party.members[1].uidHi;
        return true;
    }
    return false;
}

void ResolvePartyHostUid(const lss::dow2::NativeLastStandPartySnapshot& party,
                         unsigned* loOut, unsigned* hiOut) {
    unsigned lo = 0u, hi = 0u;
    if (party.localIsHost && IsValidAccountUid(party.localUidLo, party.localUidHi)) {
        lo = party.localUidLo;
        hi = party.localUidHi;
    } else if (party.memberCount >= 1u) {
        lo = party.members[0].uidLo;
        hi = party.members[0].uidHi;
    }
    if (loOut) *loOut = lo;
    if (hiOut) *hiOut = hi;
}

void CollectPartyGuestUids(const lss::dow2::NativeLastStandPartySnapshot& party,
                           uint32_t loOut[kMaxSyncedGuests],
                           uint32_t hiOut[kMaxSyncedGuests],
                           unsigned* countOut) {
    for (unsigned g = 0u; g < kMaxSyncedGuests; ++g) {
        loOut[g] = 0u;
        hiOut[g] = 0u;
    }
    unsigned hostLo = 0u, hostHi = 0u;
    ResolvePartyHostUid(party, &hostLo, &hostHi);
    unsigned count = 0u;
    for (unsigned i = 0u; i < party.memberCount && i < 3u && count < kMaxSyncedGuests; ++i) {
        const unsigned lo = party.members[i].uidLo;
        const unsigned hi = party.members[i].uidHi;
        if (!IsValidAccountUid(lo, hi)) continue;
        if (IsValidAccountUid(hostLo, hostHi) && lo == hostLo && hi == hostHi) continue;
        if (!IsValidAccountUid(hostLo, hostHi) && i == 0u && party.memberCount >= 2u) continue;
        bool dup = false;
        for (unsigned j = 0u; j < count; ++j) {
            if (loOut[j] == lo && hiOut[j] == hi) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            loOut[count] = lo;
            hiOut[count] = hi;
            ++count;
        }
    }
    if (count == 0u && party.memberCount >= 2u) {
        unsigned fallbackLo = 0u, fallbackHi = 0u;
        if (FindRemotePartyMemberUid(party, hostLo, hostHi, &fallbackLo, &fallbackHi)) {
            loOut[0] = fallbackLo;
            hiOut[0] = fallbackHi;
            count = 1u;
        }
    }
    if (countOut) *countOut = count;
}

bool ResolveLocalPartyMemberUid(const lss::dow2::NativeLastStandPartySnapshot& party,
                                unsigned* loOut, unsigned* hiOut) {
    if (!loOut || !hiOut) return false;
    *loOut = 0u;
    *hiOut = 0u;
    if (IsValidAccountUid(party.localUidLo, party.localUidHi)) {
        *loOut = party.localUidLo;
        *hiOut = party.localUidHi;
        return true;
    }
    if (party.localIsHost) {
        if (party.memberCount >= 1u && IsValidAccountUid(party.members[0].uidLo, party.members[0].uidHi)) {
            *loOut = party.members[0].uidLo;
            *hiOut = party.members[0].uidHi;
            return true;
        }
        return false;
    }
    if (party.memberCount == 2u) {
        return FindRemotePartyMemberUid(party, party.members[0].uidLo, party.members[0].uidHi,
                                        loOut, hiOut);
    }
    return false;
}

unsigned CompatSeverityRank(lss::GuestModCompatStatus compat) {
    switch (compat) {
    case lss::GuestModCompatStatus::MissingMod: return 5u;
    case lss::GuestModCompatStatus::DifferentMod: return 4u;
    case lss::GuestModCompatStatus::VersionOlder: return 3u;
    case lss::GuestModCompatStatus::VersionNewer: return 2u;
    case lss::GuestModCompatStatus::None:
    case lss::GuestModCompatStatus::Checking: return 1u;
    case lss::GuestModCompatStatus::Compatible:
    default: return 0u;
    }
}

bool MakePaintFromCompactSlot(const CompactPeerSlot& slot, lss::LocalHostPaint* out) {
    if (!out || !slot.occupied || !slot.hasPaint || slot.heroIndex >= kMaxSyncedHeroCount ||
        !LssFrozenAiPaintKeySafeV1(slot.chapterKey)) {
        return false;
    }
    std::memset(out, 0, sizeof(*out));
    out->hero_id = slot.heroIndex;
    out->palette = slot.palette;
    const size_t keyLen = std::strlen(slot.chapterKey);
    const size_t copyLen = keyLen < (sizeof(out->chapter_key) - 1u)
        ? keyLen : (sizeof(out->chapter_key) - 1u);
    if (copyLen > 0u) std::memcpy(out->chapter_key, slot.chapterKey, copyLen);
    out->chapter_key[copyLen] = '\0';
    return true;
}

PeerAiProfileSnapshot SelectedLobbyProfile(const CompactPeerSlot& slot) {
    PeerAiProfileSnapshot out = {};
    out.valid = true;
    out.revision = slot.revision;
    out.hasSelectedHero = true;
    out.selectedHeroIndex = slot.heroIndex;
    auto& entry = out.heroes[slot.heroIndex];
    entry.valid = true;
    entry.level = slot.level;
    entry.gearCount = slot.gearCount;
    entry.hasCells = slot.hasCells != 0u;
    for (unsigned i = 0; i < slot.gearCount; ++i) {
        entry.gear[i] = slot.items[i].itemId;
        entry.cells[i] = slot.items[i].cellIndex;
    }
    out.hasPaint = MakePaintFromCompactSlot(slot, &out.paint);
    return out;
}

bool MatchesLocalGuestSelection(const PeerAiProfileSnapshot& local, bool hasHero, unsigned hero,
                                bool hasPaint, const lss::LocalHostPaint& paint) {
    return (!local.hasSelectedHero || !hasHero || local.selectedHeroIndex == hero) &&
        local.hasPaint == hasPaint && (!hasPaint || PeerPaintsEqual(local.paint, paint));
}

HelloPayload LocalHelloFields(unsigned productId, unsigned mode, bool editing) {
    HelloPayload hello = {};
    hello.protoVersion = static_cast<uint8_t>(lss::version::kProductProtoV2);
    hello.productId = static_cast<uint8_t>(productId);
    hello.major = static_cast<uint16_t>(lss::version::kMajor);
    hello.minor = static_cast<uint16_t>(lss::version::kMinor);
    hello.patch = static_cast<uint16_t>(lss::version::kPatch);
    hello.globalMode = static_cast<uint8_t>(mode);
    hello.peerEditing = editing ? 1u : 0u;
    return hello;
}

} // namespace

unsigned BuildOpenPartySyncStub(unsigned char* out, unsigned capacity, unsigned stubVa,
                                unsigned handlerVa, unsigned resumeVa) {
    if (!out || capacity < kOpenPartySyncStubCodeBytes ||
        !stubVa || !handlerVa || !resumeVa ||
        stubVa > 0xFFFFFFFFu - kOpenPartySyncStubCodeBytes ||
        !FitsRel32Local(stubVa + kOpenPartySyncStubCodeBytes, resumeVa)) {
        return 0u;
    }
    unsigned n = 0u;
    out[n++] = 0x60u; // pushad
    out[n++] = 0x9Cu; // pushfd
    out[n++] = 0xFFu; out[n++] = 0x74u; out[n++] = 0x24u; out[n++] = 0x2Cu; // push [esp+0x2C] (envelope)
    out[n++] = 0xFFu; out[n++] = 0x74u; out[n++] = 0x24u; out[n++] = 0x2Cu; // push [esp+0x2C] (arbiter)
    out[n++] = 0xB8u; // mov eax, imm32 (handlerVa)
    out[n++] = static_cast<unsigned char>(handlerVa & 0xFFu);
    out[n++] = static_cast<unsigned char>((handlerVa >> 8u) & 0xFFu);
    out[n++] = static_cast<unsigned char>((handlerVa >> 16u) & 0xFFu);
    out[n++] = static_cast<unsigned char>((handlerVa >> 24u) & 0xFFu);
    out[n++] = 0xFFu; out[n++] = 0xD0u; // call eax
    out[n++] = 0x83u; out[n++] = 0xC4u; out[n++] = 0x08u; // add esp, 8
    out[n++] = 0x9Du; // popfd
    out[n++] = 0x61u; // popad
    for (unsigned i = 0u; i < kArbiterOnMessageSteal; ++i)
        out[n++] = kArbiterPrologueBytes[i];
    out[n++] = 0xE9u; // jmp rel32 resumeVa
    WriteRel32(out + n, stubVa + n + 4u, resumeVa);
    n += 4u;
    return n;
}

void OpenPartySyncState::Reset() {
    ClearHostSync();
    lastGuestCountdown_ = {};
    hostSteamLobbyDirty_ = false;
    hostDirtyPartyUidLo_ = 0u;
    hostDirtyPartyUidHi_ = 0u;
    inviteLinkShared_ = false;
    inviteLinkSharedPartyUidLo_ = 0u;
    inviteLinkSharedPartyUidHi_ = 0u;
    ClearInvitePauseState();
    ClearInviteStartRotatedState();
    ClearGuestSession();
    ResetHelloState();
    hostLobbyMode_ = LSS_MODE_VANILLA;
    hostShareableInviteLobbyId_ = 0u;
    localProfile_ = {};
    localEditing_ = false;
    localHostSlots_ = {};
    lastRefusal_ = "none";
}

void OpenPartySyncState::SetLocalProductId(unsigned productId) {
    if (productId == lss::version::kProductLss ||
        productId == lss::version::kProductLssFs ||
        productId == lss::version::kProductThirdVariant) {
        localProductId_ = productId;
    }
}

void OpenPartySyncState::ResetHelloState() {
    remoteGuestRoster_ = {};
    lastHostUpdate_ = 0u;
    lobbyFreezeGeneration_ = lobbyLocalUidLo_ = lobbyLocalUidHi_ = 0u;
    helloActive_ = false;
    helloIsHost_ = false;
    helloPartyUidLo_ = 0u;
    helloPartyUidHi_ = 0u;
    helloPeerUidLo_ = 0u;
    helloPeerUidHi_ = 0u;
    helloStartMs_ = 0u;
    helloLastTxMs_ = 0u;
    helloRetransmitCount_ = 0u;
    helloAcked_ = false;
    guestCompat_ = lss::GuestModCompatStatus::None;
    peerEditing_ = false;
    hostHelloReceived_ = false;
    hostHelloGlobalMode_ = LSS_MODE_VANILLA;
    hostHelloCompat_ = lss::GuestModCompatStatus::None;
    remoteHostInviteLobbyId_ = 0u;
    helloDirty_ = false;
    guestHelloAckDirty_ = false;
    hasRemoteGuestProfile_ = false;
    remoteGuestProfile_ = {};
    hasRemoteHostProfile_ = false;
    remoteHostProfile_ = {};
    remoteHostEditing_ = false;
    hasRemoteHostSlots_ = false;
    remoteHostSlots_ = {};
    std::memset(guestPeers_, 0, sizeof(guestPeers_));
    std::memset(guestFirstSeenMs_, 0, sizeof(guestFirstSeenMs_));
    activeGuestCount_ = 0u;
}

void OpenPartySyncState::SyncPrimaryGuestPeerFromHello() {
    if (activeGuestCount_ <= 1u && !guestPeers_[1].present) {
        GuestPeerState& primary = guestPeers_[0];
        primary.present = helloActive_ && helloIsHost_ && IsValidAccountUid(helloPeerUidLo_, helloPeerUidHi_);
        primary.uidLo = helloPeerUidLo_;
        primary.uidHi = helloPeerUidHi_;
        primary.helloAcked = helloAcked_;
        primary.compat = guestCompat_;
        primary.editing = peerEditing_;
        primary.syncAcked = (hostStatus_ == HostSyncStatus::Acked);
        primary.hasProfile = hasRemoteGuestProfile_;
        primary.profile = remoteGuestProfile_;
    }
}

void OpenPartySyncState::SyncAggregateFromGuestPeers() {
    if (!helloActive_ || !helloIsHost_ || activeGuestCount_ == 0u) {
        helloAcked_ = false;
        guestCompat_ = lss::GuestModCompatStatus::None;
        peerEditing_ = false;
        hasRemoteGuestProfile_ = false;
        remoteGuestProfile_ = {};
        helloPeerUidLo_ = 0u;
        helloPeerUidHi_ = 0u;
        return;
    }
    helloPeerUidLo_ = guestPeers_[0].uidLo;
    helloPeerUidHi_ = guestPeers_[0].uidHi;
    hasRemoteGuestProfile_ = guestPeers_[0].hasProfile;
    remoteGuestProfile_ = guestPeers_[0].profile;
    bool allAcked = true;
    bool anyEditing = false;
    unsigned worstRank = 0u;
    lss::GuestModCompatStatus worstCompat = lss::GuestModCompatStatus::Compatible;
    for (unsigned g = 0u; g < activeGuestCount_ && g < kMaxSyncedGuests; ++g) {
        const GuestPeerState& peer = guestPeers_[g];
        if (!peer.helloAcked) allAcked = false;
        if (peer.editing) anyEditing = true;
        const unsigned rank = CompatSeverityRank(peer.compat);
        if (rank > worstRank) {
            worstRank = rank;
            worstCompat = peer.compat;
        }
    }
    helloAcked_ = allAcked;
    peerEditing_ = anyEditing;
    guestCompat_ = worstCompat;
}

bool OpenPartySyncState::ReconcileGuestPeers(const lss::dow2::NativeLastStandPartySnapshot& party,
                                             uint32_t nowMs) {
    uint32_t uidLo[kMaxSyncedGuests] = {};
    uint32_t uidHi[kMaxSyncedGuests] = {};
    unsigned count = 0u;
    CollectPartyGuestUids(party, uidLo, uidHi, &count);

    GuestPeerState nextPeers[kMaxSyncedGuests] = {};
    uint32_t nextFirstSeen[kMaxSyncedGuests] = {};
    bool changed = (count != activeGuestCount_);
    for (unsigned g = 0u; g < count && g < kMaxSyncedGuests; ++g) {
        int matchedOld = -1;
        for (unsigned oldIdx = 0u; oldIdx < activeGuestCount_ && oldIdx < kMaxSyncedGuests; ++oldIdx) {
            if (guestPeers_[oldIdx].present &&
                guestPeers_[oldIdx].uidLo == uidLo[g] &&
                guestPeers_[oldIdx].uidHi == uidHi[g]) {
                matchedOld = static_cast<int>(oldIdx);
                break;
            }
        }
        if (matchedOld >= 0) {
            nextPeers[g] = guestPeers_[matchedOld];
            nextFirstSeen[g] = guestFirstSeenMs_[matchedOld];
            if (static_cast<unsigned>(matchedOld) != g) changed = true;
        } else {
            nextPeers[g].present = true;
            nextPeers[g].uidLo = uidLo[g];
            nextPeers[g].uidHi = uidHi[g];
            nextPeers[g].compat = lss::GuestModCompatStatus::Checking;
            nextFirstSeen[g] = nowMs;
            changed = true;
        }
    }
    for (unsigned g = 0u; g < kMaxSyncedGuests; ++g) {
        guestPeers_[g] = nextPeers[g];
        guestFirstSeenMs_[g] = nextFirstSeen[g];
    }
    activeGuestCount_ = count;
    SyncAggregateFromGuestPeers();
    return changed;
}

int OpenPartySyncState::FindGuestPeerIndexForSender(const lss::dow2::NativeLastStandPartySnapshot& party,
                                                    uint32_t hdrSenderLo, uint32_t hdrSenderHi,
                                                    uint32_t envSenderLo, uint32_t envSenderHi) const {
    if (IsValidAccountUid(hdrSenderLo, hdrSenderHi)) {
        for (unsigned g = 0u; g < activeGuestCount_ && g < kMaxSyncedGuests; ++g) {
            if (guestPeers_[g].present &&
                guestPeers_[g].uidLo == hdrSenderLo &&
                guestPeers_[g].uidHi == hdrSenderHi) {
                return static_cast<int>(g);
            }
        }
        if (party.memberCount == 2u && activeGuestCount_ == 1u &&
            !MatchesRemotePartyMember(party, party.members[0].uidLo, party.members[0].uidHi,
                                      hdrSenderLo, hdrSenderHi)) {
            return -1;
        }
    }
    if (IsValidAccountUid(envSenderLo, envSenderHi)) {
        for (unsigned g = 0u; g < activeGuestCount_ && g < kMaxSyncedGuests; ++g) {
            if (guestPeers_[g].present &&
                guestPeers_[g].uidLo == envSenderLo &&
                guestPeers_[g].uidHi == envSenderHi) {
                return static_cast<int>(g);
            }
        }
    }
    if (!IsValidAccountUid(hdrSenderLo, hdrSenderHi) &&
        !IsValidAccountUid(envSenderLo, envSenderHi) &&
        party.memberCount == 2u && activeGuestCount_ == 1u && guestPeers_[0].present) {
        return 0;
    }
    return -1;
}

void OpenPartySyncState::SetHostLobbyMode(unsigned globalMode) {
    if (hostLobbyMode_ != globalMode) {
        hostLobbyMode_ = globalMode;
        helloLastTxMs_ = 0u;
        helloDirty_ = true;
    }
}

void OpenPartySyncState::SetHostShareableInviteLobbyId(uint32_t lobbyId) {
    if (hostShareableInviteLobbyId_ != lobbyId) {
        hostShareableInviteLobbyId_ = lobbyId;
        helloLastTxMs_ = 0u;
        helloDirty_ = true;
    }
}

bool OpenPartySyncState::QueryGuestHostInviteLobbyId(uint32_t* lobbyIdOut) const {
    if (lobbyIdOut) *lobbyIdOut = 0u;
    if (!helloActive_ || helloIsHost_ || !hostHelloReceived_ ||
        hostHelloCompat_ != lss::GuestModCompatStatus::Compatible ||
        remoteHostInviteLobbyId_ == 0u) {
        return false;
    }
    if (lobbyIdOut) *lobbyIdOut = remoteHostInviteLobbyId_;
    return true;
}

bool OpenPartySyncState::SetLocalLobbyProfile(const PeerAiProfileSnapshot& profile, bool editing) {
    const bool invalidAppearance = (profile.hasPaint && !ValidateFrozenHostPaintPayload(profile.paint)) ||
                                  (!profile.hasPaint && profile.paint.palette.present);
    const PeerAiProfileSnapshot normalized = invalidAppearance ? PeerAiProfileSnapshot{} : NormalizePeerAiProfile(profile);
    if (invalidAppearance) {
        editing = true;
        lastRefusal_ = "local_human_appearance_invalid";
    }
    if (PeerAiProfilesEqual(localProfile_, normalized) && localEditing_ == editing) return false;
    localProfile_ = normalized;
    localEditing_ = editing;
    if (helloActive_) {
        if (helloIsHost_) {
            helloDirty_ = true;
        } else if (hostHelloReceived_) {
            guestHelloAckDirty_ = true;
        }
    }
    return true;
}

bool OpenPartySyncState::SetHostLobbySlots(const HostLobbySlotsSnapshot& slots) {
    const HostLobbySlotsSnapshot normalized = NormalizeHostLobbySlots(slots);
    if (HostLobbySlotsEqual(localHostSlots_, normalized)) return false;
    localHostSlots_ = normalized;
    if (helloActive_ && helloIsHost_) {
        helloDirty_ = true;
    }
    return true;
}

bool OpenPartySyncState::ReadRemoteGuestLobbyProfile(PeerAiProfileSnapshot* out,
                                                       bool* peerEditing) const {
    return ReadRemoteGuestLobbyProfileAt(0u, out, peerEditing);
}

bool OpenPartySyncState::ReadRemoteLobbyProfileByUid(unsigned uidLo, unsigned uidHi, PeerAiProfileSnapshot* out,
                                                     bool* editing) const {
    if (editing) *editing = false;
    if (!out || !helloActive_ || !IsValidAccountUid(uidLo, uidHi)) return false;
    if (helloIsHost_) {
        for (unsigned i = 0; i < activeGuestCount_; ++i) {
            if (guestPeers_[i].uidLo == uidLo && guestPeers_[i].uidHi == uidHi)
                return ReadRemoteGuestLobbyProfileAt(i, out, editing);
        }
        return false;
    }
    if (uidLo == helloPeerUidLo_ && uidHi == helloPeerUidHi_)
        return ReadRemoteHostLobbyProfile(out, editing);
    if (uidLo == lobbyLocalUidLo_ && uidHi == lobbyLocalUidHi_) return false;
    if (!IsValidAccountUid(lobbyLocalUidLo_, lobbyLocalUidHi_)) return false;
    for (unsigned i = 0; i < remoteGuestRoster_.count; ++i) {
        const auto& slot = remoteGuestRoster_.slots[i];
        if (slot.uidLo != uidLo || slot.uidHi != uidHi) continue;
        *out = SelectedLobbyProfile(slot);
        if (editing) *editing = remoteGuestRoster_.editing[i];
        return true;
    }
    return false;
}

bool OpenPartySyncState::ReadRemoteGuestLobbyProfileAt(unsigned guestIndex,
                                                         PeerAiProfileSnapshot* out,
                                                         bool* peerEditing) const {
    if (guestIndex >= kMaxSyncedGuests || !helloActive_ || !helloIsHost_ ||
        guestIndex >= activeGuestCount_ || !guestPeers_[guestIndex].present) {
        if (peerEditing) *peerEditing = false;
        return false;
    }
    if (peerEditing) *peerEditing = guestPeers_[guestIndex].editing;
    if (!out || !guestPeers_[guestIndex].hasProfile) return false;
    *out = guestPeers_[guestIndex].profile;
    return true;
}

bool OpenPartySyncState::ReadRemoteHostLobbyProfile(PeerAiProfileSnapshot* out,
                                                      bool* peerEditing) const {
    if (peerEditing) *peerEditing = remoteHostEditing_;
    if (!out || !helloActive_ || helloIsHost_ || !hostHelloReceived_ || !hasRemoteHostProfile_) {
        return false;
    }
    *out = remoteHostProfile_;
    return true;
}

bool OpenPartySyncState::ReadRemoteHostLobbySlots(HostLobbySlotsSnapshot* out) const {
    if (!out || !helloActive_ || helloIsHost_ || !hostHelloReceived_ || !hasRemoteHostSlots_ ||
        hostHelloCompat_ != lss::GuestModCompatStatus::Compatible ||
        hostHelloGlobalMode_ != LSS_MODE_AI) {
        return false;
    }
    *out = remoteHostSlots_;
    return true;
}

lss::GuestModCompatStatus OpenPartySyncState::HostGuestCompat(bool* guestEditing) const {
    if (guestEditing) *guestEditing = peerEditing_;
    return guestCompat_;
}

void OpenPartySyncState::HostGuestCompatList(lss::GuestModCompatStatus compats[kMaxSyncedGuests],
                                             bool editing[kMaxSyncedGuests],
                                             unsigned* countOut) const {
    const unsigned count = (helloActive_ && helloIsHost_)
        ? (activeGuestCount_ <= kMaxSyncedGuests ? activeGuestCount_ : kMaxSyncedGuests)
        : 0u;
    for (unsigned g = 0u; g < kMaxSyncedGuests; ++g) {
        if (compats) {
            compats[g] = (g < count && guestPeers_[g].present)
                ? guestPeers_[g].compat : lss::GuestModCompatStatus::None;
        }
        if (editing) {
            editing[g] = (g < count && guestPeers_[g].present) ? guestPeers_[g].editing : false;
        }
    }
    if (countOut) *countOut = count;
}

void OpenPartySyncState::SendHelloPacket(const lss::dow2::NativeLastStandPartySnapshot& party,
                                         uint8_t opcode, uint32_t nowMs,
                                         const WireTransportPorts& ports) {
    const auto payload = LocalHelloFields(localProductId_, party.localIsHost ? hostLobbyMode_ : 0u, localEditing_);

    unsigned senderLo = 0u;
    unsigned senderHi = 0u;
    if (!ResolveLocalPartyMemberUid(party, &senderLo, &senderHi)) {
        if (party.localIsHost && party.memberCount >= 1u) {
            senderLo = party.members[0].uidLo;
            senderHi = party.members[0].uidHi;
        } else if (opcode == kOpHelloAck && !party.localIsHost) {
            return;
        }
    }
    const HostLobbySlotsSnapshot* hostSlots =
        (opcode == kOpHello && localHostSlots_.valid) ? &localHostSlots_ : nullptr;
    PartyGuestLobbyProfiles roster = {};
    const bool relayGuests = opcode == kOpHello && party.memberCount == 3u && hostLobbyMode_ == LSS_MODE_AI;
    if (relayGuests) {
        for (unsigned i = 0; i < activeGuestCount_; ++i) {
            const auto& peer = guestPeers_[i];
            if (!peer.present || !peer.hasProfile || !peer.profile.hasSelectedHero ||
                !peer.profile.valid || !peer.profile.heroes[peer.profile.selectedHeroIndex].valid) continue;
            if (!FillCompactPeerSlotFromLobbyProfile(static_cast<uint8_t>(2u + i), peer.uidLo, peer.uidHi,
                                                      peer.profile, &roster.slots[roster.count])) {
                lastRefusal_ = "guest_lobby_profile_invalid";
                return;
            }
            roster.editing[roster.count++] = peer.editing;
        }
    }
    if (++localProfileUpdate_ == 0u) ++localProfileUpdate_;
    const uint32_t wireInviteLobbyId =
        (opcode == kOpHello && !invitePaused_ && !inviteStartRotated_) ? hostShareableInviteLobbyId_ : 0u;
    uint8_t pkt[kMaxWirePacketBytes] = {};
    const size_t pktLen = EncodeHelloWithProfilePacket(
        opcode, payload, &localProfile_, party.partyUidLo, party.partyUidHi,
        senderLo, senderHi, pkt, sizeof(pkt), hostSlots, relayGuests ? &roster : nullptr,
        localProfileUpdate_, 0u, wireInviteLobbyId);
    if (pktLen == 0u) {
        lastRefusal_ = "lobby_profile_encode_failed";
        return;
    }
    if (opcode == kOpHello && ports.sendBroadcast) {
        helloLastTxMs_ = nowMs;
        (void)ports.sendBroadcast(ports.context, pkt, pktLen, party.partyUidLo, party.partyUidHi);
    } else if (opcode == kOpHelloAck && ports.sendToHost) {
        (void)ports.sendToHost(ports.context, pkt, pktLen, party.partyUidLo, party.partyUidHi);
    }
}

void OpenPartySyncState::TickHello(const lss::dow2::NativeLastStandPartySnapshot& party,
                                   uint32_t nowMs, const WireTransportPorts& ports) {
    const bool multiHumanParty = party.serviceValid && party.hasParty &&
        (party.memberCount == 2u || party.memberCount == 3u) &&
        (party.partyUidLo != 0u || party.partyUidHi != 0u);
    if (!multiHumanParty) {
        if (helloActive_) ResetHelloState();
        return;
    }
    if (party.localIsHost) {
        const bool needInit = !helloActive_ || !helloIsHost_ ||
            helloPartyUidLo_ != party.partyUidLo || helloPartyUidHi_ != party.partyUidHi;
        if (needInit) {
            ResetHelloState();
            helloActive_ = true;
            helloIsHost_ = true;
            helloPartyUidLo_ = party.partyUidLo;
            helloPartyUidHi_ = party.partyUidHi;
            helloStartMs_ = nowMs;
            helloLastTxMs_ = nowMs;
            (void)ReconcileGuestPeers(party, nowMs);
            if (hostStatus_ != HostSyncStatus::WaitingAck && hostStatus_ != HostSyncStatus::Acked) {
                SendHelloPacket(party, kOpHello, nowMs, ports);
            }
            return;
        }
        const bool peersChanged = ReconcileGuestPeers(party, nowMs);
        if (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) return;
        bool anyChecking = false;
        bool timeoutUpdated = false;
        for (unsigned g = 0u; g < activeGuestCount_ && g < kMaxSyncedGuests; ++g) {
            GuestPeerState& peer = guestPeers_[g];
            if (!peer.present || peer.helloAcked ||
                peer.compat != lss::GuestModCompatStatus::Checking) {
                continue;
            }
            anyChecking = true;
            if (nowMs - guestFirstSeenMs_[g] >= kHelloMissingModTimeoutMs) {
                peer.compat = lss::GuestModCompatStatus::MissingMod;
                timeoutUpdated = true;
            }
        }
        if (timeoutUpdated) SyncAggregateFromGuestPeers();
        if (anyChecking || peersChanged) {
            if (peersChanged || helloDirty_ || helloLastTxMs_ == 0u ||
                nowMs - helloLastTxMs_ >= kHelloRetransmitMs) {
                if (!peersChanged && !helloDirty_ && helloLastTxMs_ != 0u) ++helloRetransmitCount_;
                helloDirty_ = false;
                SendHelloPacket(party, kOpHello, nowMs, ports);
            }
            return;
        }
        if (helloDirty_ || helloLastTxMs_ == 0u || nowMs - helloLastTxMs_ >= kHelloHeartbeatIntervalMs) {
            helloDirty_ = false;
            SendHelloPacket(party, kOpHello, nowMs, ports);
        }
        return;
    }

    const unsigned peerLo = party.members[0].uidLo;
    const unsigned peerHi = party.members[0].uidHi;
    for (unsigned i = 0; i < remoteGuestRoster_.count; ++i) {
        const auto& slot = remoteGuestRoster_.slots[i];
        if (!MatchesRemotePartyMember(party, peerLo, peerHi, slot.uidLo, slot.uidHi)) {
            remoteGuestRoster_ = {};
            break;
        }
    }
    if (!helloActive_ || helloIsHost_ ||
        helloPartyUidLo_ != party.partyUidLo || helloPartyUidHi_ != party.partyUidHi ||
        (IsValidAccountUid(peerLo, peerHi) && IsValidAccountUid(helloPeerUidLo_, helloPeerUidHi_) &&
         (peerLo != helloPeerUidLo_ || peerHi != helloPeerUidHi_))) {
        ResetHelloState();
        helloActive_ = true;
        helloIsHost_ = false;
        helloPartyUidLo_ = party.partyUidLo;
        helloPartyUidHi_ = party.partyUidHi;
        helloPeerUidLo_ = peerLo;
        helloPeerUidHi_ = peerHi;
        helloStartMs_ = nowMs;
        helloLastTxMs_ = nowMs;
        return;
    }
    if (hostHelloReceived_ && guestHelloAckDirty_) {
        guestHelloAckDirty_ = false;
        SendHelloPacket(party, kOpHelloAck, nowMs, ports);
    }
}

bool OpenPartySyncState::HandleHelloPacket(const lss::dow2::NativeLastStandPartySnapshot& party,
                                           uint32_t senderUidLo, uint32_t senderUidHi,
                                           const uint8_t* data, size_t size, uint32_t nowMs,
                                           const WireTransportPorts& ports) {
    WirePacketHeader hdr = {};
    HelloPayload payload = {};
    PeerAiProfileSnapshot remoteProfile = {};
    HostLobbySlotsSnapshot remoteSlots = {};
    PartyGuestLobbyProfiles roster = {};
    uint32_t hostInviteLobbyId = 0u;
    if (!DecodeHelloWithProfilePacket(data, size, &hdr, &payload, &remoteProfile,
                                      &remoteSlots, &roster, &hostInviteLobbyId))
        return false;
    const bool hasProfile = (hdr.flags & (kHelloFlagHasProfileBank | kHelloFlagHasPaint |
                                          kHelloFlagHasSelectedHero)) != 0u;
    if (hdr.opcode == kOpHello) {
        if (party.localIsHost || (party.memberCount != 2u && party.memberCount != 3u)) return false;
        unsigned hostLo = 0u, hostHi = 0u;
        ResolvePartyHostUid(party, &hostLo, &hostHi);
        if (IsValidAccountUid(hostLo, hostHi) && IsValidAccountUid(hdr.senderUidLo, hdr.senderUidHi) &&
            (hdr.senderUidLo != hostLo || hdr.senderUidHi != hostHi)) return false;
        if (helloPartyUidLo_ == party.partyUidLo && helloPartyUidHi_ == party.partyUidHi &&
            helloPeerUidLo_ == hostLo && helloPeerUidHi_ == hostHi && lastHostUpdate_ &&
            hdr.generation && static_cast<int32_t>(hdr.generation - lastHostUpdate_) < 0) return false;
        for (unsigned i = 0; i < roster.count; ++i) {
            const auto& slot = roster.slots[i];
            if (!MatchesRemotePartyMember(party, hostLo, hostHi, slot.uidLo, slot.uidHi)) return false;
        }
        ResolveLocalPartyMemberUid(party, &lobbyLocalUidLo_, &lobbyLocalUidHi_);
        remoteGuestRoster_ = roster;
        lastHostUpdate_ = hdr.generation;
        lobbyFreezeGeneration_ = hdr.freezeGeneration;
        helloActive_ = true;
        helloIsHost_ = false;
        helloPartyUidLo_ = party.partyUidLo;
        helloPartyUidHi_ = party.partyUidHi;
        helloPeerUidLo_ = party.members[0].uidLo;
        helloPeerUidHi_ = party.members[0].uidHi;
        hostHelloReceived_ = true;
        hostHelloGlobalMode_ = payload.globalMode;
        hostHelloCompat_ = ComparePeerHelloCompat(payload, localProductId_);
        remoteHostInviteLobbyId_ =
            (hostHelloCompat_ == lss::GuestModCompatStatus::Compatible) ? hostInviteLobbyId : 0u;
        remoteHostEditing_ = (payload.peerEditing != 0u);
        remoteHostProfile_ = remoteProfile;
        hasRemoteHostProfile_ = hasProfile;
        if ((hdr.flags & kHelloFlagHasHostSlots) != 0u && payload.globalMode == LSS_MODE_AI) {
            remoteHostSlots_ = remoteSlots;
            hasRemoteHostSlots_ = true;
        } else {
            remoteHostSlots_ = {};
            hasRemoteHostSlots_ = false;
        }
        guestHelloAckDirty_ = false;
        SendHelloPacket(party, kOpHelloAck, nowMs, ports);
        return true;
    }
    if (hdr.opcode == kOpHelloAck) {
        if (!party.localIsHost || (party.memberCount != 2u && party.memberCount != 3u)) return false;
        if (!helloActive_ || !helloIsHost_ ||
            helloPartyUidLo_ != party.partyUidLo || helloPartyUidHi_ != party.partyUidHi) {
            ResetHelloState();
            helloActive_ = true;
            helloIsHost_ = true;
            helloPartyUidLo_ = party.partyUidLo;
            helloPartyUidHi_ = party.partyUidHi;
            helloStartMs_ = nowMs;
            helloLastTxMs_ = nowMs;
        }
        (void)ReconcileGuestPeers(party, nowMs);
        const int idx = FindGuestPeerIndexForSender(
            party, hdr.senderUidLo, hdr.senderUidHi, senderUidLo, senderUidHi);
        if (idx < 0 || idx >= static_cast<int>(kMaxSyncedGuests)) return false;
        GuestPeerState& peer = guestPeers_[idx];
        if (peer.profileUpdate && hdr.generation &&
            static_cast<int32_t>(hdr.generation - peer.profileUpdate) < 0) return false;
        peer.profileUpdate = hdr.generation;
        if (activeGuestCount_ == 2u && (peer.hasProfile != hasProfile ||
            peer.editing != (payload.peerEditing != 0u) || !PeerAiProfilesEqual(peer.profile, remoteProfile)))
            helloDirty_ = true;
        peer.helloAcked = true;
        peer.compat = ComparePeerHelloCompat(payload, localProductId_);
        peer.editing = (payload.peerEditing != 0u);
        peer.profile = remoteProfile;
        peer.hasProfile = hasProfile;
        SyncAggregateFromGuestPeers();
        return true;
    }
    return false;
}

void OpenPartySyncState::ClearHostSync() {
    hostPaletteRosterBytes_ = 0u;
    hostStatus_ = HostSyncStatus::Idle;
    hostPartyUidLo_ = 0u;
    hostPartyUidHi_ = 0u;
    hostPayload_ = {};
    hostUseV3_ = false;
    hostV3Payload_ = {};
    std::memset(hostPacket_, 0, sizeof(hostPacket_));
    hostPacketLen_ = 0u;
    syncStartMs_ = 0u;
    lastTxMs_ = 0u;
    retransmitCount_ = 0u;
    ackedGuestUidLo_ = 0u;
    ackedGuestUidHi_ = 0u;
    hostHumanUidLo_ = 0u;
    hostHumanUidHi_ = 0u;
    hostExpectedGuestUidLo_ = 0u;
    hostExpectedGuestUidHi_ = 0u;
    hostExpectedGuestCount_ = 0u;
    std::memset(hostExpectedGuestUidLos_, 0, sizeof(hostExpectedGuestUidLos_));
    std::memset(hostExpectedGuestUidHis_, 0, sizeof(hostExpectedGuestUidHis_));
    std::memset(hostGuestAcked_, 0, sizeof(hostGuestAcked_));
    guestPeers_[0].syncAcked = false;
    guestPeers_[1].syncAcked = false;
}

void OpenPartySyncState::ClearGuestSession() {
    guestActive_ = false;
    guestUseV3_ = false;
    guestLocalSlotIndex_ = 0u;
    guestPartyUidLo_ = 0u;
    guestPartyUidHi_ = 0u;
    guestHostUidLo_ = 0u;
    guestHostUidHi_ = 0u;
    guestHumanUidLo_ = 0u;
    guestHumanUidHi_ = 0u;
    guestPayload_ = {};
    guestV3Payload_ = {};
}

bool OpenPartySyncState::ValidatePartyForHostSync(
    const lss::dow2::NativeLastStandPartySnapshot& party) const {
    return party.serviceValid && party.hasParty && party.localIsHost &&
        (party.memberCount == 2u || party.memberCount == 3u) &&
        (party.partyUidLo != 0u || party.partyUidHi != 0u);
}

bool OpenPartySyncState::MatchesActiveHostParty(
    const lss::dow2::NativeLastStandPartySnapshot& party) const {
    if (!ValidatePartyForHostSync(party) ||
        party.partyUidLo != hostPartyUidLo_ || party.partyUidHi != hostPartyUidHi_) {
        return false;
    }
    if (hostExpectedGuestCount_ == 0u) return party.memberCount == 2u;
    if (party.memberCount != 1u + hostExpectedGuestCount_) return false;
    uint32_t currentLos[kMaxSyncedGuests] = {};
    uint32_t currentHis[kMaxSyncedGuests] = {};
    unsigned currentCount = 0u;
    CollectPartyGuestUids(party, currentLos, currentHis, &currentCount);
    if (currentCount != hostExpectedGuestCount_) return false;
    for (unsigned g = 0u; g < hostExpectedGuestCount_; ++g) {
        bool found = false;
        for (unsigned k = 0u; k < currentCount; ++k) {
            if (currentLos[k] == hostExpectedGuestUidLos_[g] &&
                currentHis[k] == hostExpectedGuestUidHis_[g]) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}

bool OpenPartySyncState::MatchesActiveGuestParty(
    const lss::dow2::NativeLastStandPartySnapshot& party) const {
    return party.serviceValid && party.hasParty && !party.localIsHost &&
        party.partyUidLo == guestPartyUidLo_ && party.partyUidHi == guestPartyUidHi_ &&
        (guestUseV3_ ? CompareFrozenMembers(party, guestV3Payload_) != FrozenPartyMembers::Changed
                     : party.memberCount == 2u);
}

bool OpenPartySyncState::ConsumePendingHostSteamLobbyRotation(
    const lss::dow2::NativeLastStandPartySnapshot& party) {
    if (!hostSteamLobbyDirty_) return false;
    if (party.serviceValid && party.hasParty &&
        party.partyUidLo == hostDirtyPartyUidLo_ &&
        party.partyUidHi == hostDirtyPartyUidHi_) {
        return false;
    }
    hostSteamLobbyDirty_ = false;
    hostDirtyPartyUidLo_ = 0u;
    hostDirtyPartyUidHi_ = 0u;
    return true;
}

void OpenPartySyncState::ClearInvitePauseState() {
    invitePaused_ = false;
    invitePausedPartyLo_ = 0u;
    invitePausedPartyHi_ = 0u;
    invitePausedOriginalLo32_ = 0u;
}

void OpenPartySyncState::ClearInviteStartRotatedState() {
    inviteStartRotated_ = false;
    inviteStartRotatedPartyLo_ = 0u;
    inviteStartRotatedPartyHi_ = 0u;
}

bool OpenPartySyncState::BeginHostSync(const lss::dow2::NativeLastStandPartySnapshot& party,
                                       const SyncSnapshotPayload& payload,
                                       uint32_t nowMs,
                                       const WireTransportPorts& ports) {
    if (guestActive_ && ports.restoreGuestMatchUid) ports.restoreGuestMatchUid(ports.context, false);
    ClearGuestSession();
    if (!ValidatePartyForHostSync(party) || party.memberCount != 2u) {
        lastRefusal_ = "host_party_invalid";
        return false;
    }
    if (!ports.sendBroadcast) {
        lastRefusal_ = "transport_unavailable";
        return false;
    }
    unsigned hostUidLo = 0u, hostUidHi = 0u;
    ResolvePartyHostUid(party, &hostUidLo, &hostUidHi);
    uint8_t packet[kMaxWirePacketBytes] = {};
    const size_t packetLen = EncodeSnapshotPacket(
        payload, party.partyUidLo, party.partyUidHi,
        hostUidLo, hostUidHi,
        packet, sizeof(packet));
    if (packetLen == 0u) {
        lastRefusal_ = "snapshot_encode_failed";
        return false;
    }
    ClearHostSync();
    hostStatus_ = HostSyncStatus::WaitingAck;
    hostUseV3_ = false;
    hostPartyUidLo_ = party.partyUidLo;
    hostPartyUidHi_ = party.partyUidHi;
    hostHumanUidLo_ = hostUidLo;
    hostHumanUidHi_ = hostUidHi;
    (void)FindRemotePartyMemberUid(
        party, hostHumanUidLo_, hostHumanUidHi_,
        &hostExpectedGuestUidLo_, &hostExpectedGuestUidHi_);
    hostExpectedGuestCount_ = 1u;
    hostExpectedGuestUidLos_[0] = hostExpectedGuestUidLo_;
    hostExpectedGuestUidHis_[0] = hostExpectedGuestUidHi_;
    hostPayload_ = payload;
    std::memcpy(hostPacket_, packet, packetLen);
    hostPacketLen_ = packetLen;
    syncStartMs_ = nowMs;
    lastTxMs_ = nowMs;
    if (!ports.sendBroadcast(ports.context, hostPacket_, hostPacketLen_,
                             hostPartyUidLo_, hostPartyUidHi_)) {
        ClearHostSync();
        lastRefusal_ = "broadcast_send_failed";
        return false;
    }
    lastRefusal_ = "none";
    return true;
}

bool OpenPartySyncState::BeginHostSyncV3(const lss::dow2::NativeLastStandPartySnapshot& party,
                                         const SyncSnapshotV3Payload& payload,
                                         uint32_t nowMs,
                                         const WireTransportPorts& ports) {
    if (guestActive_ && ports.restoreGuestMatchUid) ports.restoreGuestMatchUid(ports.context, false);
    ClearGuestSession();
    if (!ValidatePartyForHostSync(party) || payload.guestCount == 0u ||
        party.memberCount != 1u + payload.guestCount) {
        lastRefusal_ = "host_party_invalid";
        return false;
    }
    if (!ports.sendBroadcast) {
        lastRefusal_ = "transport_unavailable";
        return false;
    }
    unsigned hostUidLo = 0u, hostUidHi = 0u;
    ResolvePartyHostUid(party, &hostUidLo, &hostUidHi);
    if (payload.hostSlot.uidLo != hostUidLo || payload.hostSlot.uidHi != hostUidHi) {
        lastRefusal_ = "snapshot_v3_host_uid_mismatch";
        return false;
    }
    uint32_t expectedLos[kMaxSyncedGuests] = {};
    uint32_t expectedHis[kMaxSyncedGuests] = {};
    unsigned expectedCount = 0u;
    CollectPartyGuestUids(party, expectedLos, expectedHis, &expectedCount);
    if (expectedCount != payload.guestCount) {
        lastRefusal_ = "host_party_invalid";
        return false;
    }
    for (unsigned g = 0u; g < payload.guestCount; ++g) {
        bool found = false;
        for (unsigned k = 0u; k < expectedCount; ++k) {
            if (payload.guestSlots[g].uidLo == expectedLos[k] &&
                payload.guestSlots[g].uidHi == expectedHis[k]) {
                found = true;
                break;
            }
        }
        if (!found) {
            lastRefusal_ = "snapshot_v3_uid_mismatch";
            return false;
        }
    }
    uint8_t packet[kMaxCompactPacketBytes] = {};
    size_t packetLen = EncodeSnapshotV3Packet(
        payload, party.partyUidLo, party.partyUidHi,
        hostUidLo, hostUidHi,
        packet, sizeof(packet));
    uint8_t rosterPacket[kMaxWirePacketBytes];
    size_t rosterBytes = 0u;
    if (!packetLen && ValidateSnapshotV3Payload(payload) &&
        (payload.hostSlot.palette.present || payload.guestSlots[0].palette.present || payload.guestSlots[1].palette.present)) {
        // Keep the Start frame bounded. Every retry sends the same frozen selections
        // first, and guests acknowledge only after matching both frames.
        if (++localProfileUpdate_ == 0u) ++localProfileUpdate_;
        const auto hostProfile = SelectedLobbyProfile(payload.hostSlot);
        const auto hello = LocalHelloFields(localProductId_, LSS_MODE_AI, false);
        PartyGuestLobbyProfiles roster = {};
        roster.count = payload.guestCount;
        for (unsigned g = 0; g < roster.count; ++g) roster.slots[g] = payload.guestSlots[g];
        rosterBytes = EncodeHelloWithProfilePacket(kOpHello, hello, &hostProfile,
            party.partyUidLo, party.partyUidHi, hostUidLo, hostUidHi, rosterPacket, sizeof(rosterPacket),
            localHostSlots_.valid ? &localHostSlots_ : nullptr, &roster, localProfileUpdate_, payload.session.freeze_generation);
        if (rosterBytes) packetLen = EncodeSnapshotV3Packet(payload, party.partyUidLo, party.partyUidHi,
            hostUidLo, hostUidHi, packet, sizeof(packet), localProfileUpdate_);
    }
    if (packetLen == 0u) {
        lastRefusal_ = "snapshot_encode_failed";
        return false;
    }
    ClearHostSync();
    hostStatus_ = HostSyncStatus::WaitingAck;
    hostUseV3_ = true;
    if (rosterBytes) std::memcpy(hostPaletteRosterPacket_, rosterPacket, rosterBytes);
    hostPaletteRosterBytes_ = rosterBytes;
    hostV3Payload_ = payload;
    hostPayload_.session = payload.session;
    hostPayload_.origAiSlot = payload.origAiSlot;
    hostPartyUidLo_ = party.partyUidLo;
    hostPartyUidHi_ = party.partyUidHi;
    hostHumanUidLo_ = hostUidLo;
    hostHumanUidHi_ = hostUidHi;
    hostExpectedGuestCount_ = payload.guestCount;
    for (unsigned g = 0u; g < payload.guestCount; ++g) {
        hostExpectedGuestUidLos_[g] = payload.guestSlots[g].uidLo;
        hostExpectedGuestUidHis_[g] = payload.guestSlots[g].uidHi;
    }
    hostExpectedGuestUidLo_ = hostExpectedGuestUidLos_[0];
    hostExpectedGuestUidHi_ = hostExpectedGuestUidHis_[0];
    std::memcpy(hostPacket_, packet, packetLen);
    hostPacketLen_ = packetLen;
    syncStartMs_ = nowMs;
    lastTxMs_ = nowMs;
    if (!BroadcastFrozenPackets(ports)) {
        ClearHostSync();
        lastRefusal_ = "broadcast_send_failed";
        return false;
    }
    lastRefusal_ = "none";
    return true;
}

void OpenPartySyncState::CancelHostSync(const lss::dow2::NativeLastStandPartySnapshot& party,
                                        const WireTransportPorts& ports) {
    if (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) {
        const bool sameParty = !party.hasParty ||
            (party.partyUidLo == hostPartyUidLo_ && party.partyUidHi == hostPartyUidHi_);
        if (ports.sendBroadcast && sameParty) {
            uint8_t cancelPkt[kSyncHeaderBytes] = {};
            const size_t len = EncodeControlPacket(
                kOpSyncCancel, hostPayload_.origAiSlot,
                hostPartyUidLo_, hostPartyUidHi_, hostHumanUidLo_, hostHumanUidHi_,
                hostPayload_.session.generation, hostPayload_.session.freeze_generation,
                cancelPkt, sizeof(cancelPkt));
            if (len > 0u) ports.sendBroadcast(ports.context, cancelPkt, len, hostPartyUidLo_, hostPartyUidHi_);
        }
    }
    ClearHostSync();
    hostStatus_ = HostSyncStatus::Cancelled;
    lastRefusal_ = "host_cancelled";
}

bool OpenPartySyncState::BroadcastFrozenPackets(const WireTransportPorts& ports) const {
    if (hostPaletteRosterBytes_ && !ports.sendBroadcast(ports.context, hostPaletteRosterPacket_, hostPaletteRosterBytes_,
                                                         hostPartyUidLo_, hostPartyUidHi_)) return false;
    return ports.sendBroadcast(ports.context, hostPacket_, hostPacketLen_, hostPartyUidLo_, hostPartyUidHi_);
}

bool OpenPartySyncState::RestoreLobbyPalettes(uint32_t update, const WirePacketHeader& header,
                                             SyncSnapshotV3Payload* payload) const {
    if (!hostHelloReceived_ || lastHostUpdate_ != update || lobbyFreezeGeneration_ != header.freezeGeneration ||
        header.partyUidLo != helloPartyUidLo_ || header.partyUidHi != helloPartyUidHi_ ||
        header.senderUidLo != helloPeerUidLo_ || header.senderUidHi != helloPeerUidHi_ ||
        payload->hostSlot.uidLo != helloPeerUidLo_ || payload->hostSlot.uidHi != helloPeerUidHi_ ||
        remoteGuestRoster_.count != payload->guestCount) return false;
    auto restore = [](CompactPeerSlot& slot, const PeerAiProfileSnapshot& published) {
        auto frozen = SelectedLobbyProfile(slot);
        frozen.paint.palette = published.paint.palette;
        if (!PeerAiProfilesEqual(frozen, published)) return false;
        slot.palette = published.paint.palette;
        return true;
    };
    if (!restore(payload->hostSlot, remoteHostProfile_)) return false;
    for (unsigned g = 0; g < payload->guestCount; ++g) {
        auto& slot = payload->guestSlots[g];
        const auto& published = remoteGuestRoster_.slots[g];
        if (slot.uidLo != published.uidLo || slot.uidHi != published.uidHi || slot.worldSlot != published.worldSlot ||
            !restore(slot, SelectedLobbyProfile(published))) return false;
    }
    return true;
}

void OpenPartySyncState::Tick(const lss::dow2::NativeLastStandPartySnapshot& party,
                              uint32_t nowMs,
                              const WireTransportPorts& ports) {
    TickHello(party, nowMs, ports);
    if (lastGuestCountdown_.generation && party.serviceValid && (!party.hasParty || party.localIsHost ||
        party.partyUidLo != lastGuestCountdown_.partyUidLo || party.partyUidHi != lastGuestCountdown_.partyUidHi))
        lastGuestCountdown_ = {};
    if (guestActive_ && !MatchesActiveGuestParty(party)) {
        const bool partyGone = !party.serviceValid || !party.hasParty ||
            party.partyUidLo != guestPartyUidLo_ || party.partyUidHi != guestPartyUidHi_;
        ClearGuestSession();
        if (ports.restoreGuestMatchUid) ports.restoreGuestMatchUid(ports.context, partyGone);
        lastRefusal_ = "guest_party_changed";
    }
    if (ConsumePendingHostSteamLobbyRotation(party) && ports.rotateHostSteamLobby) {
        ports.rotateHostSteamLobby(ports.context);
    }
    if (inviteLinkShared_ &&
        (!party.serviceValid || !party.hasParty || !party.localIsHost ||
         party.partyUidLo != inviteLinkSharedPartyUidLo_ ||
         party.partyUidHi != inviteLinkSharedPartyUidHi_)) {
        inviteLinkShared_ = false;
        inviteLinkSharedPartyUidLo_ = 0u;
        inviteLinkSharedPartyUidHi_ = 0u;
    }
    if (invitePaused_ &&
        (!party.serviceValid || !party.hasParty || !party.localIsHost ||
         party.partyUidLo != invitePausedPartyLo_ ||
         party.partyUidHi != invitePausedPartyHi_)) {
        ClearInvitePauseState();
    }
    if (inviteStartRotated_ &&
        (!party.serviceValid || !party.hasParty || !party.localIsHost ||
         party.partyUidLo != inviteStartRotatedPartyLo_ ||
         party.partyUidHi != inviteStartRotatedPartyHi_)) {
        ClearInviteStartRotatedState();
    }
    if (hostStatus_ != HostSyncStatus::WaitingAck && hostStatus_ != HostSyncStatus::Acked) return;
    if (!MatchesActiveHostParty(party)) {
        CancelHostSync(party, ports);
        lastRefusal_ = "host_party_changed";
        return;
    }
    if (hostStatus_ == HostSyncStatus::WaitingAck) {
        if (nowMs - syncStartMs_ >= kAckTimeoutMs) {
            CancelHostSync(party, ports);
            hostStatus_ = HostSyncStatus::TimedOut;
            lastRefusal_ = "guest_ack_timeout";
            return;
        }
        if (nowMs - lastTxMs_ >= kRetransmitIntervalMs && ports.sendBroadcast && hostPacketLen_ > 0u) {
            lastTxMs_ = nowMs;
            ++retransmitCount_;
            (void)BroadcastFrozenPackets(ports);
        }
    }
}

void OpenPartySyncState::NotifyHostMatchStopped(const lss::dow2::NativeLastStandPartySnapshot& party,
                                                const WireTransportPorts& ports) {
    if (ConsumePendingHostSteamLobbyRotation(party) && ports.rotateHostSteamLobby) {
        ports.rotateHostSteamLobby(ports.context);
    }
    if (guestActive_ &&
        (!party.serviceValid || !party.hasParty ||
         party.partyUidLo != guestPartyUidLo_ || party.partyUidHi != guestPartyUidHi_)) {
        ClearGuestSession();
        if (ports.restoreGuestMatchUid) ports.restoreGuestMatchUid(ports.context, true);
        lastRefusal_ = "guest_party_stopped";
    }
}

bool OpenPartySyncState::MarkInviteLinkSharedForActiveParty(
    const lss::dow2::NativeLastStandPartySnapshot& party) {
    if (!party.serviceValid || !party.hasParty || !party.localIsHost ||
        (party.partyUidLo == 0u && party.partyUidHi == 0u)) {
        return false;
    }
    inviteLinkShared_ = true;
    inviteLinkSharedPartyUidLo_ = party.partyUidLo;
    inviteLinkSharedPartyUidHi_ = party.partyUidHi;
    return true;
}

bool OpenPartySyncState::IsInviteLinkSharedForParty(
    const lss::dow2::NativeLastStandPartySnapshot& party) const {
    return inviteLinkShared_ &&
           party.serviceValid &&
           party.hasParty &&
           party.localIsHost &&
           party.partyUidLo == inviteLinkSharedPartyUidLo_ &&
           party.partyUidHi == inviteLinkSharedPartyUidHi_;
}

bool OpenPartySyncState::ShouldRotateSharedInviteLobby(
    const lss::dow2::NativeLastStandPartySnapshot& party,
    bool is_ai_mode,
    bool is_solo_mode,
    bool is_vanilla_or_fs_mode,
    int member_count,
    int open_slot_count,
    bool local_start_requested,
    unsigned* armedUidLoOut,
    unsigned* armedUidHiOut) {
    if (armedUidLoOut) *armedUidLoOut = 0u;
    if (armedUidHiOut) *armedUidHiOut = 0u;
    const HostInviteSyncAction action = EvaluateHostInviteSyncAction(
        party, 0u, is_ai_mode, is_solo_mode, is_vanilla_or_fs_mode,
        member_count, open_slot_count, local_start_requested);
    if (action != HostInviteSyncAction::kRotatePermanent) {
        return false;
    }
    if (armedUidLoOut) *armedUidLoOut = party.partyUidLo;
    if (armedUidHiOut) *armedUidHiOut = party.partyUidHi;
    return true;
}

void OpenPartySyncState::ClearInviteLinkSharedIfMatches(unsigned partyUidLo, unsigned partyUidHi) {
    if (inviteLinkShared_ &&
        inviteLinkSharedPartyUidLo_ == partyUidLo &&
        inviteLinkSharedPartyUidHi_ == partyUidHi) {
        inviteLinkShared_ = false;
        inviteLinkSharedPartyUidLo_ = 0u;
        inviteLinkSharedPartyUidHi_ = 0u;
    }
}

bool OpenPartySyncState::EvaluateAndRotateSharedInviteLobby(
    const lss::dow2::NativeLastStandPartySnapshot& party,
    bool is_ai_mode,
    bool is_solo_mode,
    bool is_vanilla_or_fs_mode,
    int member_count,
    int open_slot_count,
    bool local_start_requested,
    const WireTransportPorts& ports) {
    if (!ShouldRotateSharedInviteLobby(party, is_ai_mode, is_solo_mode, is_vanilla_or_fs_mode,
                                       member_count, open_slot_count, local_start_requested)) {
        return false;
    }
    if (!ports.rotateHostSteamLobby) {
        return false;
    }
    ports.rotateHostSteamLobby(ports.context);
    CommitHostInviteSyncAction(party, HostInviteSyncAction::kRotatePermanent, 0u);
    return true;
}

HostInviteSyncAction OpenPartySyncState::EvaluateHostInviteSyncAction(
    const lss::dow2::NativeLastStandPartySnapshot& party,
    uint32_t originalLo32,
    bool is_ai_mode,
    bool is_solo_mode,
    bool is_vanilla_or_fs_mode,
    int member_count,
    int open_slot_count,
    bool local_start_requested) {
    const bool activeHostParty =
        party.serviceValid && party.hasParty && party.localIsHost &&
        (party.partyUidLo != 0u || party.partyUidHi != 0u);
    if (!activeHostParty) {
        ClearInvitePauseState();
        ClearInviteStartRotatedState();
        inviteLinkShared_ = false;
        inviteLinkSharedPartyUidLo_ = 0u;
        inviteLinkSharedPartyUidHi_ = 0u;
        return HostInviteSyncAction::kNone;
    }
    if (inviteLinkShared_ &&
        (party.partyUidLo != inviteLinkSharedPartyUidLo_ ||
         party.partyUidHi != inviteLinkSharedPartyUidHi_)) {
        inviteLinkShared_ = false;
        inviteLinkSharedPartyUidLo_ = 0u;
        inviteLinkSharedPartyUidHi_ = 0u;
    }
    if (invitePaused_ &&
        (party.partyUidLo != invitePausedPartyLo_ ||
         party.partyUidHi != invitePausedPartyHi_)) {
        ClearInvitePauseState();
    }
    if (invitePaused_ && originalLo32 != 0u && originalLo32 != invitePausedOriginalLo32_) {
        ClearInvitePauseState();
    }
    if (inviteStartRotated_ &&
        (party.partyUidLo != inviteStartRotatedPartyLo_ ||
         party.partyUidHi != inviteStartRotatedPartyHi_)) {
        ClearInviteStartRotatedState();
    }

    if (local_start_requested) {
        lss_network::LobbyInviteRotationInput rotInput{};
        rotInput.invite_shared_for_party = inviteLinkShared_;
        rotInput.local_is_host = party.localIsHost;
        rotInput.is_ai_mode = is_ai_mode;
        rotInput.is_solo_mode = is_solo_mode;
        rotInput.is_vanilla_or_fs_mode = is_vanilla_or_fs_mode;
        rotInput.local_start_requested = true;
        rotInput.member_count = member_count;
        rotInput.open_slot_count = open_slot_count;
        if (!inviteStartRotated_ && lss_network::ShouldRotateLobbyInviteId(rotInput)) {
            return HostInviteSyncAction::kRotatePermanent;
        }
        return HostInviteSyncAction::kNone;
    }

    ClearInviteStartRotatedState();

    lss_network::LobbyInvitePauseInput pauseInput{};
    pauseInput.local_is_host = party.localIsHost;
    pauseInput.is_ai_mode = is_ai_mode;
    pauseInput.is_vanilla_or_fs_mode = is_vanilla_or_fs_mode;
    pauseInput.member_count = member_count;
    pauseInput.open_slot_count = open_slot_count;
    const bool wantPause = lss_network::ShouldPauseLobbyInviteId(pauseInput);
    if (wantPause && !invitePaused_ && originalLo32 != 0u) {
        return HostInviteSyncAction::kPauseZero;
    }
    if (!wantPause && invitePaused_ && invitePausedOriginalLo32_ != 0u) {
        return HostInviteSyncAction::kUnpauseRestore;
    }
    return HostInviteSyncAction::kNone;
}

void OpenPartySyncState::CommitHostInviteSyncAction(
    const lss::dow2::NativeLastStandPartySnapshot& party,
    HostInviteSyncAction action,
    uint32_t originalLo32) {
    if (action == HostInviteSyncAction::kPauseZero) {
        if (party.serviceValid && party.hasParty && party.localIsHost &&
            (party.partyUidLo != 0u || party.partyUidHi != 0u) && originalLo32 != 0u) {
            invitePaused_ = true;
            invitePausedPartyLo_ = party.partyUidLo;
            invitePausedPartyHi_ = party.partyUidHi;
            invitePausedOriginalLo32_ = originalLo32;
            helloLastTxMs_ = 0u;
            helloDirty_ = true;
        }
        return;
    }
    if (action == HostInviteSyncAction::kUnpauseRestore) {
        if (invitePaused_ &&
            invitePausedPartyLo_ == party.partyUidLo &&
            invitePausedPartyHi_ == party.partyUidHi) {
            ClearInvitePauseState();
            helloLastTxMs_ = 0u;
            helloDirty_ = true;
        }
        return;
    }
    if (action == HostInviteSyncAction::kRotatePermanent) {
        if (invitePaused_ &&
            invitePausedPartyLo_ == party.partyUidLo &&
            invitePausedPartyHi_ == party.partyUidHi) {
            ClearInvitePauseState();
        }
        ClearInviteLinkSharedIfMatches(party.partyUidLo, party.partyUidHi);
        if (party.serviceValid && party.hasParty && party.localIsHost &&
            (party.partyUidLo != 0u || party.partyUidHi != 0u)) {
            inviteStartRotated_ = true;
            inviteStartRotatedPartyLo_ = party.partyUidLo;
            inviteStartRotatedPartyHi_ = party.partyUidHi;
        }
        helloLastTxMs_ = 0u;
        helloDirty_ = true;
    }
}

bool OpenPartySyncState::ExecuteHostInviteSync(
    const lss::dow2::NativeLastStandPartySnapshot& party,
    uint32_t originalLo32,
    bool is_ai_mode,
    bool is_solo_mode,
    bool is_vanilla_or_fs_mode,
    int member_count,
    int open_slot_count,
    bool local_start_requested,
    const HostInviteSyncPorts& ports) {
    const HostInviteSyncAction action = EvaluateHostInviteSyncAction(
        party, originalLo32, is_ai_mode, is_solo_mode, is_vanilla_or_fs_mode,
        member_count, open_slot_count, local_start_requested);
    if (action == HostInviteSyncAction::kNone) {
        return false;
    }
    if (action == HostInviteSyncAction::kPauseZero) {
        if (!ports.setRelicPlatformLobbyId ||
            !ports.setRelicPlatformLobbyId(ports.context, party.partyUidLo, party.partyUidHi, 0u)) {
            return false;
        }
        CommitHostInviteSyncAction(party, action, originalLo32);
        return true;
    }
    if (action == HostInviteSyncAction::kUnpauseRestore) {
        const uint32_t restoreLo32 = invitePausedOriginalLo32_;
        if (!ports.setRelicPlatformLobbyId || restoreLo32 == 0u ||
            !ports.setRelicPlatformLobbyId(ports.context, party.partyUidLo, party.partyUidHi, restoreLo32)) {
            return false;
        }
        CommitHostInviteSyncAction(party, action, restoreLo32);
        return true;
    }
    if (action == HostInviteSyncAction::kRotatePermanent) {
        if (!ports.rotateHostSteamLobby || !ports.rotateHostSteamLobby(ports.context)) {
            return false;
        }
        CommitHostInviteSyncAction(party, action, 0u);
        return true;
    }
    return false;
}

bool OpenPartySyncState::IsInvitePausedForParty(
    const lss::dow2::NativeLastStandPartySnapshot& party) const {
    return invitePaused_ &&
           party.serviceValid &&
           party.hasParty &&
           party.localIsHost &&
           party.partyUidLo == invitePausedPartyLo_ &&
           party.partyUidHi == invitePausedPartyHi_;
}

bool OpenPartySyncState::OnWirePacket(const lss::dow2::NativeLastStandPartySnapshot& party,
                                      unsigned envelopeSenderUidLo, unsigned envelopeSenderUidHi,
                                      const uint8_t* data, size_t size,
                                      uint32_t nowMs,
                                      const WireTransportPorts& ports) {
    (void)nowMs;
    WirePacketHeader hdr = {};
    if (!DecodePacketHeader(data, size, &hdr)) return false;
    if (!party.serviceValid || !party.hasParty ||
        hdr.partyUidLo != party.partyUidLo || hdr.partyUidHi != party.partyUidHi) {
        return false;
    }

    if (hdr.opcode == kOpHello || hdr.opcode == kOpHelloAck) {
        return HandleHelloPacket(party, envelopeSenderUidLo, envelopeSenderUidHi,
                                 data, size, nowMs, ports);
    }

    // A host can retry Start while waiting for acknowledgements. Keep the last
    // generation across Cancel and debrief, so a delayed retry cannot reopen it.
    const bool sameCountdownSource = lastGuestCountdown_.generation &&
        hdr.partyUidLo == lastGuestCountdown_.partyUidLo && hdr.partyUidHi == lastGuestCountdown_.partyUidHi &&
        hdr.senderUidLo == lastGuestCountdown_.senderUidLo && hdr.senderUidHi == lastGuestCountdown_.senderUidHi;
    if (sameCountdownSource && hdr.generation && (hdr.opcode == kOpSyncSnapshot || hdr.opcode == kOpSyncCancel)) {
        const int32_t advance = static_cast<int32_t>(hdr.generation - lastGuestCountdown_.generation);
        if (advance < 0 || (advance == 0 && hdr.opcode == kOpSyncSnapshot && !guestActive_)) {
            lastRefusal_ = "guest_countdown_obsolete";
            return false;
        }
    }

    if (hdr.opcode == kOpSyncSnapshot) {
        if (party.localIsHost || (party.memberCount != 2u && party.memberCount != 3u)) return false;
        if (localEditing_) {
            lastRefusal_ = "guest_editing_active";
            return false;
        }
        unsigned resolvedHostLo = (hdr.senderUidLo != 0u || hdr.senderUidHi != 0u)
            ? hdr.senderUidLo : envelopeSenderUidLo;
        unsigned resolvedHostHi = (hdr.senderUidLo != 0u || hdr.senderUidHi != 0u)
            ? hdr.senderUidHi : envelopeSenderUidHi;
        if (resolvedHostLo == 0u && resolvedHostHi == 0u && party.memberCount >= 1u) {
            resolvedHostLo = party.members[0].uidLo;
            resolvedHostHi = party.members[0].uidHi;
        }
        unsigned guestUidLo = 0u, guestUidHi = 0u;
        if (hdr.version == kSyncVersion) {
            if (party.memberCount != 2u) return false;
            SyncSnapshotPayload payload = {};
            if (!DecodeSnapshotPacket(data, size, &hdr, &payload)) return false;
            if (localProfile_.valid &&
                (!payload.hasGuestBank ||
                 payload.guestBank.configuration_revision != localProfile_.revision)) {
                lastRefusal_ = "guest_profile_revision_mismatch";
                guestHelloAckDirty_ = true;
                return false;
            }
            if (localProfile_.valid && !MatchesLocalGuestSelection(localProfile_, payload.hasHumanHeroes,
                    payload.guestHeroIndex, payload.hasGuestPaint, payload.guestPaint)) {
                lastRefusal_ = "guest_selection_mismatch";
                guestHelloAckDirty_ = true;
                return false;
            }
            if (ports.bindGuestMatchUid &&
                !ports.bindGuestMatchUid(ports.context, party.partyUidLo, party.partyUidHi)) {
                lastRefusal_ = "guest_mi_uid_bind_failed";
                return false;
            }
            (void)ResolveLocalPartyMemberUid(party, &guestUidLo, &guestUidHi);
            if (guestUidLo == 0u && guestUidHi == 0u) {
                (void)FindRemotePartyMemberUid(
                    party, resolvedHostLo, resolvedHostHi, &guestUidLo, &guestUidHi);
            }
            guestActive_ = true;
            guestUseV3_ = false;
            guestLocalSlotIndex_ = 0u;
            guestV3Payload_ = {};
            guestPartyUidLo_ = party.partyUidLo;
            guestPartyUidHi_ = party.partyUidHi;
            guestHostUidLo_ = resolvedHostLo;
            guestHostUidHi_ = resolvedHostHi;
            guestHumanUidLo_ = guestUidLo;
            guestHumanUidHi_ = guestUidHi;
            guestPayload_ = payload;
        } else if (hdr.version == kSyncVersionV3) {
            SyncSnapshotV3Payload v3 = {};
            uint32_t paletteUpdate = 0u;
            if (!DecodeSnapshotV3Packet(data, size, &hdr, &v3, &paletteUpdate)) return false;
            if (paletteUpdate && !RestoreLobbyPalettes(paletteUpdate, hdr, &v3)) {
                lastRefusal_ = "frozen_human_palette_roster_missing";
                return false;
            }
            const auto members = CompareFrozenMembers(party, v3);
            if (members != FrozenPartyMembers::Confirmed) {
                lastRefusal_ = members == FrozenPartyMembers::Changed ? "guest_party_changed" : "guest_party_incomplete";
                return false;
            }
            if (!ResolveLocalPartyMemberUid(party, &guestUidLo, &guestUidHi)) {
                lastRefusal_ = "guest_local_uid_unavailable";
                return false;
            }
            int myGuestIdx = -1;
            for (unsigned g = 0u; g < v3.guestCount; ++g) {
                if (v3.guestSlots[g].uidLo == guestUidLo &&
                    v3.guestSlots[g].uidHi == guestUidHi) {
                    myGuestIdx = static_cast<int>(g);
                    break;
                }
            }
            if (myGuestIdx < 0) {
                lastRefusal_ = "guest_uid_not_in_snapshot";
                return false;
            }
            if (localProfile_.valid &&
                v3.guestSlots[myGuestIdx].revision != localProfile_.revision) {
                lastRefusal_ = "guest_profile_revision_mismatch";
                guestHelloAckDirty_ = true;
                return false;
            }
            const auto& ownSlot = v3.guestSlots[myGuestIdx];
            lss::LocalHostPaint ownPaint = {};
            const bool hasOwnPaint = MakePaintFromCompactSlot(ownSlot, &ownPaint);
            if (localProfile_.valid && !MatchesLocalGuestSelection(localProfile_, true, ownSlot.heroIndex,
                                                                   hasOwnPaint, ownPaint)) {
                lastRefusal_ = "guest_selection_mismatch";
                guestHelloAckDirty_ = true;
                return false;
            }
            if (ports.bindGuestMatchUid &&
                !ports.bindGuestMatchUid(ports.context, party.partyUidLo, party.partyUidHi)) {
                lastRefusal_ = "guest_mi_uid_bind_failed";
                return false;
            }
            SyncSnapshotPayload compatMirror = {};
            compatMirror.session = v3.session;
            compatMirror.origAiSlot = v3.origAiSlot;
            compatMirror.hasCustomPaint = v3.hasCustomPaint;
            compatMirror.customPaint = v3.customPaint;
            compatMirror.hasRandomPaint = v3.hasRandomPaint;
            if (v3.hasRandomPaint) {
                std::memcpy(compatMirror.randomPaints, v3.randomPaints,
                            sizeof(compatMirror.randomPaints));
            }
            compatMirror.hasHumanHeroes = true;
            compatMirror.hostHeroIndex = v3.hostSlot.heroIndex;
            compatMirror.guestHeroIndex = v3.guestSlots[0].heroIndex;
            compatMirror.hasHostBank = BuildFrozenBankFromCompactSlot(
                v3.session, v3.hostSlot, &compatMirror.hostBank);
            compatMirror.hasHostPaint = MakePaintFromCompactSlot(
                v3.hostSlot, &compatMirror.hostPaint);
            compatMirror.hasGuestBank = BuildFrozenBankFromCompactSlot(
                v3.session, v3.guestSlots[0], &compatMirror.guestBank);
            compatMirror.hasGuestPaint = MakePaintFromCompactSlot(
                v3.guestSlots[0], &compatMirror.guestPaint);
            guestActive_ = true;
            guestUseV3_ = true;
            guestLocalSlotIndex_ = static_cast<unsigned>(myGuestIdx);
            guestV3Payload_ = v3;
            guestPayload_ = compatMirror;
            guestPartyUidLo_ = party.partyUidLo;
            guestPartyUidHi_ = party.partyUidHi;
            guestHostUidLo_ = IsValidAccountUid(v3.hostSlot.uidLo, v3.hostSlot.uidHi)
                ? v3.hostSlot.uidLo : resolvedHostLo;
            guestHostUidHi_ = IsValidAccountUid(v3.hostSlot.uidLo, v3.hostSlot.uidHi)
                ? v3.hostSlot.uidHi : resolvedHostHi;
            guestHumanUidLo_ = v3.guestSlots[0].uidLo;
            guestHumanUidHi_ = v3.guestSlots[0].uidHi;
        } else {
            return false;
        }
        lastGuestCountdown_ = hdr;
        lastRefusal_ = "none";
        if (ports.sendToHost) {
            uint8_t ack[kSyncHeaderBytes] = {};
            const size_t ackLen = EncodeControlPacket(
                kOpSyncAck, guestPayload_.origAiSlot,
                party.partyUidLo, party.partyUidHi,
                guestUidLo, guestUidHi,
                guestPayload_.session.generation, guestPayload_.session.freeze_generation,
                ack, sizeof(ack));
            if (ackLen > 0u) {
                (void)ports.sendToHost(ports.context, ack, ackLen,
                                       party.partyUidLo, party.partyUidHi);
            }
        }
        return true;
    }

    if (hdr.opcode == kOpSyncAck) {
        if (!party.localIsHost || hostStatus_ != HostSyncStatus::WaitingAck ||
            hdr.partyUidLo != hostPartyUidLo_ || hdr.partyUidHi != hostPartyUidHi_ ||
            hdr.generation != hostPayload_.session.generation ||
            hdr.freezeGeneration != hostPayload_.session.freeze_generation ||
            hostExpectedGuestCount_ == 0u ||
            party.memberCount != 1u + hostExpectedGuestCount_) {
            return false;
        }
        const unsigned hostUidLo = hostHumanUidLo_;
        const unsigned hostUidHi = hostHumanUidHi_;
        unsigned resolvedLo = 0u, resolvedHi = 0u;
        if (IsValidAccountUid(hdr.senderUidLo, hdr.senderUidHi)) {
            if (!MatchesRemotePartyMember(
                    party, hostUidLo, hostUidHi, hdr.senderUidLo, hdr.senderUidHi)) {
                return false;
            }
            resolvedLo = hdr.senderUidLo;
            resolvedHi = hdr.senderUidHi;
        } else if (MatchesRemotePartyMember(
                       party, hostUidLo, hostUidHi, envelopeSenderUidLo, envelopeSenderUidHi)) {
            resolvedLo = envelopeSenderUidLo;
            resolvedHi = envelopeSenderUidHi;
        } else if (hostExpectedGuestCount_ == 1u &&
                   IsValidAccountUid(hostExpectedGuestUidLos_[0], hostExpectedGuestUidHis_[0])) {
            resolvedLo = hostExpectedGuestUidLos_[0];
            resolvedHi = hostExpectedGuestUidHis_[0];
        } else {
            return false;
        }
        int matchedSlot = -1;
        for (unsigned g = 0u; g < hostExpectedGuestCount_; ++g) {
            if (hostExpectedGuestUidLos_[g] == resolvedLo &&
                hostExpectedGuestUidHis_[g] == resolvedHi) {
                matchedSlot = static_cast<int>(g);
                break;
            }
        }
        if (matchedSlot < 0) return false;
        hostGuestAcked_[matchedSlot] = true;
        for (unsigned p = 0u; p < kMaxSyncedGuests; ++p) {
            if (guestPeers_[p].present &&
                guestPeers_[p].uidLo == resolvedLo &&
                guestPeers_[p].uidHi == resolvedHi) {
                guestPeers_[p].syncAcked = true;
            }
        }
        if (matchedSlot == 0) {
            ackedGuestUidLo_ = resolvedLo;
            ackedGuestUidHi_ = resolvedHi;
        }
        bool allAcked = true;
        for (unsigned g = 0u; g < hostExpectedGuestCount_; ++g) {
            if (!hostGuestAcked_[g]) {
                allAcked = false;
                break;
            }
        }
        if (allAcked) {
            hostStatus_ = HostSyncStatus::Acked;
            hostSteamLobbyDirty_ = true;
            hostDirtyPartyUidLo_ = hostPartyUidLo_;
            hostDirtyPartyUidHi_ = hostPartyUidHi_;
        }
        lastRefusal_ = "none";
        return true;
    }

    if (hdr.opcode == kOpSyncCancel) {
        if (party.localIsHost) return false;
        if (!guestActive_ || sameCountdownSource ||
            hdr.generation == guestPayload_.session.generation || hdr.generation == 0u) {
            if (hdr.generation) lastGuestCountdown_ = hdr;
            ClearGuestSession();
            if (ports.restoreGuestMatchUid) ports.restoreGuestMatchUid(ports.context, false);
            lastRefusal_ = "host_cancelled";
            return true;
        }
        return false;
    }
    return false;
}

bool OpenPartySyncState::ReadActiveGuestSession(LssSessionStateV1* out) const {
    if (!guestActive_ || !out) return false;
    *out = guestPayload_.session;
    return true;
}

bool OpenPartySyncState::ReadActiveGuestAiPaint(unsigned worldSlot, LssFrozenAiPaintV1* out) const {
    if (!guestActive_ || !out || !guestPayload_.hasCustomPaint ||
        (worldSlot != 2u && worldSlot != 3u) ||
        guestPayload_.customPaint.world_slot != worldSlot) {
        return false;
    }
    *out = guestPayload_.customPaint;
    return true;
}

bool OpenPartySyncState::ReadActiveGuestRandomPaint(unsigned worldSlot, unsigned heroIndex,
                                                  LssFrozenRandomPaintV1* out) const {
    if (!guestActive_ || !out || !guestPayload_.hasRandomPaint ||
        (worldSlot != 2u && worldSlot != 3u) ||
        guestPayload_.randomPaints[0].world_slot != worldSlot ||
        heroIndex >= LSS_FROZEN_RANDOM_HERO_COUNT) {
        return false;
    }
    *out = guestPayload_.randomPaints[heroIndex];
    return true;
}

int OpenPartySyncState::ReadActiveGuestHostBank(LssFrozenHostProfileBankV1* out) const {
    if (!guestActive_ || !out) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    if (!guestPayload_.hasHostBank) return LSS_FROZEN_HOST_QUERY_UNBOUND;
    *out = guestPayload_.hostBank;
    return LSS_FROZEN_HOST_QUERY_AVAILABLE;
}

bool OpenPartySyncState::ReadActiveGuestHostPaint(const LssSessionStateV1& expected,
                                                  lss::LocalHostPaint* out) const {
    if (!guestActive_ || !out || !guestPayload_.hasHostPaint) return false;
    if (std::memcmp(&guestPayload_.session, &expected, sizeof(expected)) != 0) return false;
    *out = guestPayload_.hostPaint;
    return true;
}

int OpenPartySyncState::ReadActiveGuestBank(LssFrozenHostProfileBankV1* out) const {
    return ReadActiveGuestBankAt(0u, out);
}

int OpenPartySyncState::ReadActiveLocalGuestBank(LssFrozenHostProfileBankV1* out) const {
    return ReadActiveGuestBankAt(
        (guestActive_ && guestUseV3_) ? guestLocalSlotIndex_ : 0u, out);
}

int OpenPartySyncState::ReadActiveGuestBankAt(unsigned guestIndex,
                                              LssFrozenHostProfileBankV1* out) const {
    if (!out || guestIndex >= kMaxSyncedGuests) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    if (guestActive_) {
        if (guestUseV3_) {
            if (guestIndex >= guestV3Payload_.guestCount) return LSS_FROZEN_HOST_QUERY_UNBOUND;
            return BuildFrozenBankFromCompactSlot(
                guestV3Payload_.session, guestV3Payload_.guestSlots[guestIndex], out)
                ? LSS_FROZEN_HOST_QUERY_AVAILABLE : LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
        }
        if (guestIndex != 0u) return LSS_FROZEN_HOST_QUERY_UNBOUND;
        if (!guestPayload_.hasGuestBank) return LSS_FROZEN_HOST_QUERY_UNBOUND;
        *out = guestPayload_.guestBank;
        return LSS_FROZEN_HOST_QUERY_AVAILABLE;
    }
    if (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) {
        if (hostUseV3_) {
            if (guestIndex >= hostV3Payload_.guestCount) return LSS_FROZEN_HOST_QUERY_UNBOUND;
            return BuildFrozenBankFromCompactSlot(
                hostV3Payload_.session, hostV3Payload_.guestSlots[guestIndex], out)
                ? LSS_FROZEN_HOST_QUERY_AVAILABLE : LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
        }
        if (guestIndex != 0u) return LSS_FROZEN_HOST_QUERY_UNBOUND;
        if (!hostPayload_.hasGuestBank) return LSS_FROZEN_HOST_QUERY_UNBOUND;
        *out = hostPayload_.guestBank;
        return LSS_FROZEN_HOST_QUERY_AVAILABLE;
    }
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
}

bool OpenPartySyncState::ReadActiveGuestPaint(const LssSessionStateV1& expected,
                                              lss::LocalHostPaint* out) const {
    return ReadActiveGuestPaintAt(0u, expected, out);
}

bool OpenPartySyncState::ReadActiveGuestPaintAt(unsigned guestIndex,
                                                const LssSessionStateV1& expected,
                                                lss::LocalHostPaint* out) const {
    if (!out || guestIndex >= kMaxSyncedGuests) return false;
    if (guestActive_) {
        if (std::memcmp(&guestPayload_.session, &expected, sizeof(expected)) != 0) return false;
        if (guestUseV3_) {
            return guestIndex < guestV3Payload_.guestCount &&
                MakePaintFromCompactSlot(guestV3Payload_.guestSlots[guestIndex], out);
        }
        if (guestIndex != 0u || !guestPayload_.hasGuestPaint) return false;
        *out = guestPayload_.guestPaint;
        return true;
    }
    if (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) {
        if (std::memcmp(&hostPayload_.session, &expected, sizeof(expected)) != 0) return false;
        if (hostUseV3_) {
            return guestIndex < hostV3Payload_.guestCount &&
                MakePaintFromCompactSlot(hostV3Payload_.guestSlots[guestIndex], out);
        }
        if (guestIndex != 0u || !hostPayload_.hasGuestPaint) return false;
        *out = hostPayload_.guestPaint;
        return true;
    }
    return false;
}

bool OpenPartySyncState::ReadActiveOrigAiSlot(unsigned* out) const {
    if (!out) return false;
    if (guestActive_) {
        *out = guestPayload_.origAiSlot;
        return true;
    }
    if (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) {
        *out = hostPayload_.origAiSlot;
        return true;
    }
    return false;
}

bool OpenPartySyncState::ReadAckedGuestUid(unsigned* loOut, unsigned* hiOut) const {
    if (!loOut || !hiOut) return false;
    *loOut = 0u;
    *hiOut = 0u;
    if (hostStatus_ != HostSyncStatus::Acked ||
        (ackedGuestUidLo_ == 0u && ackedGuestUidHi_ == 0u)) {
        return false;
    }
    *loOut = ackedGuestUidLo_;
    *hiOut = ackedGuestUidHi_;
    return true;
}

bool OpenPartySyncState::ReadAckedGuestUids(unsigned loOut[kMaxSyncedGuests],
                                            unsigned hiOut[kMaxSyncedGuests],
                                            unsigned* countOut) const {
    if (countOut) *countOut = 0u;
    for (unsigned g = 0u; g < kMaxSyncedGuests; ++g) {
        if (loOut) loOut[g] = 0u;
        if (hiOut) hiOut[g] = 0u;
    }
    if (hostStatus_ != HostSyncStatus::Acked || hostExpectedGuestCount_ == 0u ||
        hostExpectedGuestCount_ > kMaxSyncedGuests) {
        return false;
    }
    for (unsigned g = 0u; g < hostExpectedGuestCount_; ++g) {
        if (!hostGuestAcked_[g] ||
            !IsValidAccountUid(hostExpectedGuestUidLos_[g], hostExpectedGuestUidHis_[g])) {
            return false;
        }
        if (loOut) loOut[g] = hostExpectedGuestUidLos_[g];
        if (hiOut) hiOut[g] = hostExpectedGuestUidHis_[g];
    }
    if (countOut) *countOut = hostExpectedGuestCount_;
    return true;
}

unsigned OpenPartySyncState::ActiveOrigAiSlot() const {
    unsigned slot = 1u;
    (void)ReadActiveOrigAiSlot(&slot);
    return slot;
}

bool OpenPartySyncState::ReadActiveV3Payload(SyncSnapshotV3Payload* out) const {
    if (!out) return false;
    if (guestActive_ && guestUseV3_) {
        *out = guestV3Payload_;
        return true;
    }
    if (!guestActive_ &&
        (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) &&
        hostUseV3_) {
        *out = hostV3Payload_;
        return true;
    }
    return false;
}

bool OpenPartySyncState::ReadActiveMultiHumanHeroes(ActiveMultiHumanHeroes* out) const {
    if (!out) return false;
    *out = {};
    if (guestActive_ && guestUseV3_) {
        if (guestV3Payload_.guestCount == 0u || guestV3Payload_.guestCount > kMaxSyncedGuests) {
            return false;
        }
        out->guestCount = guestV3Payload_.guestCount;
        out->hostHeroIndex = guestV3Payload_.hostSlot.heroIndex;
        out->hostUidLo = guestV3Payload_.hostSlot.uidLo;
        out->hostUidHi = guestV3Payload_.hostSlot.uidHi;
        for (unsigned g = 0u; g < out->guestCount; ++g) {
            out->guestHeroIndex[g] = guestV3Payload_.guestSlots[g].heroIndex;
            out->guestUidLo[g] = guestV3Payload_.guestSlots[g].uidLo;
            out->guestUidHi[g] = guestV3Payload_.guestSlots[g].uidHi;
        }
    } else if (!guestActive_ &&
               (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) &&
               hostUseV3_) {
        if (hostV3Payload_.guestCount == 0u || hostV3Payload_.guestCount > kMaxSyncedGuests) {
            return false;
        }
        out->guestCount = hostV3Payload_.guestCount;
        out->hostHeroIndex = hostV3Payload_.hostSlot.heroIndex;
        out->hostUidLo = hostV3Payload_.hostSlot.uidLo;
        out->hostUidHi = hostV3Payload_.hostSlot.uidHi;
        for (unsigned g = 0u; g < out->guestCount; ++g) {
            out->guestHeroIndex[g] = hostV3Payload_.guestSlots[g].heroIndex;
            out->guestUidLo[g] = hostV3Payload_.guestSlots[g].uidLo;
            out->guestUidHi[g] = hostV3Payload_.guestSlots[g].uidHi;
        }
    } else {
        ActiveTwoHumanHeroes two = {};
        if (!ReadActiveTwoHumanHeroes(&two)) return false;
        out->guestCount = 1u;
        out->hostHeroIndex = two.hostHeroIndex;
        out->guestHeroIndex[0] = two.guestHeroIndex;
        out->hostUidLo = two.hostUidLo;
        out->hostUidHi = two.hostUidHi;
        out->guestUidLo[0] = two.guestUidLo;
        out->guestUidHi[0] = two.guestUidHi;
        return true;
    }
    if (out->hostHeroIndex >= kMaxSyncedHeroCount || !IsValidAccountUid(out->hostUidLo, out->hostUidHi)) {
        *out = {};
        return false;
    }
    for (unsigned g = 0u; g < out->guestCount; ++g) {
        if (out->guestHeroIndex[g] >= kMaxSyncedHeroCount ||
            !IsValidAccountUid(out->guestUidLo[g], out->guestUidHi[g]) ||
            (out->guestUidLo[g] == out->hostUidLo && out->guestUidHi[g] == out->hostUidHi)) {
            *out = {};
            return false;
        }
        for (unsigned prev = 0u; prev < g; ++prev) {
            if (out->guestUidLo[prev] == out->guestUidLo[g] &&
                out->guestUidHi[prev] == out->guestUidHi[g]) {
                *out = {};
                return false;
            }
        }
    }
    return true;
}

bool OpenPartySyncState::ReadActiveTwoHumanHeroes(ActiveTwoHumanHeroes* out) const {
    if (!out) return false;
    *out = {};
    if ((guestActive_ && guestUseV3_) ||
        (!guestActive_ &&
         (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) &&
         hostUseV3_)) {
        ActiveMultiHumanHeroes multi = {};
        if (!ReadActiveMultiHumanHeroes(&multi) || multi.guestCount == 0u) return false;
        out->hostHeroIndex = multi.hostHeroIndex;
        out->guestHeroIndex = multi.guestHeroIndex[0];
        out->hostUidLo = multi.hostUidLo;
        out->hostUidHi = multi.hostUidHi;
        out->guestUidLo = multi.guestUidLo[0];
        out->guestUidHi = multi.guestUidHi[0];
        return true;
    }
    const SyncSnapshotPayload* active = nullptr;
    uint32_t hostLo = 0u, hostHi = 0u, guestLo = 0u, guestHi = 0u;
    if (guestActive_) {
        active = &guestPayload_;
        hostLo = guestHostUidLo_;
        hostHi = guestHostUidHi_;
        guestLo = guestHumanUidLo_;
        guestHi = guestHumanUidHi_;
    } else if (hostStatus_ == HostSyncStatus::WaitingAck || hostStatus_ == HostSyncStatus::Acked) {
        active = &hostPayload_;
        hostLo = hostHumanUidLo_;
        hostHi = hostHumanUidHi_;
        const bool hasAcked = (ackedGuestUidLo_ != 0u || ackedGuestUidHi_ != 0u);
        guestLo = hasAcked ? ackedGuestUidLo_ : hostExpectedGuestUidLo_;
        guestHi = hasAcked ? ackedGuestUidHi_ : hostExpectedGuestUidHi_;
    }
    if (!active || !active->hasHumanHeroes ||
        active->hostHeroIndex >= lss::kHeroCount ||
        active->guestHeroIndex >= lss::kHeroCount) {
        return false;
    }
    if (!IsValidAccountUid(hostLo, hostHi) || !IsValidAccountUid(guestLo, guestHi) ||
        (hostLo == guestLo && hostHi == guestHi)) {
        return false;
    }
    out->hostHeroIndex = active->hostHeroIndex;
    out->guestHeroIndex = active->guestHeroIndex;
    out->hostUidLo = hostLo;
    out->hostUidHi = hostHi;
    out->guestUidLo = guestLo;
    out->guestUidHi = guestHi;
    return true;
}

#if defined(LSS_UNIFIED_RUNTIME) && !defined(LSS_LOCAL_PLAY_ONLY)
namespace {

struct Channel55RawMessage {
    const void* vtable;
    const unsigned char* data;
    unsigned reserved;
    unsigned size;
};

static unsigned char __attribute__((thiscall)) ReturnChannel55(void*) {
    return kChannelOpenSync;
}

const void* const kChannel55RawMsgVtable[2] = {
    reinterpret_cast<const void*>(&ReturnChannel55),
    nullptr,
};

inline constexpr unsigned kMatchInternalOffset = 0x1908u;
inline constexpr unsigned kMatchInternalVtableRva = 0x00CAF9DCu;
inline constexpr unsigned kMatchInternalUidLoOff = 0x08u;
inline constexpr unsigned kMatchInternalUidHiOff = 0x0Cu;
inline constexpr unsigned kUnsetMatchUid = 0xFFFFFFFFu;
inline constexpr unsigned kCurrentPartyMirrorLoRva = 0x00EBBC60u;
inline constexpr unsigned kPartySteamCreatePendingOff = 0x5Cu;
inline constexpr unsigned kPartySteamLobbyLoOff = 0x5Du;
inline constexpr unsigned kPartySteamLobbyHiOff = 0x61u;
inline constexpr unsigned kSteamMatchmakingIatRva = 0x00B895B4u;
inline constexpr unsigned kSteamMmCreateLobbyVtableOff = 0x30u;
inline constexpr unsigned kSteamMmLeaveLobbyVtableOff = 0x38u;
inline constexpr unsigned kSteamLobbyAccountTypeMask = 0x00F00000u;
inline constexpr unsigned kSteamLobbyAccountTypeChat = 0x00800000u;
inline constexpr unsigned kSteamLobbyChatInstanceFlag = 0x00040000u;
inline constexpr unsigned kPartyRecordPlatformLobbyIdOff = 0x178u;
inline constexpr unsigned kPartyRecordLockStateOff = 0x1D4u;
inline constexpr unsigned kRelicLinkLockCountOff = 0x18u;
inline constexpr unsigned kRelicLinkLockOwnerTidOff = 0x1Cu;

// Paired k*Va / k*Bytes constants discovered by tests/packaging/test_native_hooks.py.
const unsigned kUpdatePlatformLobbyIdAsyncPinnedVa = 0x005E7C20u;
const unsigned char kUpdatePlatformLobbyIdAsyncPinnedBytes[24] = {
    0x6A, 0xFF, 0x68, 0xD9, 0xD1, 0xEF, 0x00, 0x64,
    0xA1, 0x00, 0x00, 0x00, 0x00, 0x50, 0x64, 0x89,
    0x25, 0x00, 0x00, 0x00, 0x00, 0x83, 0xEC, 0x60,
};
const unsigned kAsyncJobDriverStartDynamicPinnedVa = 0x00558E00u;
const unsigned char kAsyncJobDriverStartDynamicPinnedBytes[20] = {
    0x83, 0xEC, 0x1C, 0x56, 0x8B, 0xF0, 0x85, 0xF6,
    0x75, 0x25, 0x6A, 0x42, 0x68, 0xE8, 0x99, 0x0A,
    0x01, 0xFF, 0x15, 0x60,
};
static_assert(kUpdatePlatformLobbyIdAsyncPinnedVa == 0x00400000u + kUpdatePlatformLobbyIdAsyncRva,
              "kUpdatePlatformLobbyIdAsyncPinnedVa mismatch");
static_assert(kAsyncJobDriverStartDynamicPinnedVa == 0x00400000u + kAsyncJobDriverStartDynamicRva,
              "kAsyncJobDriverStartDynamicPinnedVa mismatch");

struct RLinkAsyncJobAutoPtr {
    uint8_t owns;
    uint8_t pad[3];
    void* job;
};
static_assert(sizeof(RLinkAsyncJobAutoPtr) == 8u, "RLinkAsyncJobAutoPtr must be 8 bytes");

struct NativePortContext {
    unsigned imageBase;
    bool* rotateRequested;
};

CRITICAL_SECTION g_syncLock = {};
bool g_syncLockInit = false;
OpenPartySyncState g_syncState;
OpenPartySyncRuntimePorts g_runtimePorts = {};
bool g_hookInstalled = false;
unsigned g_hookImageBase = 0u;
unsigned g_hookSiteVa = 0u;
unsigned char g_savedSiteBytes[kArbiterOnMessageSteal] = {};
bool g_guestMiBound = false;
unsigned g_guestMiManager = 0u;
unsigned g_guestMiUidLo = 0u;
unsigned g_guestMiUidHi = 0u;

void SyncLogFmt(const char* fmt, ...) {
    if (!g_runtimePorts.logLine || !fmt) return;
    char line[512] = {};
    va_list ap;
    va_start(ap, fmt);
    const int n = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    line[sizeof(line) - 1u] = '\0';
    g_runtimePorts.logLine(line);
}

bool BytesMatchLocal(unsigned va, const unsigned char* want, unsigned len) {
    if (!want || !lss::dow2::native_memory::RangeReadable(va, len)) return false;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(va);
    for (unsigned i = 0u; i < len; ++i)
        if (p[i] != want[i]) return false;
    return true;
}

bool WriteCodeLocal(void* dst, const void* src, unsigned len) {
    DWORD old = 0u;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(dst, src, len);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    DWORD back = 0u;
    VirtualProtect(dst, len, old, &back);
    return true;
}

void BuildSitePatchLocal(unsigned char* patch, unsigned patchLen, unsigned siteVa, unsigned stubVa) {
    if (!patch || patchLen < 5u) return;
    std::memset(patch, 0x90, patchLen);
    patch[0] = 0xE9u;
    WriteRel32(patch + 1u, siteVa + 5u, stubVa);
}

void EnsureSyncLock() {
    if (!g_syncLockInit) {
        InitializeCriticalSection(&g_syncLock);
        g_syncLockInit = true;
    }
}

using BroadcastFn = void (__stdcall *)(void*, const void*, unsigned, unsigned);
using SendToHostFn = bool (__stdcall *)(void*, const void*, unsigned, unsigned);

unsigned ImageBaseFromCtx(void* ctx) {
    const auto* portCtx = static_cast<const NativePortContext*>(ctx);
    return (portCtx && portCtx->imageBase) ? portCtx->imageBase : g_hookImageBase;
}

bool ResetCurrentPartyPair(unsigned pairVa, unsigned expectedLo, unsigned expectedHi) {
    if (!lss::dow2::native_memory::PageWritable(pairVa, 8u)) return false;
    unsigned curLo = 0u, curHi = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(pairVa, &curLo) ||
        !lss::dow2::native_memory::ReadNativeWord(pairVa + 4u, &curHi) ||
        curLo != expectedLo || curHi != expectedHi) {
        return false;
    }
    *reinterpret_cast<volatile unsigned*>(pairVa) = kUnsetMatchUid;
    *reinterpret_cast<volatile unsigned*>(pairVa + 4u) = kUnsetMatchUid;
    unsigned rbLo = 0u, rbHi = 0u;
    return lss::dow2::native_memory::ReadNativeWord(pairVa, &rbLo) &&
        lss::dow2::native_memory::ReadNativeWord(pairVa + 4u, &rbHi) &&
        rbLo == kUnsetMatchUid && rbHi == kUnsetMatchUid;
}

void ClearStaleGuestCurrentPartyGlobals(unsigned imageBase, unsigned expectedLo,
                                        unsigned expectedHi) {
    if (!imageBase || !IsValidAccountUid(expectedLo, expectedHi)) return;
    lss::dow2::NativeLastStandPartySnapshot liveParty = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &liveParty) ||
        !liveParty.serviceValid) {
        return;
    }
    if (liveParty.hasParty && liveParty.partyUidLo == expectedLo &&
        liveParty.partyUidHi == expectedHi) {
        return;
    }
    const bool primaryCleared = ResetCurrentPartyPair(
        imageBase + lss::dow2::kPartySelectedUidLoRva, expectedLo, expectedHi);
    const bool mirrorCleared = ResetCurrentPartyPair(
        imageBase + kCurrentPartyMirrorLoRva, expectedLo, expectedHi);
    if (primaryCleared || mirrorCleared) {
        SyncLogFmt("OPEN_PARTY_SYNC guest_current_party=cleared old=%08X:%08X",
                   expectedLo, expectedHi);
    }
}

void NativeRestoreGuestMatchUid(void* ctx, bool partyGone) {
    if (!g_guestMiBound) return;
    const unsigned boundMgr = g_guestMiManager;
    const unsigned boundLo = g_guestMiUidLo;
    const unsigned boundHi = g_guestMiUidHi;
    g_guestMiBound = false;
    g_guestMiManager = 0u;
    g_guestMiUidLo = 0u;
    g_guestMiUidHi = 0u;
    const unsigned imageBase = ImageBaseFromCtx(ctx);
    if (!imageBase) return;
    unsigned manager = 0u;
    if (lss::dow2::native_memory::ReadNativeWord(imageBase + kNetworkManagerRva, &manager) &&
        manager == boundMgr && manager <= 0xFFFFFFFFu - kMatchInternalOffset - 0x10u) {
        const unsigned mi = manager + kMatchInternalOffset;
        unsigned vtable = 0u;
        if (lss::dow2::native_memory::ReadNativeWord(mi, &vtable) &&
            vtable == imageBase + kMatchInternalVtableRva &&
            lss::dow2::native_memory::PageWritable(mi + kMatchInternalUidLoOff, 8u)) {
            unsigned curLo = 0u, curHi = 0u;
            if (lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidLoOff, &curLo) &&
                lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidHiOff, &curHi)) {
                if (curLo == boundLo && curHi == boundHi) {
                    *reinterpret_cast<volatile unsigned*>(mi + kMatchInternalUidLoOff) = kUnsetMatchUid;
                    *reinterpret_cast<volatile unsigned*>(mi + kMatchInternalUidHiOff) = kUnsetMatchUid;
                    unsigned rbLo = 0u, rbHi = 0u;
                    if (lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidLoOff, &rbLo) &&
                        lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidHiOff, &rbHi) &&
                        rbLo == kUnsetMatchUid && rbHi == kUnsetMatchUid) {
                        SyncLogFmt("OPEN_PARTY_SYNC guest_mi_uid=restored mi=0x%08X old=%08X:%08X",
                                   mi, boundLo, boundHi);
                    }
                } else {
                    SyncLogFmt(
                        "OPEN_PARTY_SYNC guest_mi_uid=skip_restore mi=0x%08X cur=%08X:%08X bound=%08X:%08X",
                        mi, curLo, curHi, boundLo, boundHi);
                }
            }
        }
    }
    if (partyGone) ClearStaleGuestCurrentPartyGlobals(imageBase, boundLo, boundHi);
}

bool NativeBindGuestMatchUid(void* ctx, unsigned partyUidLo, unsigned partyUidHi) {
    const unsigned imageBase = ImageBaseFromCtx(ctx);
    if (!imageBase || !IsValidAccountUid(partyUidLo, partyUidHi)) return false;
    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(imageBase + kNetworkManagerRva, &manager) ||
        !manager || manager > 0xFFFFFFFFu - kMatchInternalOffset - 0x10u) {
        return false;
    }
    const unsigned mi = manager + kMatchInternalOffset;
    unsigned vtable = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(mi, &vtable) ||
        vtable != imageBase + kMatchInternalVtableRva) {
        return false;
    }
    if (!lss::dow2::native_memory::PageWritable(mi + kMatchInternalUidLoOff, 8u)) return false;
    unsigned curLo = 0u, curHi = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidLoOff, &curLo) ||
        !lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidHiOff, &curHi)) {
        return false;
    }
    if (g_guestMiBound && g_guestMiManager == manager &&
        g_guestMiUidLo == partyUidLo && g_guestMiUidHi == partyUidHi &&
        curLo == partyUidLo && curHi == partyUidHi) {
        return true;
    }
    if (g_guestMiBound) {
        NativeRestoreGuestMatchUid(ctx, false);
        if (!lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidLoOff, &curLo) ||
            !lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidHiOff, &curHi)) {
            return false;
        }
    }
    if (curLo == partyUidLo && curHi == partyUidHi) return true;
    if (curLo != kUnsetMatchUid || curHi != kUnsetMatchUid) {
        SyncLogFmt(
            "OPEN_PARTY_SYNC guest_mi_uid=refused reason=foreign_uid mi=0x%08X cur=%08X:%08X want=%08X:%08X",
            mi, curLo, curHi, partyUidLo, partyUidHi);
        return false;
    }
    *reinterpret_cast<volatile unsigned*>(mi + kMatchInternalUidLoOff) = partyUidLo;
    *reinterpret_cast<volatile unsigned*>(mi + kMatchInternalUidHiOff) = partyUidHi;
    unsigned rbLo = 0u, rbHi = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidLoOff, &rbLo) ||
        !lss::dow2::native_memory::ReadNativeWord(mi + kMatchInternalUidHiOff, &rbHi) ||
        rbLo != partyUidLo || rbHi != partyUidHi) {
        return false;
    }
    g_guestMiBound = true;
    g_guestMiManager = manager;
    g_guestMiUidLo = partyUidLo;
    g_guestMiUidHi = partyUidHi;
    SyncLogFmt("OPEN_PARTY_SYNC guest_mi_uid=bound mi=0x%08X uid=%08X:%08X",
               mi, partyUidLo, partyUidHi);
    return true;
}

void NativeRequestRotateHostSteamLobby(void* ctx) {
    const auto* portCtx = static_cast<const NativePortContext*>(ctx);
    if (portCtx && portCtx->rotateRequested) *portCtx->rotateRequested = true;
}

bool NativeRotateHostSteamLobby(unsigned imageBase) {
    if (!imageBase || imageBase > 0xFFFFFFFFu - kSteamMatchmakingIatRva - sizeof(unsigned)) return false;
    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(imageBase + kNetworkManagerRva, &manager) ||
        !manager ||
        manager > 0xFFFFFFFFu - lss::dow2::kPartyServiceOffset - kPartySteamLobbyHiOff - 4u) {
        return false;
    }
    const unsigned ps = manager + lss::dow2::kPartyServiceOffset;
    unsigned psVtable = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(ps, &psVtable) ||
        psVtable != imageBase + lss::dow2::kPartyServiceVtableRva ||
        !lss::dow2::native_memory::PageWritable(ps + kPartySteamCreatePendingOff, 9u)) {
        return false;
    }
    if (*reinterpret_cast<const volatile uint8_t*>(ps + kPartySteamCreatePendingOff) != 0u) return false;

    uint32_t oldLo = 0u, oldHi = 0u;
    std::memcpy(&oldLo, reinterpret_cast<const void*>(ps + kPartySteamLobbyLoOff), sizeof(oldLo));
    std::memcpy(&oldHi, reinterpret_cast<const void*>(ps + kPartySteamLobbyHiOff), sizeof(oldHi));
    if (oldLo == 0u ||
        (oldHi & kSteamLobbyAccountTypeMask) != kSteamLobbyAccountTypeChat ||
        (oldHi & kSteamLobbyChatInstanceFlag) == 0u) {
        return false;
    }

    unsigned steamMmGetterVa = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(
            imageBase + kSteamMatchmakingIatRva, &steamMmGetterVa) ||
        !steamMmGetterVa) {
        return false;
    }
    using SteamMatchmakingFn = void* (__cdecl *)();
    void* const mm = reinterpret_cast<SteamMatchmakingFn>(steamMmGetterVa)();
    if (!mm) return false;
    unsigned mmVtable = 0u, createVa = 0u, leaveVa = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(reinterpret_cast<unsigned>(mm), &mmVtable) ||
        !mmVtable ||
        !lss::dow2::native_memory::ReadNativeWord(
            mmVtable + kSteamMmCreateLobbyVtableOff, &createVa) ||
        !lss::dow2::native_memory::ReadNativeWord(
            mmVtable + kSteamMmLeaveLobbyVtableOff, &leaveVa) ||
        !createVa || !leaveVa) {
        return false;
    }

    std::memset(reinterpret_cast<void*>(ps + kPartySteamLobbyLoOff), 0, 8u);
    *reinterpret_cast<volatile uint8_t*>(ps + kPartySteamCreatePendingOff) = 1u;

    using LeaveLobbyFn = void (__attribute__((thiscall)) *)(void*, uint32_t, uint32_t);
    reinterpret_cast<LeaveLobbyFn>(leaveVa)(mm, oldLo, oldHi);

    using CreateLobbyFn = uint64_t (__attribute__((thiscall)) *)(void*, int, int);
    const uint64_t apiCall = reinterpret_cast<CreateLobbyFn>(createVa)(mm, 0, 1);
    if (apiCall == 0ull) {
        *reinterpret_cast<volatile uint8_t*>(ps + kPartySteamCreatePendingOff) = 0u;
    }
    SyncLogFmt("OPEN_PARTY_SYNC host_steam_lobby=rotated old=%u:%08X call=%u",
               oldLo, oldHi, apiCall != 0ull ? 1u : 0u);
    return apiCall != 0ull;
}

unsigned ResolveSyncImageBase(unsigned imageBase) {
    if (imageBase != 0u) return imageBase;
    if (g_hookImageBase != 0u) return g_hookImageBase;
    return static_cast<unsigned>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
}

bool FindActiveHostPartyRecordLocal(unsigned base,
                                    unsigned manager,
                                    uint32_t partyUidLo,
                                    uint32_t partyUidHi,
                                    unsigned* outPs,
                                    unsigned* outRecord,
                                    unsigned* outLockState) {
    if (outPs) *outPs = 0u;
    if (outRecord) *outRecord = 0u;
    if (outLockState) *outLockState = 0u;
    if (!base || !manager || (partyUidLo == 0u && partyUidHi == 0u)) return false;
    if (base > 0xFFFFFFFFu - lss::dow2::kPartyServiceVtableRva - sizeof(unsigned) ||
        manager > 0xFFFFFFFFu - lss::dow2::kPartyServiceOffset - kPartySteamLobbyHiOff - 4u) {
        return false;
    }

    const unsigned ps = manager + lss::dow2::kPartyServiceOffset;
    unsigned psVtable = 0u;
    unsigned partyBegin = 0u;
    unsigned partyCount = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(ps, &psVtable) ||
        psVtable != base + lss::dow2::kPartyServiceVtableRva ||
        !lss::dow2::native_memory::ReadNativeWord(ps + lss::dow2::kPartyArrayOffset, &partyBegin) ||
        !lss::dow2::native_memory::ReadNativeWord(ps + lss::dow2::kPartyRosterCountOffset, &partyCount) ||
        !partyBegin || partyCount == 0u || partyCount > 32u) {
        return false;
    }

    unsigned chosenRecord = 0u;
    for (unsigned i = 0u; i < partyCount; ++i) {
        const unsigned entryOff = i * lss::dow2::kPartyEntryStride;
        if (partyBegin > 0xFFFFFFFFu - entryOff - sizeof(unsigned)) break;
        unsigned record = 0u;
        unsigned state = 0u;
        unsigned uidLo = 0u;
        unsigned uidHi = 0u;
        if (!lss::dow2::native_memory::ReadNativeWord(partyBegin + entryOff, &record) ||
            !record ||
            record > 0xFFFFFFFFu - kPartyRecordLockStateOff - sizeof(unsigned) ||
            !lss::dow2::native_memory::ReadNativeWord(record + lss::dow2::kPartyRecordStateOffset, &state) ||
            state != lss::dow2::kPartyRecordStateActive ||
            !lss::dow2::native_memory::ReadNativeWord(record + lss::dow2::kPartyRecordUidLoOffset, &uidLo) ||
            !lss::dow2::native_memory::ReadNativeWord(record + lss::dow2::kPartyRecordUidHiOffset, &uidHi)) {
            continue;
        }
        if (uidLo == partyUidLo && uidHi == partyUidHi) {
            chosenRecord = record;
            break;
        }
    }
    if (!chosenRecord) return false;

    unsigned link = 0u;
    unsigned char localHostByte = 0u;
    unsigned lockState = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(chosenRecord + lss::dow2::kPartyRecordLinkOffset, &link) ||
        !link ||
        link > 0xFFFFFFFFu - lss::dow2::kPartyLinkLocalIsHostOffset - 1u ||
        !lss::dow2::native_memory::ReadU8(link + lss::dow2::kPartyLinkLocalIsHostOffset, &localHostByte) ||
        localHostByte == 0u ||
        !lss::dow2::native_memory::ReadNativeWord(chosenRecord + kPartyRecordLockStateOff, &lockState)) {
        return false;
    }

    if (outPs) *outPs = ps;
    if (outRecord) *outRecord = chosenRecord;
    if (outLockState) *outLockState = lockState;
    return true;
}

bool ReadHostActiveInviteLobbyIdLocal(unsigned base,
                                      uint32_t partyUidLo,
                                      uint32_t partyUidHi,
                                      uint32_t* outLo32) {
    if (outLo32) *outLo32 = 0u;
    if (!outLo32 || !base || base > 0xFFFFFFFFu - kNetworkManagerRva - sizeof(unsigned)) {
        return false;
    }
    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(base + kNetworkManagerRva, &manager) || !manager) {
        return false;
    }
    unsigned ps = 0u;
    unsigned chosenRecord = 0u;
    unsigned lockState = 1u;
    if (!FindActiveHostPartyRecordLocal(base, manager, partyUidLo, partyUidHi,
                                        &ps, &chosenRecord, &lockState)) {
        return false;
    }
    unsigned char createPendingByte = 0u;
    if (!lss::dow2::native_memory::ReadU8(ps + kPartySteamCreatePendingOff, &createPendingByte) ||
        !lss::dow2::native_memory::RangeReadable(ps + kPartySteamLobbyLoOff, 8u)) {
        return false;
    }
    uint32_t steamLo = 0u;
    uint32_t steamHi = 0u;
    std::memcpy(&steamLo, reinterpret_cast<const void*>(ps + kPartySteamLobbyLoOff), sizeof(steamLo));
    std::memcpy(&steamHi, reinterpret_cast<const void*>(ps + kPartySteamLobbyHiOff), sizeof(steamHi));
    unsigned recordPlatformId = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(
            chosenRecord + kPartyRecordPlatformLobbyIdOff, &recordPlatformId)) {
        return false;
    }

    lss_network::LobbyInviteReadinessInput readiness{};
    readiness.service_valid = true;
    readiness.has_party = true;
    readiness.local_is_host = true;
    readiness.steam_create_pending = (createPendingByte != 0u);
    readiness.steam_lobby_lo32 = steamLo;
    readiness.steam_lobby_hi32 = steamHi;
    readiness.record_platform_lobby_id = recordPlatformId;
    readiness.record_lock_state = lockState;
    if (!lss_network::EvaluateLobbyInviteReadiness(readiness)) {
        return false;
    }
    *outLo32 = steamLo;
    return true;
}

static __attribute__((noinline))
unsigned InvokeAsyncJobDriverStartDynamic(unsigned startDynamicVa,
                                          unsigned driverVa,
                                          void* job) {
    unsigned jobReg = static_cast<unsigned>(reinterpret_cast<uintptr_t>(job));
    unsigned fnReg = startDynamicVa;
    unsigned driverReg = driverVa;
    // AsyncJobDriver::StartDynamic (0x00558E00, ret 4): eax=job, edi=manager+0xB10, [esp+4]=1.
    asm volatile(
        "pushl $1\n\t"
        "call *%%ecx\n\t"
        : "+a"(jobReg), "+c"(fnReg), "+D"(driverReg)
        :
        : "edx", "cc", "memory"
#ifdef __SSE__
          , "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"
#endif
    );
    return jobReg;
}

bool ResolveMessagingService(unsigned imageBase, void** msgSvcOut,
                             BroadcastFn* broadcastOut, SendToHostFn* sendToHostOut) {
    if (!imageBase) return false;
    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(imageBase + kNetworkManagerRva, &manager) ||
        !manager || manager > 0xFFFFFFFFu - kMessagingServiceOffset - sizeof(unsigned)) {
        return false;
    }
    const unsigned svc = manager + kMessagingServiceOffset;
    unsigned vtable = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(svc, &vtable) ||
        vtable != imageBase + kMessagingServiceVtableRva) {
        return false;
    }
    unsigned bcVa = 0u, sthVa = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(vtable + 0x10u, &bcVa) ||
        !lss::dow2::native_memory::ReadNativeWord(vtable + 0x14u, &sthVa) ||
        bcVa != imageBase + kMessagingBroadcastRva ||
        sthVa != imageBase + kMessagingSendToHostRva) {
        return false;
    }
    if (msgSvcOut) *msgSvcOut = reinterpret_cast<void*>(svc);
    if (broadcastOut) *broadcastOut = reinterpret_cast<BroadcastFn>(bcVa);
    if (sendToHostOut) *sendToHostOut = reinterpret_cast<SendToHostFn>(sthVa);
    return true;
}

bool NativeSendBroadcast(void* ctx, const uint8_t* data, size_t size,
                         unsigned partyUidLo, unsigned partyUidHi) {
    const unsigned imageBase = ImageBaseFromCtx(ctx);
    void* msgSvc = nullptr;
    BroadcastFn broadcast = nullptr;
    if (!data || size == 0u || !ResolveMessagingService(imageBase, &msgSvc, &broadcast, nullptr))
        return false;
    const Channel55RawMessage msg = {
        kChannel55RawMsgVtable, data, 0u, static_cast<unsigned>(size),
    };
    broadcast(msgSvc, &msg, partyUidLo, partyUidHi);
    return true;
}

bool NativeSendToHost(void* ctx, const uint8_t* data, size_t size,
                      unsigned partyUidLo, unsigned partyUidHi) {
    const unsigned imageBase = ImageBaseFromCtx(ctx);
    void* msgSvc = nullptr;
    SendToHostFn sendToHost = nullptr;
    if (!data || size == 0u || !ResolveMessagingService(imageBase, &msgSvc, nullptr, &sendToHost))
        return false;
    const Channel55RawMessage msg = {
        kChannel55RawMsgVtable, data, 0u, static_cast<unsigned>(size),
    };
    return sendToHost(msgSvc, &msg, partyUidLo, partyUidHi);
}

WireTransportPorts NativeTransportPorts(NativePortContext* portCtx) {
    WireTransportPorts ports = {};
    ports.context = portCtx;
    ports.sendBroadcast = &NativeSendBroadcast;
    ports.sendToHost = &NativeSendToHost;
    ports.bindGuestMatchUid = &NativeBindGuestMatchUid;
    ports.restoreGuestMatchUid = &NativeRestoreGuestMatchUid;
    ports.rotateHostSteamLobby = &NativeRequestRotateHostSteamLobby;
    return ports;
}

extern "C" void __cdecl OnArbiterMessageDetour(void* arbiter, void* envelope) {
    (void)arbiter;
    if (!g_hookInstalled || !envelope || !g_hookImageBase) return;
    const unsigned env = reinterpret_cast<unsigned>(envelope);
    unsigned itemsBegin = 0u, itemsCount = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(env + kArbiterEnvelopeVectorOffset, &itemsBegin) ||
        !lss::dow2::native_memory::ReadNativeWord(env + kArbiterEnvelopeCountOffset, &itemsCount) ||
        !itemsBegin || itemsCount == 0u || itemsCount > kArbiterEnvelopeItemMax) {
        return;
    }
    for (unsigned i = 0u; i < itemsCount; ++i) {
        const unsigned item = itemsBegin + i * kArbiterEnvelopeItemStride;
        unsigned senderLo = 0u, senderHi = 0u, payloadPtr = 0u, payloadSize = 0u;
        if (!lss::dow2::native_memory::ReadNativeWord(item, &senderLo) ||
            !lss::dow2::native_memory::ReadNativeWord(item + 4u, &senderHi) ||
            !lss::dow2::native_memory::ReadNativeWord(item + kArbiterItemPayloadOffset, &payloadPtr) ||
            !lss::dow2::native_memory::ReadNativeWord(item + kArbiterItemSizeOffset, &payloadSize) ||
            !payloadPtr || payloadSize < kSyncHeaderBytes || payloadSize > kMaxWirePacketBytes ||
            !lss::dow2::native_memory::RangeReadable(payloadPtr, payloadSize)) {
            continue;
        }
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(payloadPtr);
        if (bytes[0] != kOpSyncSnapshot && bytes[0] != kOpSyncAck && bytes[0] != kOpSyncCancel &&
            bytes[0] != kOpHello && bytes[0] != kOpHelloAck)
            continue;
        if (std::memcmp(bytes + 1u, kMagic, sizeof(kMagic)) != 0) continue;

        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (!lss::dow2::ReadNativeLastStandPartySnapshot(g_hookImageBase, &party)) continue;

        NativePortContext portCtx = {g_hookImageBase, nullptr};
        EnsureSyncLock();
        EnterCriticalSection(&g_syncLock);
        const bool handled = g_syncState.OnWirePacket(
            party, senderLo, senderHi, bytes, payloadSize, GetTickCount(),
            NativeTransportPorts(&portCtx));
        unsigned ackedLo = 0u, ackedHi = 0u;
        const bool hasAckedUid = g_syncState.ReadAckedGuestUid(&ackedLo, &ackedHi);
        const HostSyncStatus status = g_syncState.Status();
        const bool guestActive = g_syncState.HasActiveGuestSession();
        const bool miBound = g_guestMiBound;
        LeaveCriticalSection(&g_syncLock);
        SyncLogFmt("OPEN_PARTY_SYNC rx opcode=0x%02X size=%u handled=%u host=%u status=%u "
                   "guest_active=%u mi_bound=%u env_sender=%08X:%08X acked_guest=%08X:%08X member1=%08X:%08X",
                   bytes[0], payloadSize, handled ? 1u : 0u,
                   party.localIsHost ? 1u : 0u,
                   static_cast<unsigned>(status),
                   guestActive ? 1u : 0u,
                   miBound ? 1u : 0u,
                   senderLo, senderHi,
                   hasAckedUid ? ackedLo : 0u, hasAckedUid ? ackedHi : 0u,
                   party.memberCount >= 2u ? party.members[1].uidLo : 0u,
                   party.memberCount >= 2u ? party.members[1].uidHi : 0u);
    }
}

} // namespace

bool OpenPartySyncPinsOk(unsigned imageBase) {
    if (!imageBase) return false;
    const unsigned siteVa = imageBase + kArbiterOnMessageRva;
    return BytesMatchLocal(siteVa, kArbiterPrologueBytes, sizeof(kArbiterPrologueBytes)) &&
        BytesMatchLocal(siteVa + kArbiterOnMessageSteal,
                        kArbiterResumeBytes, sizeof(kArbiterResumeBytes));
}

bool InstallOpenPartySyncHook(unsigned imageBase, const OpenPartySyncRuntimePorts& ports) {
    if (g_hookInstalled) return true;
    if (!imageBase || !ports.stubPageVa ||
        kOpenPartySyncStubOffset + kOpenPartySyncStubLength > ports.stubPageBytes ||
        !OpenPartySyncPinsOk(imageBase)) {
        return false;
    }
    const unsigned siteVa = imageBase + kArbiterOnMessageRva;
    const unsigned stubVa = ports.stubPageVa + kOpenPartySyncStubOffset;
    unsigned char stub[kOpenPartySyncStubLength] = {};
    const unsigned stubBytes = BuildOpenPartySyncStub(
        stub, sizeof(stub), stubVa,
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(&OnArbiterMessageDetour)),
        siteVa + kArbiterOnMessageSteal);
    if (stubBytes != kOpenPartySyncStubCodeBytes || !FitsRel32Local(siteVa + 5u, stubVa))
        return false;
    std::memcpy(reinterpret_cast<void*>(stubVa), stub, stubBytes);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(stubVa), stubBytes);
    if (!BytesMatchLocal(stubVa, stub, stubBytes)) return false;

    std::memcpy(g_savedSiteBytes, kArbiterPrologueBytes, sizeof(g_savedSiteBytes));
    unsigned char patch[kArbiterOnMessageSteal] = {};
    BuildSitePatchLocal(patch, sizeof(patch), siteVa, stubVa);
    g_runtimePorts = ports;
    g_hookImageBase = imageBase;
    g_hookSiteVa = siteVa;
    if (!WriteCodeLocal(reinterpret_cast<void*>(siteVa), patch, sizeof(patch)) ||
        !BytesMatchLocal(siteVa, patch, sizeof(patch))) {
        g_hookImageBase = 0u;
        g_hookSiteVa = 0u;
        g_runtimePorts = {};
        return false;
    }
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.Reset();
    LeaveCriticalSection(&g_syncLock);
    g_hookInstalled = true;
    SyncLogFmt("OPEN_PARTY_SYNC hook_installed=1 site=0x%08X stub=0x%08X", siteVa, stubVa);
    return true;
}

bool RestoreOpenPartySyncHook() {
    if (!g_hookInstalled) return true;
    if (!g_hookSiteVa) return false;
    if (!WriteCodeLocal(reinterpret_cast<void*>(g_hookSiteVa),
                        g_savedSiteBytes, sizeof(g_savedSiteBytes)) ||
        !BytesMatchLocal(g_hookSiteVa, g_savedSiteBytes, sizeof(g_savedSiteBytes))) {
        return false;
    }
    const unsigned imageBase = g_hookImageBase;
    g_hookInstalled = false;
    g_hookSiteVa = 0u;
    g_hookImageBase = 0u;
    NativePortContext portCtx = {imageBase, nullptr};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    NativeRestoreGuestMatchUid(&portCtx, false);
    g_syncState.Reset();
    LeaveCriticalSection(&g_syncLock);
    g_runtimePorts = {};
    return true;
}

bool IsOpenPartySyncInstalled() {
    return g_hookInstalled;
}

void TickOpenPartySync(unsigned imageBase) {
    if (!g_hookInstalled || !imageBase) return;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) return;
    bool rotateRequested = false;
    NativePortContext portCtx = {imageBase, &rotateRequested};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.Tick(party, GetTickCount(), NativeTransportPorts(&portCtx));
    LeaveCriticalSection(&g_syncLock);
    if (rotateRequested) (void)NativeRotateHostSteamLobby(imageBase);
}

bool BeginHostOpenSync(unsigned imageBase, const SyncSnapshotPayload& payload) {
    if (!g_hookInstalled || !imageBase) return false;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) return false;
    NativePortContext portCtx = {imageBase, nullptr};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.BeginHostSync(
        party, payload, GetTickCount(), NativeTransportPorts(&portCtx));
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool BeginHostOpenSyncV3(unsigned imageBase, const SyncSnapshotV3Payload& payload) {
    if (!g_hookInstalled || !imageBase) return false;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) return false;
    NativePortContext portCtx = {imageBase, nullptr};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.BeginHostSyncV3(
        party, payload, GetTickCount(), NativeTransportPorts(&portCtx));
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

void CancelHostOpenSync(unsigned imageBase) {
    if (!g_hookInstalled) return;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (imageBase) (void)lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party);
    NativePortContext portCtx = {imageBase, nullptr};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.CancelHostSync(party, NativeTransportPorts(&portCtx));
    LeaveCriticalSection(&g_syncLock);
}

HostSyncStatus HostOpenSyncStatus() {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const HostSyncStatus s = g_syncState.Status();
    LeaveCriticalSection(&g_syncLock);
    return s;
}

void ClearGuestOpenSession() {
    NativePortContext portCtx = {g_hookImageBase, nullptr};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.ClearGuestSession();
    NativeRestoreGuestMatchUid(&portCtx, true);
    LeaveCriticalSection(&g_syncLock);
}

void NotifyOpenMatchStopped(unsigned imageBase) {
    if (!g_hookInstalled || !imageBase) return;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    (void)lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party);
    bool rotateRequested = false;
    NativePortContext portCtx = {imageBase, &rotateRequested};
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.NotifyHostMatchStopped(party, NativeTransportPorts(&portCtx));
    LeaveCriticalSection(&g_syncLock);
    if (rotateRequested) (void)NativeRotateHostSteamLobby(imageBase);
}

bool MarkInviteLinkSharedForActiveParty(unsigned imageBase) {
    const unsigned base = ResolveSyncImageBase(imageBase);
    if (!base) return false;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(base, &party)) return false;
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool armed = g_syncState.MarkInviteLinkSharedForActiveParty(party);
    LeaveCriticalSection(&g_syncLock);
    return armed;
}

bool NativeSetHostRelicPlatformLobbyId(unsigned imageBase,
                                       uint32_t partyUidLo,
                                       uint32_t partyUidHi,
                                       uint32_t platformLobbyId) {
    const unsigned base = ResolveSyncImageBase(imageBase);
    if (!base || (partyUidLo == 0u && partyUidHi == 0u)) return false;
    if (base > 0xFFFFFFFFu - kNetworkManagerRva - sizeof(unsigned) ||
        base > 0xFFFFFFFFu - kAdvertisementServiceVtableRva - sizeof(unsigned) ||
        base > 0xFFFFFFFFu - kUpdatePlatformLobbyIdAsyncRva - sizeof(kUpdatePlatformLobbyIdAsyncPinnedBytes) ||
        base > 0xFFFFFFFFu - kAsyncJobDriverStartDynamicRva - sizeof(kAsyncJobDriverStartDynamicPinnedBytes)) {
        return false;
    }

    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(base + kNetworkManagerRva, &manager) ||
        !manager ||
        manager > 0xFFFFFFFFu - kAdvertisementServiceOffset - sizeof(unsigned) ||
        manager > 0xFFFFFFFFu - kRelicLinkManagerLockOffset - kRelicLinkManagerLockBytes ||
        manager > 0xFFFFFFFFu - kAsyncJobDriverOffset - kAsyncJobDriverBytes) {
        return false;
    }

    const unsigned lockVa = manager + kRelicLinkManagerLockOffset;
    const unsigned driverVa = manager + kAsyncJobDriverOffset;
    const unsigned advSvcVa = manager + kAdvertisementServiceOffset;
    if (!lss::dow2::native_memory::RangeReadable(lockVa, kRelicLinkManagerLockBytes) ||
        !lss::dow2::native_memory::PageWritable(lockVa, kRelicLinkManagerLockBytes) ||
        !lss::dow2::native_memory::RangeReadable(driverVa, kAsyncJobDriverBytes)) {
        return false;
    }

    unsigned advVtable = 0u;
    unsigned updateFnVa = 0u;
    const unsigned expectedUpdateFnVa = base + kUpdatePlatformLobbyIdAsyncRva;
    const unsigned startDynamicVa = base + kAsyncJobDriverStartDynamicRva;
    if (!lss::dow2::native_memory::ReadNativeWord(advSvcVa, &advVtable) ||
        advVtable != base + kAdvertisementServiceVtableRva ||
        advVtable > 0xFFFFFFFFu - kAdvertisementUpdatePlatformLobbyIdVtableOff - sizeof(unsigned) ||
        !lss::dow2::native_memory::ReadNativeWord(
            advVtable + kAdvertisementUpdatePlatformLobbyIdVtableOff, &updateFnVa) ||
        updateFnVa != expectedUpdateFnVa ||
        !lss::dow2::native_memory::PageExecutableInImage(updateFnVa, base) ||
        !lss::dow2::native_memory::PageExecutableInImage(startDynamicVa, base) ||
        !BytesMatchLocal(updateFnVa, kUpdatePlatformLobbyIdAsyncPinnedBytes,
                         sizeof(kUpdatePlatformLobbyIdAsyncPinnedBytes)) ||
        !BytesMatchLocal(startDynamicVa, kAsyncJobDriverStartDynamicPinnedBytes,
                         sizeof(kAsyncJobDriverStartDynamicPinnedBytes))) {
        return false;
    }

    unsigned lockState = 1u;
    if (!FindActiveHostPartyRecordLocal(base, manager, partyUidLo, partyUidHi,
                                        nullptr, nullptr, &lockState) ||
        lockState != 0u) {
        return false;
    }

    // Acquire RelicLink manager lock (manager + 0x10C), matching 0x00588B07 and 0x005A802D.
    CRITICAL_SECTION* const relicCs = reinterpret_cast<CRITICAL_SECTION*>(lockVa);
    volatile int* const lockCount = reinterpret_cast<volatile int*>(lockVa + kRelicLinkLockCountOff);
    volatile DWORD* const lockOwnerTid =
        reinterpret_cast<volatile DWORD*>(lockVa + kRelicLinkLockOwnerTidOff);
    EnterCriticalSection(relicCs);
    *lockCount = *lockCount + 1;
    *lockOwnerTid = GetCurrentThreadId();

    bool enqueued = false;
    unsigned jobId = 0xFFFFFFFFu;
    unsigned lockedInside = 1u;
    if (FindActiveHostPartyRecordLocal(base, manager, partyUidLo, partyUidHi,
                                       nullptr, nullptr, &lockedInside) &&
        lockedInside == 0u) {
        using UpdatePlatformLobbyIdAsyncFn = RLinkAsyncJobAutoPtr* (__attribute__((thiscall)) *)(
            void* advSvc, RLinkAsyncJobAutoPtr* out, uint32_t partyUidLo, uint32_t partyUidHi,
            uint32_t platformLobbyId);
        RLinkAsyncJobAutoPtr out = {};
        (void)reinterpret_cast<UpdatePlatformLobbyIdAsyncFn>(updateFnVa)(
            reinterpret_cast<void*>(advSvcVa), &out, partyUidLo, partyUidHi, platformLobbyId);

        if (out.job != nullptr) {
            void* const jobPtr = out.job;
            out.owns = 0u;
            out.job = nullptr;
            jobId = InvokeAsyncJobDriverStartDynamic(startDynamicVa, driverVa, jobPtr);
            enqueued = (jobId != 0xFFFFFFFFu);
        }
    }

    *lockCount = *lockCount - 1;
    LeaveCriticalSection(relicCs);

    SyncLogFmt("OPEN_PARTY_SYNC relic_platform_lobby_id=set party=%08X:%08X id=%08X enqueued=%u job=%u",
               partyUidLo, partyUidHi, platformLobbyId, enqueued ? 1u : 0u, jobId);
    return enqueued;
}

bool EvaluateAndRotateSharedInviteLobby(bool is_ai_mode,
                                        bool is_solo_mode,
                                        bool is_vanilla_or_fs_mode,
                                        int member_count,
                                        int open_slot_count,
                                        bool local_start_requested,
                                        unsigned imageBase) {
    const unsigned base = ResolveSyncImageBase(imageBase);
    if (!base) return false;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(base, &party)) return false;

    uint32_t originalLo32 = 0u;
    if (!local_start_requested && party.serviceValid && party.hasParty && party.localIsHost) {
        (void)ReadHostActiveInviteLobbyIdLocal(base, party.partyUidLo, party.partyUidHi, &originalLo32);
    }

    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const HostInviteSyncAction action = g_syncState.EvaluateHostInviteSyncAction(
        party, originalLo32, is_ai_mode, is_solo_mode, is_vanilla_or_fs_mode,
        member_count, open_slot_count, local_start_requested);
    const uint32_t restoreLo32 = g_syncState.InvitePausedOriginalLo32();
    LeaveCriticalSection(&g_syncLock);

    if (action == HostInviteSyncAction::kNone) {
        return false;
    }

    if (action == HostInviteSyncAction::kPauseZero) {
        if (!NativeSetHostRelicPlatformLobbyId(base, party.partyUidLo, party.partyUidHi, 0u)) {
            return false;
        }
        EnsureSyncLock();
        EnterCriticalSection(&g_syncLock);
        g_syncState.CommitHostInviteSyncAction(party, HostInviteSyncAction::kPauseZero, originalLo32);
        LeaveCriticalSection(&g_syncLock);
        SyncLogFmt("OPEN_PARTY_SYNC host_invite_id=paused party=%08X:%08X orig=%08X",
                   party.partyUidLo, party.partyUidHi, originalLo32);
        return true;
    }

    if (action == HostInviteSyncAction::kUnpauseRestore) {
        if (restoreLo32 == 0u ||
            !NativeSetHostRelicPlatformLobbyId(base, party.partyUidLo, party.partyUidHi, restoreLo32)) {
            return false;
        }
        EnsureSyncLock();
        EnterCriticalSection(&g_syncLock);
        g_syncState.CommitHostInviteSyncAction(party, HostInviteSyncAction::kUnpauseRestore, restoreLo32);
        LeaveCriticalSection(&g_syncLock);
        SyncLogFmt("OPEN_PARTY_SYNC host_invite_id=unpaused party=%08X:%08X restore=%08X",
                   party.partyUidLo, party.partyUidHi, restoreLo32);
        return true;
    }

    if (action == HostInviteSyncAction::kRotatePermanent) {
        const bool rotated = NativeRotateHostSteamLobby(base);
        if (rotated) {
            EnsureSyncLock();
            EnterCriticalSection(&g_syncLock);
            g_syncState.CommitHostInviteSyncAction(party, HostInviteSyncAction::kRotatePermanent, 0u);
            LeaveCriticalSection(&g_syncLock);
        }
        return rotated;
    }

    return false;
}

bool HasActiveGuestOpenSession() {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool active = g_syncState.HasActiveGuestSession();
    LeaveCriticalSection(&g_syncLock);
    return active;
}

bool ReadActiveGuestOpenSession(LssSessionStateV1* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveGuestSession(out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadActiveGuestOpenAiPaint(unsigned worldSlot, LssFrozenAiPaintV1* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveGuestAiPaint(worldSlot, out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadActiveGuestOpenRandomPaint(unsigned worldSlot, unsigned heroIndex,
                                    LssFrozenRandomPaintV1* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveGuestRandomPaint(worldSlot, heroIndex, out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

int ReadActiveGuestOpenHostBank(LssFrozenHostProfileBankV1* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const int rc = g_syncState.ReadActiveGuestHostBank(out);
    LeaveCriticalSection(&g_syncLock);
    return rc;
}

bool ReadActiveGuestOpenHostPaint(const LssSessionStateV1& expected, lss::LocalHostPaint* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveGuestHostPaint(expected, out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

int ReadActiveOpenGuestBank(LssFrozenHostProfileBankV1* out) {
    return ReadActiveOpenGuestBankAt(0u, out);
}

int ReadActiveOpenGuestBankAt(unsigned guestIndex, LssFrozenHostProfileBankV1* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const int rc = g_syncState.ReadActiveGuestBankAt(guestIndex, out);
    LeaveCriticalSection(&g_syncLock);
    return rc;
}

int ReadActiveLocalGuestBank(LssFrozenHostProfileBankV1* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const int rc = g_syncState.ReadActiveLocalGuestBank(out);
    LeaveCriticalSection(&g_syncLock);
    return rc;
}

bool ReadActiveOpenGuestPaint(const LssSessionStateV1& expected, lss::LocalHostPaint* out) {
    return ReadActiveOpenGuestPaintAt(0u, expected, out);
}

bool ReadActiveOpenGuestPaintAt(unsigned guestIndex,
                                const LssSessionStateV1& expected,
                                lss::LocalHostPaint* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveGuestPaintAt(guestIndex, expected, out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadActiveOpenOrigAiSlot(unsigned* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveOrigAiSlot(out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadAckedGuestOpenUid(unsigned* loOut, unsigned* hiOut) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadAckedGuestUid(loOut, hiOut);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadAckedGuestOpenUids(unsigned loOut[kMaxSyncedGuests],
                            unsigned hiOut[kMaxSyncedGuests],
                            unsigned* countOut) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadAckedGuestUids(loOut, hiOut, countOut);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadActiveOpenTwoHumanHeroes(ActiveTwoHumanHeroes* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveTwoHumanHeroes(out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadActiveOpenMultiHumanHeroes(ActiveMultiHumanHeroes* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveMultiHumanHeroes(out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadActiveOpenSyncV3Payload(SyncSnapshotV3Payload* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadActiveV3Payload(out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

void SetOpenSyncHostLobbyMode(unsigned imageBase, unsigned globalMode) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.SetHostLobbyMode(globalMode);
    if (g_hookInstalled && imageBase) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) {
            bool rotateRequested = false;
            NativePortContext portCtx = {imageBase, &rotateRequested};
            g_syncState.Tick(party, GetTickCount(), NativeTransportPorts(&portCtx));
        }
    }
    LeaveCriticalSection(&g_syncLock);
}

void SetOpenSyncHostShareableInviteLobbyId(unsigned imageBase, uint32_t lobbyId) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.SetHostShareableInviteLobbyId(lobbyId);
    if (g_hookInstalled && imageBase) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) {
            bool rotateRequested = false;
            NativePortContext portCtx = {imageBase, &rotateRequested};
            g_syncState.Tick(party, GetTickCount(), NativeTransportPorts(&portCtx));
        }
    }
    LeaveCriticalSection(&g_syncLock);
}

void SetOpenSyncLocalProductId(unsigned productId) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.SetLocalProductId(productId);
    LeaveCriticalSection(&g_syncLock);
}

lss::GuestModCompatStatus QueryHostGuestModCompat(bool* guestEditing) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const auto status = g_syncState.HostGuestCompat(guestEditing);
    LeaveCriticalSection(&g_syncLock);
    return status;
}

void QueryHostGuestModCompatList(lss::GuestModCompatStatus compats[kMaxSyncedGuests],
                                 bool editing[kMaxSyncedGuests],
                                 unsigned* countOut) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    g_syncState.HostGuestCompatList(compats, editing, countOut);
    LeaveCriticalSection(&g_syncLock);
}

bool QueryGuestHostHelloMode(unsigned* hostGlobalMode, lss::GuestModCompatStatus* hostCompat) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.HasHostHello();
    if (ok) {
        if (hostGlobalMode) *hostGlobalMode = g_syncState.HostHelloGlobalMode();
        if (hostCompat) *hostCompat = g_syncState.HostHelloCompat();
    }
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool QueryGuestHostInviteLobbyId(uint32_t* lobbyIdOut) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.QueryGuestHostInviteLobbyId(lobbyIdOut);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

void SetOpenSyncLocalLobbyProfile(unsigned imageBase,
                                  const PeerAiProfileSnapshot& profile,
                                  bool editing) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool changed = g_syncState.SetLocalLobbyProfile(profile, editing);
    if (changed && g_hookInstalled && imageBase) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) {
            bool rotateRequested = false;
            NativePortContext portCtx = {imageBase, &rotateRequested};
            g_syncState.Tick(party, GetTickCount(), NativeTransportPorts(&portCtx));
        }
    }
    LeaveCriticalSection(&g_syncLock);
}

void SetOpenSyncHostLobbySlots(unsigned imageBase, const HostLobbySlotsSnapshot& slots) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool changed = g_syncState.SetHostLobbySlots(slots);
    if (changed && g_hookInstalled && imageBase) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party)) {
            bool rotateRequested = false;
            NativePortContext portCtx = {imageBase, &rotateRequested};
            g_syncState.Tick(party, GetTickCount(), NativeTransportPorts(&portCtx));
        }
    }
    LeaveCriticalSection(&g_syncLock);
}

bool ReadOpenSyncRemoteGuestLobbyProfile(PeerAiProfileSnapshot* out, bool* guestEditing) {
    return ReadOpenSyncRemoteGuestLobbyProfileAt(0u, out, guestEditing);
}

bool ReadOpenSyncRemoteLobbyProfileByUid(unsigned uidLo, unsigned uidHi, PeerAiProfileSnapshot* out,
                                         bool* editing) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadRemoteLobbyProfileByUid(uidLo, uidHi, out, editing);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadOpenSyncRemoteGuestLobbyProfileAt(unsigned guestIndex,
                                           PeerAiProfileSnapshot* out,
                                           bool* guestEditing) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadRemoteGuestLobbyProfileAt(guestIndex, out, guestEditing);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadOpenSyncRemoteHostLobbyProfile(PeerAiProfileSnapshot* out, bool* hostEditing) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadRemoteHostLobbyProfile(out, hostEditing);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}

bool ReadOpenSyncRemoteHostLobbySlots(HostLobbySlotsSnapshot* out) {
    EnsureSyncLock();
    EnterCriticalSection(&g_syncLock);
    const bool ok = g_syncState.ReadRemoteHostLobbySlots(out);
    LeaveCriticalSection(&g_syncLock);
    return ok;
}
#else
bool OpenPartySyncPinsOk(unsigned) { return false; }
bool InstallOpenPartySyncHook(unsigned, const OpenPartySyncRuntimePorts&) { return false; }
bool RestoreOpenPartySyncHook() { return true; }
bool IsOpenPartySyncInstalled() { return false; }
void TickOpenPartySync(unsigned) {}
bool BeginHostOpenSync(unsigned, const SyncSnapshotPayload&) { return false; }
bool BeginHostOpenSyncV3(unsigned, const SyncSnapshotV3Payload&) { return false; }
void CancelHostOpenSync(unsigned) {}
HostSyncStatus HostOpenSyncStatus() { return HostSyncStatus::Idle; }
void ClearGuestOpenSession() {}
void NotifyOpenMatchStopped(unsigned) {}
bool MarkInviteLinkSharedForActiveParty(unsigned) { return false; }
bool NativeSetHostRelicPlatformLobbyId(unsigned, uint32_t, uint32_t, uint32_t) { return false; }
bool EvaluateAndRotateSharedInviteLobby(bool, bool, bool, int, int, bool, unsigned) { return false; }
bool HasActiveGuestOpenSession() { return false; }
bool ReadActiveGuestOpenSession(LssSessionStateV1*) { return false; }
bool ReadActiveGuestOpenAiPaint(unsigned, LssFrozenAiPaintV1*) { return false; }
bool ReadActiveGuestOpenRandomPaint(unsigned, unsigned, LssFrozenRandomPaintV1*) { return false; }
int ReadActiveGuestOpenHostBank(LssFrozenHostProfileBankV1*) {
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
}
bool ReadActiveGuestOpenHostPaint(const LssSessionStateV1&, lss::LocalHostPaint*) { return false; }
int ReadActiveOpenGuestBank(LssFrozenHostProfileBankV1*) {
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
}
int ReadActiveOpenGuestBankAt(unsigned, LssFrozenHostProfileBankV1*) {
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
}
int ReadActiveLocalGuestBank(LssFrozenHostProfileBankV1*) {
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
}
bool ReadActiveOpenGuestPaint(const LssSessionStateV1&, lss::LocalHostPaint*) { return false; }
bool ReadActiveOpenGuestPaintAt(unsigned, const LssSessionStateV1&, lss::LocalHostPaint*) { return false; }
bool ReadActiveOpenOrigAiSlot(unsigned*) { return false; }
bool ReadAckedGuestOpenUid(unsigned*, unsigned*) { return false; }
bool ReadAckedGuestOpenUids(unsigned[kMaxSyncedGuests], unsigned[kMaxSyncedGuests], unsigned*) {
    return false;
}
bool ReadActiveOpenTwoHumanHeroes(ActiveTwoHumanHeroes*) { return false; }
bool ReadActiveOpenMultiHumanHeroes(ActiveMultiHumanHeroes*) { return false; }
bool ReadActiveOpenSyncV3Payload(SyncSnapshotV3Payload*) { return false; }
void SetOpenSyncHostLobbyMode(unsigned, unsigned) {}
void SetOpenSyncLocalProductId(unsigned) {}
lss::GuestModCompatStatus QueryHostGuestModCompat(bool* guestEditing) {
    if (guestEditing) *guestEditing = false;
    return lss::GuestModCompatStatus::None;
}
void QueryHostGuestModCompatList(lss::GuestModCompatStatus compats[kMaxSyncedGuests],
                                 bool editing[kMaxSyncedGuests],
                                 unsigned* countOut) {
    if (countOut) *countOut = 0u;
    for (unsigned g = 0u; g < kMaxSyncedGuests; ++g) {
        if (compats) compats[g] = lss::GuestModCompatStatus::None;
        if (editing) editing[g] = false;
    }
}
bool QueryGuestHostHelloMode(unsigned*, lss::GuestModCompatStatus*) { return false; }
void SetOpenSyncLocalLobbyProfile(unsigned, const PeerAiProfileSnapshot&, bool) {}
void SetOpenSyncHostLobbySlots(unsigned, const HostLobbySlotsSnapshot&) {}
bool ReadOpenSyncRemoteGuestLobbyProfile(PeerAiProfileSnapshot*, bool* guestEditing) {
    if (guestEditing) *guestEditing = false;
    return false;
}
bool ReadOpenSyncRemoteGuestLobbyProfileAt(unsigned, PeerAiProfileSnapshot*, bool* guestEditing) {
    if (guestEditing) *guestEditing = false;
    return false;
}
bool ReadOpenSyncRemoteLobbyProfileByUid(unsigned, unsigned, PeerAiProfileSnapshot*, bool* editing) {
    if (editing) *editing = false;
    return false;
}
bool ReadOpenSyncRemoteHostLobbyProfile(PeerAiProfileSnapshot*, bool* hostEditing) {
    if (hostEditing) *hostEditing = false;
    return false;
}
bool ReadOpenSyncRemoteHostLobbySlots(HostLobbySlotsSnapshot*) { return false; }
#endif

} // namespace lss::open_sync
