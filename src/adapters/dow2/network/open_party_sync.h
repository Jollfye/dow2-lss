#ifndef LSS_ADAPTERS_DOW2_NETWORK_OPEN_PARTY_SYNC_H
#define LSS_ADAPTERS_DOW2_NETWORK_OPEN_PARTY_SYNC_H

#include <stddef.h>
#include <stdint.h>

#include "../../../core/network/lobby_invite_link.h"
#include "../../../core/network/party_sync_protocol.h"
#include "../ui/lobby/controls/native_last_stand_lobby.h"

namespace lss::open_sync {

inline constexpr unsigned kArbiterOnMessageRva = 0x00049990u;
inline constexpr unsigned kArbiterOnMessageSteal = 6u;
inline constexpr unsigned kMessagingServiceOffset = 0x1AD8u;
inline constexpr unsigned kMessagingServiceVtableRva = 0x00CB15F4u;
inline constexpr unsigned kMessagingBroadcastRva = 0x002026B0u;
inline constexpr unsigned kMessagingSendToHostRva = 0x00202730u;
inline constexpr unsigned kRelicLinkManagerLockOffset = 0x010Cu;
inline constexpr unsigned kRelicLinkManagerLockBytes = 0x24u;
inline constexpr unsigned kAsyncJobDriverOffset = 0x0B10u;
inline constexpr unsigned kAsyncJobDriverBytes = 0x20u;
inline constexpr unsigned kAdvertisementServiceOffset = 0x16E8u;
inline constexpr unsigned kAdvertisementServiceVtableRva = 0x00CAF73Cu;
inline constexpr unsigned kAdvertisementUpdatePlatformLobbyIdVtableOff = 0x70u;
inline constexpr unsigned kUpdatePlatformLobbyIdAsyncRva = 0x001E7C20u;
inline constexpr unsigned kAsyncJobDriverStartDynamicRva = 0x00158E00u;

inline constexpr unsigned kOpenPartySyncStubOffset = 0x1800u;
inline constexpr unsigned kOpenPartySyncStubLength = 64u;
inline constexpr unsigned kOpenPartySyncStubCodeBytes = 33u;

inline constexpr uint32_t kRetransmitIntervalMs = 250u;
inline constexpr uint32_t kAckTimeoutMs = 5000u;
inline constexpr uint32_t kHelloRetransmitMs = 400u;
inline constexpr uint32_t kHelloMissingModTimeoutMs = 2800u;
inline constexpr uint32_t kHelloHeartbeatIntervalMs = 2000u;

enum class HostSyncStatus : unsigned {
    Idle = 0u,
    WaitingAck = 1u,
    Acked = 2u,
    TimedOut = 3u,
    Cancelled = 4u,
};

enum class HostInviteSyncAction : unsigned {
    kNone = 0u,
    kPauseZero = 1u,
    kUnpauseRestore = 2u,
    kRotatePermanent = 3u,
};

struct HostInviteSyncPorts {
    void* context = nullptr;
    bool (*setRelicPlatformLobbyId)(void* context, uint32_t partyUidLo, uint32_t partyUidHi,
                                    uint32_t platformLobbyId) = nullptr;
    bool (*rotateHostSteamLobby)(void* context) = nullptr;
};

struct GuestPeerState {
    bool present;
    uint32_t uidLo;
    uint32_t uidHi;
    bool helloAcked;
    lss::GuestModCompatStatus compat;
    bool editing;
    bool syncAcked;
    bool hasProfile;
    PeerAiProfileSnapshot profile;
    uint32_t profileUpdate;
};

struct WireTransportPorts {
    void* context;
    bool (*sendBroadcast)(void* context, const uint8_t* data, size_t size,
                          unsigned partyUidLo, unsigned partyUidHi);
    bool (*sendToHost)(void* context, const uint8_t* data, size_t size,
                       unsigned partyUidLo, unsigned partyUidHi);
    bool (*bindGuestMatchUid)(void* context, unsigned partyUidLo, unsigned partyUidHi);
    void (*restoreGuestMatchUid)(void* context, bool partyGone);
    void (*rotateHostSteamLobby)(void* context);
};

struct OpenPartySyncRuntimePorts {
    unsigned stubPageVa;
    unsigned stubPageBytes;
    void (*logLine)(const char* text);
};

unsigned BuildOpenPartySyncStub(unsigned char* out, unsigned capacity, unsigned stubVa,
                                unsigned handlerVa, unsigned resumeVa);

class OpenPartySyncState {
public:
    OpenPartySyncState() { Reset(); }

