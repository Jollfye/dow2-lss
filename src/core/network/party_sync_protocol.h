#ifndef LSS_CORE_NETWORK_PARTY_SYNC_PROTOCOL_H
#define LSS_CORE_NETWORK_PARTY_SYNC_PROTOCOL_H

#include <cstring>
#include <stddef.h>
#include <stdint.h>

#include "../model/heroes/hero_identity.h"
#include "../model/rules/session_rules.h"
#include "../session/profiles/frozen_host_profile.h"
#include "../session/profiles/frozen_paint.h"
#include "../session/profiles/frozen_random_paint.h"
#include "../session/session_state.h"
#include "../version/product_version.h"

namespace lss::open_sync {

inline constexpr uint8_t kChannelOpenSync = 0x55u;
inline constexpr uint8_t kOpSyncSnapshot = 0xA1u;
inline constexpr uint8_t kOpSyncAck = 0xA2u;
inline constexpr uint8_t kOpSyncCancel = 0xA3u;
inline constexpr uint8_t kOpHello = 0xA4u;
inline constexpr uint8_t kOpHelloAck = 0xA5u;

inline constexpr uint8_t kSyncVersion = 1u;
inline constexpr uint8_t kSyncVersionV3 = 3u;
inline constexpr size_t kSyncHeaderBytes = 40u;
inline constexpr size_t kHelloBodyBytes = 12u;
inline constexpr size_t kMaxWirePacketBytes = 8192u;
inline constexpr size_t kMaxCompactPacketBytes = 1536u;
inline constexpr unsigned kMaxSyncedGuests = 2u;
inline constexpr unsigned kMaxSyncedHeroCount = 16u;
inline constexpr size_t kCompactArenaKeyMax = 64u;

inline constexpr uint16_t kHelloFlagHasProfileBank = 1u;
inline constexpr uint16_t kHelloFlagHasPaint = 2u;
inline constexpr uint16_t kHelloFlagHasHostSlots = 4u;
inline constexpr uint16_t kHelloFlagHasSelectedHero = 8u;
inline constexpr uint8_t kHelloFlagHasPalette = 16u;
inline constexpr uint8_t kHelloFlagHasGuestProfiles = 32u;
inline constexpr uint8_t kHelloFlagHasInviteLobbyId = 64u;

inline constexpr uint8_t kFlagHasCustomPaint = 1u;
inline constexpr uint8_t kFlagHasRandomPaint = 2u;
inline constexpr uint8_t kFlagHasHostBank = 4u;
inline constexpr uint8_t kFlagHasHostPaint = 8u;
inline constexpr uint8_t kFlagHasGuestBank = 16u;
inline constexpr uint8_t kFlagHasGuestPaint = 32u;
inline constexpr uint8_t kFlagHasHumanHeroes = 64u;
inline constexpr uint8_t kFlagHasCustomPalette = 128u;

inline constexpr uint8_t kV3FlagHasCustomAiPaint = 1u;
inline constexpr uint8_t kV3FlagHasRandomAiPaint = 2u;
inline constexpr uint8_t kV3FlagHasArenaKey = 4u;
inline constexpr uint8_t kV3FlagHasCustomPalette = 8u;
inline constexpr uint8_t kV3FlagLobbyHumanPalettes = 16u;

struct HelloPayload {
    uint8_t protoVersion;
    uint8_t productId;
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    uint8_t globalMode;
    uint8_t peerEditing;
    uint16_t flags;
};

struct HostLobbySlotEntry {
    uint8_t kind;        // LSS_SLOT_EMPTY / AI_RANDOM / AI_CUSTOM / OPEN
    uint8_t level;       // 0 or 1..20
    uint8_t heroIndex;   // 0..lss::kHeroCount-1 or 0xFF if unset
    uint8_t gearCount;   // 0..LSS_FROZEN_HOST_GEAR_MAX (7)
    uint8_t hasCells;    // 0 or 1
    uint8_t customReady; // 0 or 1
    uint16_t gear[LSS_FROZEN_HOST_GEAR_MAX];
    uint8_t cells[LSS_FROZEN_HOST_GEAR_MAX];
};

inline bool operator==(const HostLobbySlotEntry& a, const HostLobbySlotEntry& b) {
    if (a.kind != b.kind || a.level != b.level || a.heroIndex != b.heroIndex ||
        a.gearCount != b.gearCount || a.hasCells != b.hasCells ||
        a.customReady != b.customReady) {
        return false;
    }
    for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i) {
        if (a.gear[i] != b.gear[i] || a.cells[i] != b.cells[i]) {
            return false;
        }
    }
    return true;
}