    void Reset();
    void ClearHostSync();
    void ClearGuestSession();
    void SetLocalProductId(unsigned productId);
    unsigned LocalProductId() const { return localProductId_; }

    bool BeginHostSync(const lss::dow2::NativeLastStandPartySnapshot& party,
                       const SyncSnapshotPayload& payload,
                       uint32_t nowMs,
                       const WireTransportPorts& ports);
    bool BeginHostSyncV3(const lss::dow2::NativeLastStandPartySnapshot& party,
                         const SyncSnapshotV3Payload& payload,
                         uint32_t nowMs,
                         const WireTransportPorts& ports);
    void CancelHostSync(const lss::dow2::NativeLastStandPartySnapshot& party,
                        const WireTransportPorts& ports);

    void Tick(const lss::dow2::NativeLastStandPartySnapshot& party,
              uint32_t nowMs,
              const WireTransportPorts& ports);
    void NotifyHostMatchStopped(const lss::dow2::NativeLastStandPartySnapshot& party,
                                const WireTransportPorts& ports);

    bool MarkInviteLinkSharedForActiveParty(const lss::dow2::NativeLastStandPartySnapshot& party);
    bool IsInviteLinkSharedForParty(const lss::dow2::NativeLastStandPartySnapshot& party) const;
    bool ShouldRotateSharedInviteLobby(const lss::dow2::NativeLastStandPartySnapshot& party,
                                       bool is_ai_mode,
                                       bool is_solo_mode,
                                       bool is_vanilla_or_fs_mode,
                                       int member_count,
                                       int open_slot_count,
                                       bool local_start_requested,
                                       unsigned* armedUidLoOut = nullptr,
                                       unsigned* armedUidHiOut = nullptr);
    void ClearInviteLinkSharedIfMatches(unsigned partyUidLo, unsigned partyUidHi);
    bool EvaluateAndRotateSharedInviteLobby(const lss::dow2::NativeLastStandPartySnapshot& party,
                                            bool is_ai_mode,
                                            bool is_solo_mode,
                                            bool is_vanilla_or_fs_mode,
                                            int member_count,
                                            int open_slot_count,
                                            bool local_start_requested,
                                            const WireTransportPorts& ports);
    HostInviteSyncAction EvaluateHostInviteSyncAction(
        const lss::dow2::NativeLastStandPartySnapshot& party,
        uint32_t originalLo32,
        bool is_ai_mode,
        bool is_solo_mode,
        bool is_vanilla_or_fs_mode,
        int member_count,
        int open_slot_count,
        bool local_start_requested);
    void CommitHostInviteSyncAction(const lss::dow2::NativeLastStandPartySnapshot& party,
                                    HostInviteSyncAction action,
                                    uint32_t originalLo32);
    bool ExecuteHostInviteSync(const lss::dow2::NativeLastStandPartySnapshot& party,
                               uint32_t originalLo32,
                               bool is_ai_mode,
                               bool is_solo_mode,
                               bool is_vanilla_or_fs_mode,
                               int member_count,
                               int open_slot_count,
                               bool local_start_requested,
                               const HostInviteSyncPorts& ports);
    bool IsInvitePausedForParty(const lss::dow2::NativeLastStandPartySnapshot& party) const;
    uint32_t InvitePausedOriginalLo32() const { return invitePausedOriginalLo32_; }

    bool OnWirePacket(const lss::dow2::NativeLastStandPartySnapshot& party,
                      unsigned envelopeSenderUidLo, unsigned envelopeSenderUidHi,
                      const uint8_t* data, size_t size,
                      uint32_t nowMs,
                      const WireTransportPorts& ports);