struct HostLobbySlotsSnapshot {
    bool valid;
    HostLobbySlotEntry slots[2];
};

struct PeerAiProfileEntry {
    bool valid;
    unsigned level;
    unsigned gearCount;
    unsigned gear[LSS_FROZEN_HOST_GEAR_MAX];
    bool hasCells;
    unsigned cells[LSS_FROZEN_HOST_GEAR_MAX];
};

inline bool operator==(const PeerAiProfileEntry& a, const PeerAiProfileEntry& b) {
    if (a.valid != b.valid || a.level != b.level || a.gearCount != b.gearCount ||
        a.hasCells != b.hasCells) {
        return false;
    }
    for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i) {
        if (a.gear[i] != b.gear[i] || a.cells[i] != b.cells[i]) {
            return false;
        }
    }
    return true;
}

struct PeerAiProfileSnapshot {
    bool valid;
    unsigned revision;
    PeerAiProfileEntry heroes[kMaxSyncedHeroCount];
    bool hasPaint;
    lss::LocalHostPaint paint;
    bool hasSelectedHero;
    uint8_t selectedHeroIndex;
};

inline bool operator==(const PeerAiProfileSnapshot& a, const PeerAiProfileSnapshot& b) {
    if (a.valid != b.valid || a.revision != b.revision || a.hasPaint != b.hasPaint ||
        a.paint.hero_id != b.paint.hero_id ||
        std::memcmp(a.paint.chapter_key, b.paint.chapter_key, sizeof(a.paint.chapter_key)) != 0 ||
        std::memcmp(&a.paint.palette, &b.paint.palette, sizeof(a.paint.palette)) != 0 ||
        a.hasSelectedHero != b.hasSelectedHero ||
        a.selectedHeroIndex != b.selectedHeroIndex) {
        return false;
    }
    for (unsigned i = 0u; i < kMaxSyncedHeroCount; ++i) {
        if (!(a.heroes[i] == b.heroes[i])) {
            return false;
        }
    }
    return true;
}

struct SyncedLoadoutItem {
    uint32_t itemId;
    uint8_t cellIndex;
};

struct CompactLobbySlot {
    uint8_t kind;        // LSS_SLOT_*
    uint8_t level;       // 0 or 1..20
    uint8_t heroIndex;   // 0..lss::kHeroCount-1 or 0xFF
    uint8_t gearCount;   // 0..LSS_FROZEN_HOST_GEAR_MAX (7)
    uint8_t hasCells;    // 0 or 1
    uint8_t customReady; // 0 or 1
    SyncedLoadoutItem items[LSS_FROZEN_HOST_GEAR_MAX];
};

struct CompactPeerSlot {
    uint8_t occupied;    // 0 or 1
    uint8_t worldSlot;   // 1..3
    uint8_t heroIndex;   // 0..lss::kHeroCount-1 or 0xFF
    uint8_t level;       // 1..20
    uint8_t gearCount;   // 0..LSS_FROZEN_HOST_GEAR_MAX (7)
    uint8_t hasCells;    // 0 or 1
    uint8_t hasPaint;    // 0 or 1
    uint32_t uidLo;
    uint32_t uidHi;
    uint32_t revision;
    SyncedLoadoutItem items[LSS_FROZEN_HOST_GEAR_MAX];
    char chapterKey[LSS_FROZEN_AI_PAINT_KEY_CAP];
    LssArmyPainterPalette palette;
};