    HostSyncStatus Status() const { return hostStatus_; }
    unsigned HostSyncGeneration() const { return hostPayload_.session.generation; }
    unsigned HostSyncFreezeGeneration() const { return hostPayload_.session.freeze_generation; }
    unsigned HostRetransmitCount() const { return retransmitCount_; }
    const char* LastRefusal() const { return lastRefusal_; }
    bool ReadAckedGuestUid(unsigned* loOut, unsigned* hiOut) const;
    bool ReadAckedGuestUids(unsigned loOut[kMaxSyncedGuests],
                            unsigned hiOut[kMaxSyncedGuests],
                            unsigned* countOut) const;
    GuestPeerState GuestPeer(unsigned index) const {
        return index < kMaxSyncedGuests ? guestPeers_[index] : GuestPeerState{};
    }

    bool HasActiveGuestSession() const { return guestActive_; }
    bool ReadActiveGuestSession(LssSessionStateV1* out) const;
    bool ReadActiveGuestAiPaint(unsigned worldSlot, LssFrozenAiPaintV1* out) const;
    bool ReadActiveGuestRandomPaint(unsigned worldSlot, unsigned heroIndex,
                                    LssFrozenRandomPaintV1* out) const;
    int ReadActiveGuestHostBank(LssFrozenHostProfileBankV1* out) const;
    bool ReadActiveGuestHostPaint(const LssSessionStateV1& expected,
                                  lss::LocalHostPaint* out) const;
    int ReadActiveGuestBank(LssFrozenHostProfileBankV1* out) const;
    int ReadActiveGuestBankAt(unsigned guestIndex, LssFrozenHostProfileBankV1* out) const;
    int ReadActiveLocalGuestBank(LssFrozenHostProfileBankV1* out) const;
    bool ReadActiveGuestPaint(const LssSessionStateV1& expected,
                              lss::LocalHostPaint* out) const;
    bool ReadActiveGuestPaintAt(unsigned guestIndex,
                                const LssSessionStateV1& expected,
                                lss::LocalHostPaint* out) const;
    bool ReadActiveOrigAiSlot(unsigned* out) const;
    unsigned ActiveOrigAiSlot() const;
    bool ReadActiveTwoHumanHeroes(ActiveTwoHumanHeroes* out) const;
    bool ReadActiveMultiHumanHeroes(ActiveMultiHumanHeroes* out) const;
    bool ReadActiveV3Payload(SyncSnapshotV3Payload* out) const;

    void SetHostLobbyMode(unsigned globalMode);
    void SetHostShareableInviteLobbyId(uint32_t lobbyId);
    lss::GuestModCompatStatus HostGuestCompat(bool* guestEditing = nullptr) const;
    void HostGuestCompatList(lss::GuestModCompatStatus compats[kMaxSyncedGuests],
                             bool editing[kMaxSyncedGuests],
                             unsigned* countOut) const;
    bool HasHostHello() const { return hostHelloReceived_; }
    unsigned HostHelloGlobalMode() const { return hostHelloGlobalMode_; }
    lss::GuestModCompatStatus HostHelloCompat() const { return hostHelloCompat_; }
    bool QueryGuestHostInviteLobbyId(uint32_t* lobbyIdOut) const;
    unsigned HelloRetransmitCount() const { return helloRetransmitCount_; }
    bool SetLocalLobbyProfile(const PeerAiProfileSnapshot& profile, bool editing);
    bool SetHostLobbySlots(const HostLobbySlotsSnapshot& slots);
    bool ReadRemoteGuestLobbyProfile(PeerAiProfileSnapshot* out,
                                     bool* peerEditing = nullptr) const;
    bool ReadRemoteLobbyProfileByUid(unsigned uidLo, unsigned uidHi, PeerAiProfileSnapshot* out,
                                     bool* editing = nullptr) const;
    bool ReadRemoteGuestLobbyProfileAt(unsigned guestIndex,
                                       PeerAiProfileSnapshot* out,
                                       bool* peerEditing = nullptr) const;
    bool ReadRemoteHostLobbyProfile(PeerAiProfileSnapshot* out,
                                    bool* hostEditing = nullptr) const;
    bool ReadRemoteHostLobbySlots(HostLobbySlotsSnapshot* out) const;

private:
    bool ValidatePartyForHostSync(const lss::dow2::NativeLastStandPartySnapshot& party) const;
    bool MatchesActiveHostParty(const lss::dow2::NativeLastStandPartySnapshot& party) const;
    bool MatchesActiveGuestParty(const lss::dow2::NativeLastStandPartySnapshot& party) const;
    bool ConsumePendingHostSteamLobbyRotation(const lss::dow2::NativeLastStandPartySnapshot& party);
    void ClearInvitePauseState();
    void ClearInviteStartRotatedState();
    void ResetHelloState();
    bool ReconcileGuestPeers(const lss::dow2::NativeLastStandPartySnapshot& party, uint32_t nowMs);
    void SyncPrimaryGuestPeerFromHello();
    void SyncAggregateFromGuestPeers();
    int FindGuestPeerIndexForSender(const lss::dow2::NativeLastStandPartySnapshot& party,
                                    uint32_t hdrSenderLo, uint32_t hdrSenderHi,
                                    uint32_t envSenderLo, uint32_t envSenderHi) const;
    void TickHello(const lss::dow2::NativeLastStandPartySnapshot& party, uint32_t nowMs,
                   const WireTransportPorts& ports);
    bool HandleHelloPacket(const lss::dow2::NativeLastStandPartySnapshot& party,
                           uint32_t senderUidLo, uint32_t senderUidHi,
                           const uint8_t* data, size_t size, uint32_t nowMs,
                           const WireTransportPorts& ports);
    void SendHelloPacket(const lss::dow2::NativeLastStandPartySnapshot& party,
                         uint8_t opcode, uint32_t nowMs, const WireTransportPorts& ports);

    unsigned localProductId_ = lss::version::kLocalProductId;
    HostSyncStatus hostStatus_ = HostSyncStatus::Idle;
    unsigned hostPartyUidLo_ = 0u;
    unsigned hostPartyUidHi_ = 0u;
    bool hostSteamLobbyDirty_ = false;
    unsigned hostDirtyPartyUidLo_ = 0u;
    unsigned hostDirtyPartyUidHi_ = 0u;
    bool inviteLinkShared_ = false;
    unsigned inviteLinkSharedPartyUidLo_ = 0u;
    unsigned inviteLinkSharedPartyUidHi_ = 0u;
    bool invitePaused_ = false;
    uint32_t invitePausedPartyLo_ = 0u;
    uint32_t invitePausedPartyHi_ = 0u;
    uint32_t invitePausedOriginalLo32_ = 0u;
    bool inviteStartRotated_ = false;
    uint32_t inviteStartRotatedPartyLo_ = 0u;
    uint32_t inviteStartRotatedPartyHi_ = 0u;
    SyncSnapshotPayload hostPayload_ = {};
    bool hostUseV3_ = false;
    SyncSnapshotV3Payload hostV3Payload_ = {};
    uint8_t hostPacket_[kMaxWirePacketBytes] = {};
    size_t hostPacketLen_ = 0u;
    uint8_t hostPaletteRosterPacket_[kMaxWirePacketBytes] = {};
    size_t hostPaletteRosterBytes_ = 0u;
    bool BroadcastFrozenPackets(const WireTransportPorts& ports) const;
    uint32_t syncStartMs_ = 0u;
    uint32_t lastTxMs_ = 0u;
    unsigned retransmitCount_ = 0u;
    unsigned ackedGuestUidLo_ = 0u;
    unsigned ackedGuestUidHi_ = 0u;
    unsigned hostHumanUidLo_ = 0u;
    unsigned hostHumanUidHi_ = 0u;
    unsigned hostExpectedGuestUidLo_ = 0u;
    unsigned hostExpectedGuestUidHi_ = 0u;
    unsigned hostExpectedGuestCount_ = 0u;
    uint32_t hostExpectedGuestUidLos_[kMaxSyncedGuests] = {};
    uint32_t hostExpectedGuestUidHis_[kMaxSyncedGuests] = {};
    bool hostGuestAcked_[kMaxSyncedGuests] = {};