struct PartyGuestLobbyProfiles {
    unsigned count;
    bool editing[kMaxSyncedGuests];
    CompactPeerSlot slots[kMaxSyncedGuests];
};

struct WirePacketHeader {
    uint8_t opcode;
    uint8_t version;
    uint8_t flags;
    uint8_t origAiSlot;
    uint32_t partyUidLo;
    uint32_t partyUidHi;
    uint32_t senderUidLo;
    uint32_t senderUidHi;
    uint32_t generation;
    uint32_t freezeGeneration;
    uint32_t payloadLen;
    uint32_t crc32;
};

struct SyncSnapshotPayload {
    LssSessionStateV1 session;
    unsigned origAiSlot;
    bool hasCustomPaint;
    LssFrozenAiPaintV1 customPaint;
    bool hasRandomPaint;
    LssFrozenRandomPaintV1 randomPaints[LSS_FROZEN_RANDOM_HERO_COUNT];
    bool hasHostBank;
    LssFrozenHostProfileBankV1 hostBank;
    bool hasHostPaint;
    lss::LocalHostPaint hostPaint;
    bool hasGuestBank;
    LssFrozenHostProfileBankV1 guestBank;
    bool hasGuestPaint;
    lss::LocalHostPaint guestPaint;
    bool hasHumanHeroes;
    uint8_t hostHeroIndex;
    uint8_t guestHeroIndex;
};

struct SyncSnapshotV3Payload {
    LssSessionStateV1 session;
    uint8_t origAiSlot;
    uint8_t guestCount; // 1..kMaxSyncedGuests
    CompactPeerSlot hostSlot;
    CompactPeerSlot guestSlots[kMaxSyncedGuests];
    bool hasArenaKey;
    char arenaKey[kCompactArenaKeyMax];
    bool hasCustomPaint;
    LssFrozenAiPaintV1 customPaint;
    bool hasRandomPaint;
    LssFrozenRandomPaintV1 randomPaints[LSS_FROZEN_RANDOM_HERO_COUNT];
};

struct ActiveTwoHumanHeroes {
    uint8_t hostHeroIndex;
    uint8_t guestHeroIndex;
    uint32_t hostUidLo;
    uint32_t hostUidHi;
    uint32_t guestUidLo;
    uint32_t guestUidHi;
};

struct ActiveMultiHumanHeroes {
    uint8_t guestCount; // 1..kMaxSyncedGuests
    uint8_t hostHeroIndex;
    uint8_t guestHeroIndex[kMaxSyncedGuests];
    uint32_t hostUidLo;
    uint32_t hostUidHi;
    uint32_t guestUidLo[kMaxSyncedGuests];
    uint32_t guestUidHi[kMaxSyncedGuests];
};

// Pure protocol normalization and compatibility helpers.
unsigned PeerProfileHeroCountForProduct(uint8_t productId);
bool IsValidAccountUid(unsigned lo, unsigned hi);
bool HostLobbySlotsValid(const HostLobbySlotsSnapshot& slots);
HostLobbySlotsSnapshot NormalizeHostLobbySlots(const HostLobbySlotsSnapshot& in);
bool HostLobbySlotsEqual(const HostLobbySlotsSnapshot& a, const HostLobbySlotsSnapshot& b);
PeerAiProfileSnapshot NormalizePeerAiProfile(const PeerAiProfileSnapshot& in);
bool PeerAiProfilesEqual(const PeerAiProfileSnapshot& a, const PeerAiProfileSnapshot& b);
bool PeerPaintsEqual(const lss::LocalHostPaint& a, const lss::LocalHostPaint& b);
bool ValidateFrozenHostPaintPayload(const lss::LocalHostPaint& paint);
bool ValidatePayloadForHost(const SyncSnapshotPayload& p);
bool ValidateSnapshotV3Payload(const SyncSnapshotV3Payload& p);