    WirePacketHeader lastGuestCountdown_ = {};
    bool guestActive_ = false;
    bool guestUseV3_ = false;
    unsigned guestLocalSlotIndex_ = 0u;
    unsigned guestPartyUidLo_ = 0u;
    unsigned guestPartyUidHi_ = 0u;
    unsigned guestHostUidLo_ = 0u;
    unsigned guestHostUidHi_ = 0u;
    unsigned guestHumanUidLo_ = 0u;
    unsigned guestHumanUidHi_ = 0u;
    SyncSnapshotPayload guestPayload_ = {};
    SyncSnapshotV3Payload guestV3Payload_ = {};

    bool helloActive_ = false;
    bool helloIsHost_ = false;
    unsigned helloPartyUidLo_ = 0u;
    unsigned helloPartyUidHi_ = 0u;
    unsigned helloPeerUidLo_ = 0u;
    unsigned helloPeerUidHi_ = 0u;
    uint32_t helloStartMs_ = 0u;
    uint32_t helloLastTxMs_ = 0u;
    unsigned helloRetransmitCount_ = 0u;
    unsigned hostLobbyMode_ = LSS_MODE_VANILLA;
    uint32_t hostShareableInviteLobbyId_ = 0u;
    bool helloAcked_ = false;
    lss::GuestModCompatStatus guestCompat_ = lss::GuestModCompatStatus::None;
    bool peerEditing_ = false;
    bool hostHelloReceived_ = false;
    unsigned hostHelloGlobalMode_ = LSS_MODE_VANILLA;
    lss::GuestModCompatStatus hostHelloCompat_ = lss::GuestModCompatStatus::None;
    uint32_t remoteHostInviteLobbyId_ = 0u;
    PeerAiProfileSnapshot localProfile_ = {};
    bool localEditing_ = false;
    HostLobbySlotsSnapshot localHostSlots_ = {};
    bool helloDirty_ = false;
    bool guestHelloAckDirty_ = false;
    bool hasRemoteGuestProfile_ = false;
    PeerAiProfileSnapshot remoteGuestProfile_ = {};
    bool hasRemoteHostProfile_ = false;
    PeerAiProfileSnapshot remoteHostProfile_ = {};
    bool remoteHostEditing_ = false;
    bool hasRemoteHostSlots_ = false;
    HostLobbySlotsSnapshot remoteHostSlots_ = {};
    GuestPeerState guestPeers_[kMaxSyncedGuests] = {};
    uint32_t guestFirstSeenMs_[kMaxSyncedGuests] = {};
    unsigned activeGuestCount_ = 0u;
    PartyGuestLobbyProfiles remoteGuestRoster_ = {};
    uint32_t lastHostUpdate_ = 0u;
    uint32_t lobbyFreezeGeneration_ = 0u;
    uint32_t lobbyLocalUidLo_ = 0u, lobbyLocalUidHi_ = 0u;
    uint32_t localProfileUpdate_ = 0u;
    bool RestoreLobbyPalettes(uint32_t update, const WirePacketHeader& header, SyncSnapshotV3Payload* payload) const;