lss::GuestModCompatStatus ComparePeerHelloCompat(
    const HelloPayload& remote,
    unsigned localProductId = lss::version::kLocalProductId,
    unsigned expectedProtoVersion = lss::version::kProductProtoV2);

// Pure wire codecs (unit-testable offline).
uint32_t ComputeCrc32(const uint8_t* data, size_t size, uint32_t seed = 0u);
size_t EncodeHelloPacket(uint8_t opcode, const HelloPayload& payload,
                         uint32_t partyUidLo, uint32_t partyUidHi,
                         uint32_t senderUidLo, uint32_t senderUidHi,
                         uint8_t* out, size_t outCap);
bool DecodeHelloPacket(const uint8_t* data, size_t size, WirePacketHeader* hdrOut,
                       HelloPayload* out);
size_t EncodeHelloWithProfilePacket(uint8_t opcode, const HelloPayload& payload,
                                    const PeerAiProfileSnapshot* profile,
                                    uint32_t partyUidLo, uint32_t partyUidHi,
                                    uint32_t senderUidLo, uint32_t senderUidHi,
                                    uint8_t* out, size_t outCap,
                                    const HostLobbySlotsSnapshot* hostSlots = nullptr,
                                    const PartyGuestLobbyProfiles* guests = nullptr,
                                    uint32_t updateNumber = 0u, uint32_t freezeGeneration = 0u,
                                    uint32_t hostInviteLobbyId = 0u);
bool DecodeHelloWithProfilePacket(const uint8_t* data, size_t size, WirePacketHeader* hdrOut,
                                  HelloPayload* out, PeerAiProfileSnapshot* profileOut,
                                  HostLobbySlotsSnapshot* hostSlotsOut = nullptr,
                                  PartyGuestLobbyProfiles* guestsOut = nullptr,
                                  uint32_t* hostInviteLobbyIdOut = nullptr);
bool BuildFrozenGuestBankFromLobbyProfile(const LssSessionStateV1& session,
                                          const PeerAiProfileSnapshot& src,
                                          LssFrozenHostProfileBankV1* out);
bool FillCompactPeerSlotFromLobbyProfile(uint8_t worldSlot,
                                         uint32_t uidLo,
                                         uint32_t uidHi,
                                         const PeerAiProfileSnapshot& src,
                                         CompactPeerSlot* out);
bool BuildFrozenBankFromCompactSlot(const LssSessionStateV1& session,
                                    const CompactPeerSlot& src,
                                    LssFrozenHostProfileBankV1* out);

size_t EncodeSnapshotPacket(const SyncSnapshotPayload& payload,
                            unsigned partyUidLo, unsigned partyUidHi,
                            unsigned senderUidLo, unsigned senderUidHi,
                            uint8_t* out, size_t capacity);
size_t EncodeSnapshotV3Packet(const SyncSnapshotV3Payload& payload,
                              unsigned partyUidLo, unsigned partyUidHi,
                              unsigned senderUidLo, unsigned senderUidHi,
                              uint8_t* out, size_t capacity, uint32_t lobbyPaletteUpdate = 0u);
size_t EncodeControlPacket(uint8_t opcode, unsigned origAiSlot,
                           unsigned partyUidLo, unsigned partyUidHi,
                           unsigned senderUidLo, unsigned senderUidHi,
                           unsigned generation, unsigned freezeGeneration,
                           uint8_t* out, size_t capacity);
bool DecodePacketHeader(const uint8_t* data, size_t size, WirePacketHeader* out);
bool DecodeSnapshotPacket(const uint8_t* data, size_t size,
                          WirePacketHeader* headerOut, SyncSnapshotPayload* payloadOut);
bool DecodeSnapshotV3Packet(const uint8_t* data, size_t size,
                            WirePacketHeader* headerOut, SyncSnapshotV3Payload* payloadOut,
                            uint32_t* lobbyPaletteUpdate = nullptr);

} // namespace lss::open_sync

#endif // LSS_CORE_NETWORK_PARTY_SYNC_PROTOCOL_H