    const char* lastRefusal_ = "none";
};

// Runtime integration points.
bool OpenPartySyncPinsOk(unsigned imageBase);
bool InstallOpenPartySyncHook(unsigned imageBase, const OpenPartySyncRuntimePorts& ports);
bool RestoreOpenPartySyncHook();
bool IsOpenPartySyncInstalled();
void TickOpenPartySync(unsigned imageBase);

bool BeginHostOpenSync(unsigned imageBase, const SyncSnapshotPayload& payload);
bool BeginHostOpenSyncV3(unsigned imageBase, const SyncSnapshotV3Payload& payload);
void CancelHostOpenSync(unsigned imageBase);
HostSyncStatus HostOpenSyncStatus();
void ClearGuestOpenSession();
void NotifyOpenMatchStopped(unsigned imageBase);
bool MarkInviteLinkSharedForActiveParty(unsigned imageBase = 0u);
bool NativeSetHostRelicPlatformLobbyId(unsigned imageBase,
                                       uint32_t partyUidLo,
                                       uint32_t partyUidHi,
                                       uint32_t platformLobbyId);
bool EvaluateAndRotateSharedInviteLobby(bool is_ai_mode,
                                        bool is_solo_mode,
                                        bool is_vanilla_or_fs_mode,
                                        int member_count,
                                        int open_slot_count,
                                        bool local_start_requested,
                                        unsigned imageBase = 0u);
void SetOpenSyncHostLobbyMode(unsigned imageBase, unsigned globalMode);
void SetOpenSyncHostShareableInviteLobbyId(unsigned imageBase, uint32_t lobbyId);
void SetOpenSyncLocalProductId(unsigned productId);
lss::GuestModCompatStatus QueryHostGuestModCompat(bool* guestEditing = nullptr);
void QueryHostGuestModCompatList(lss::GuestModCompatStatus compats[kMaxSyncedGuests],
                                 bool editing[kMaxSyncedGuests],
                                 unsigned* countOut);
bool QueryGuestHostHelloMode(unsigned* hostGlobalMode, lss::GuestModCompatStatus* hostCompat = nullptr);
bool QueryGuestHostInviteLobbyId(uint32_t* lobbyIdOut);
void SetOpenSyncLocalLobbyProfile(unsigned imageBase,
                                  const PeerAiProfileSnapshot& profile,
                                  bool editing);
void SetOpenSyncHostLobbySlots(unsigned imageBase, const HostLobbySlotsSnapshot& slots);
bool ReadOpenSyncRemoteGuestLobbyProfile(PeerAiProfileSnapshot* out,
                                         bool* guestEditing = nullptr);
bool ReadOpenSyncRemoteLobbyProfileByUid(unsigned uidLo, unsigned uidHi, PeerAiProfileSnapshot* out,
                                         bool* editing = nullptr);
bool ReadOpenSyncRemoteGuestLobbyProfileAt(unsigned guestIndex,
                                           PeerAiProfileSnapshot* out,
                                           bool* guestEditing = nullptr);
bool ReadOpenSyncRemoteHostLobbyProfile(PeerAiProfileSnapshot* out,
                                        bool* hostEditing = nullptr);
bool ReadOpenSyncRemoteHostLobbySlots(HostLobbySlotsSnapshot* out);

bool HasActiveGuestOpenSession();
bool ReadActiveGuestOpenSession(LssSessionStateV1* out);
bool ReadActiveGuestOpenAiPaint(unsigned worldSlot, LssFrozenAiPaintV1* out);
bool ReadActiveGuestOpenRandomPaint(unsigned worldSlot, unsigned heroIndex,
                                    LssFrozenRandomPaintV1* out);
int ReadActiveGuestOpenHostBank(LssFrozenHostProfileBankV1* out);
bool ReadActiveGuestOpenHostPaint(const LssSessionStateV1& expected,
                                  lss::LocalHostPaint* out);
int ReadActiveOpenGuestBank(LssFrozenHostProfileBankV1* out);
int ReadActiveOpenGuestBankAt(unsigned guestIndex, LssFrozenHostProfileBankV1* out);
int ReadActiveLocalGuestBank(LssFrozenHostProfileBankV1* out);
bool ReadActiveOpenGuestPaint(const LssSessionStateV1& expected,
                              lss::LocalHostPaint* out);
bool ReadActiveOpenGuestPaintAt(unsigned guestIndex,
                                const LssSessionStateV1& expected,
                                lss::LocalHostPaint* out);
bool ReadActiveOpenOrigAiSlot(unsigned* out);
bool ReadAckedGuestOpenUid(unsigned* loOut, unsigned* hiOut);
bool ReadAckedGuestOpenUids(unsigned loOut[kMaxSyncedGuests],
                            unsigned hiOut[kMaxSyncedGuests],
                            unsigned* countOut);
bool ReadActiveOpenTwoHumanHeroes(ActiveTwoHumanHeroes* out);
bool ReadActiveOpenMultiHumanHeroes(ActiveMultiHumanHeroes* out);
bool ReadActiveOpenSyncV3Payload(SyncSnapshotV3Payload* out);

} // namespace lss::open_sync

#endif // LSS_ADAPTERS_DOW2_NETWORK_OPEN_PARTY_SYNC_H
