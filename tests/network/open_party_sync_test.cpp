#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/network/open_party_sync.h"
#include "../../src/core/model/heroes/blueprint_identity.h"
#include "../../src/core/model/rules/last_stand_settings.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using lss::dow2::NativeLastStandPartySnapshot;
using lss::open_sync::ActiveMultiHumanHeroes;
using lss::open_sync::ActiveTwoHumanHeroes;
using lss::open_sync::ComparePeerHelloCompat;
using lss::open_sync::CompactPeerSlot;
using lss::open_sync::ComputeCrc32;
using lss::open_sync::DecodeHelloPacket;
using lss::open_sync::DecodeHelloWithProfilePacket;
using lss::open_sync::DecodePacketHeader;
using lss::open_sync::DecodeSnapshotPacket;
using lss::open_sync::DecodeSnapshotV3Packet;
using lss::open_sync::EncodeControlPacket;
using lss::open_sync::EncodeHelloPacket;
using lss::open_sync::EncodeHelloWithProfilePacket;
using lss::open_sync::EncodeSnapshotPacket;
using lss::open_sync::EncodeSnapshotV3Packet;
using lss::open_sync::FillCompactPeerSlotFromLobbyProfile;
using lss::open_sync::HelloPayload;
using lss::open_sync::HostInviteSyncAction;
using lss::open_sync::HostLobbySlotsSnapshot;
using lss::open_sync::HostSyncStatus;
using lss::open_sync::kFlagHasHumanHeroes;
using lss::open_sync::kHelloBodyBytes;
using lss::open_sync::kHelloFlagHasPaint;
using lss::open_sync::kHelloFlagHasProfileBank;
using lss::open_sync::kHelloFlagHasSelectedHero;
using lss::open_sync::kHelloFlagHasHostSlots;
using lss::open_sync::kHelloFlagHasInviteLobbyId;
using lss::open_sync::kHelloHeartbeatIntervalMs;
using lss::open_sync::kHelloMissingModTimeoutMs;
using lss::open_sync::kHelloRetransmitMs;
using lss::open_sync::kMaxCompactPacketBytes;
using lss::open_sync::kMaxSyncedGuests;
using lss::open_sync::kMaxWirePacketBytes;
using lss::open_sync::kOpHello;
using lss::open_sync::kOpHelloAck;
using lss::open_sync::kOpSyncAck;
using lss::open_sync::kOpSyncCancel;
using lss::open_sync::kOpSyncSnapshot;
using lss::open_sync::kOpenPartySyncStubCodeBytes;
using lss::open_sync::kOpenPartySyncStubLength;
using lss::open_sync::kSyncHeaderBytes;
using lss::open_sync::kSyncVersion;
using lss::open_sync::kSyncVersionV3;
using lss::open_sync::OpenPartySyncState;
using lss::open_sync::PartyGuestLobbyProfiles;
using lss::open_sync::PeerAiProfileEntry;
using lss::open_sync::PeerAiProfileSnapshot;
using lss::open_sync::PeerAiProfilesEqual;
using lss::open_sync::SyncSnapshotPayload;
using lss::open_sync::SyncSnapshotV3Payload;
using lss::open_sync::ValidateSnapshotV3Payload;
using lss::open_sync::WirePacketHeader;
using lss::open_sync::WireTransportPorts;
using lss::test::JsonEscape;

struct TestSink {
    bool allure = true;
    unsigned* checks = nullptr;
    unsigned* failures = nullptr;

    template <typename Fn>
    void step(std::string_view name, Fn&& fn) const {
        if (allure) {
            allure::step(name, std::forward<Fn>(fn));
        } else {
            fn();
        }
    }

    void attachJson(std::string_view name, std::string_view json) const {
        if (allure) {
            lss::test::AttachJson(name, json);
        }
    }

    void checkTrue(std::string_view label, bool cond) const {
        if (checks) {
            ++(*checks);
        }
        if (allure) {
            lss::test::CheckTrue(label, cond);
        } else if (!cond) {
            if (failures) {
                ++(*failures);
            }
            std::printf("FAIL: %.*s\n", static_cast<int>(label.size()), label.data());
        }
    }

    void checkFalse(std::string_view label, bool cond) const {
        checkTrue(label, !cond);
    }

    template <typename A, typename B>
    void checkEq(std::string_view label, const A& actual, const B& expected) const {
        if (checks) {
            ++(*checks);
        }
        if (allure) {
            lss::test::CheckEq(label, actual, expected);
        } else if (!(actual == expected)) {
            if (failures) {
                ++(*failures);
            }
            std::printf("FAIL: %.*s\n", static_cast<int>(label.size()), label.data());
        }
    }
};

const char* SlotKindName(unsigned kind) {
    switch (kind) {
    case LSS_SLOT_EMPTY: return "EMPTY";
    case LSS_SLOT_HUMAN: return "HUMAN";
    case LSS_SLOT_AI_RANDOM: return "AI_RANDOM";
    case LSS_SLOT_AI_CUSTOM: return "AI_CUSTOM";
    case LSS_SLOT_OPEN: return "OPEN";
    default: return "UNKNOWN";
    }
}

const char* ProductName(unsigned productId) {
    switch (productId) {
    case lss::version::kProductLss: return "LSS";
    case lss::version::kProductLssFs: return "LSSFS";
    case lss::version::kProductThirdVariant: return "ThirdVariant";
    default: return "Unknown";
    }
}

const char* CompatName(lss::GuestModCompatStatus status) {
    switch (status) {
    case lss::GuestModCompatStatus::None: return "None";
    case lss::GuestModCompatStatus::Checking: return "Checking";
    case lss::GuestModCompatStatus::MissingMod: return "MissingMod";
    case lss::GuestModCompatStatus::VersionOlder: return "VersionOlder";
    case lss::GuestModCompatStatus::VersionNewer: return "VersionNewer";
    case lss::GuestModCompatStatus::DifferentMod: return "DifferentMod";
    case lss::GuestModCompatStatus::Compatible: return "Compatible";
    default: return "Unknown";
    }
}

void WriteLe32(uint8_t* dst, size_t offset, uint32_t value) {
    dst[offset + 0u] = static_cast<uint8_t>(value & 0xFFu);
    dst[offset + 1u] = static_cast<uint8_t>((value >> 8u) & 0xFFu);
    dst[offset + 2u] = static_cast<uint8_t>((value >> 16u) & 0xFFu);
    dst[offset + 3u] = static_cast<uint8_t>((value >> 24u) & 0xFFu);
}

void RecomputeWireCrc(uint8_t* packet, size_t totalLen) {
    if (!packet || totalLen < kSyncHeaderBytes) {
        return;
    }
    const uint32_t payloadLen = static_cast<uint32_t>(totalLen - kSyncHeaderBytes);
    WriteLe32(packet, 32u, payloadLen);
    uint32_t crc = ComputeCrc32(packet, 36u, 0u);
    if (payloadLen > 0u) {
        crc = ComputeCrc32(packet + kSyncHeaderBytes, payloadLen, crc);
    }
    WriteLe32(packet, 36u, crc);
}

NativeLastStandPartySnapshot MakeParty(bool isHost, unsigned memberCount,
                                       unsigned uidLo = 0x12345678u, unsigned uidHi = 0x9ABCDEF0u) {
    NativeLastStandPartySnapshot party = {};
    party.serviceValid = true;
    party.hasParty = memberCount > 0u;
    party.localIsHost = isHost;
    party.state = party.hasParty ? 3u : 0u;
    party.partyUidLo = uidLo;
    party.partyUidHi = uidHi;
    party.partyRecordCount = party.hasParty ? 1u : 0u;
    party.memberCount = memberCount;
    static const unsigned kUids[3] = {0x9C4132u, 0xB1F5EAu, 0x9C4134u};
    for (unsigned i = 0u; i < memberCount && i < 3u; ++i) {
        party.members[i].uidLo = kUids[i];
        party.members[i].uidHi = 0u;
        party.members[i].ready = true;
    }
    return party;
}

SyncSnapshotPayload MakePayload(unsigned secondKind, unsigned origAiSlot, unsigned generation) {
    SyncSnapshotPayload p = {};
    p.origAiSlot = origAiSlot;
    p.session.abi_version = LSS_SESSION_STATE_ABI_V1;
    p.session.struct_size = sizeof(p.session);
    p.session.phase = LSS_SESSION_FROZEN;
    p.session.start_kind = LSS_START_LOCAL;
    p.session.global_mode = LSS_MODE_AI;
    p.session.legacy_mode = 2u;
    p.session.generation = generation;
    p.session.freeze_generation = generation;
    p.session.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    p.session.slots[0].kind = LSS_SLOT_HUMAN;
    p.session.slots[0].fields = LSS_SLOT_HAS_KIND;

    p.session.slots[1].kind = secondKind;
    p.session.slots[1].fields = LSS_SLOT_HAS_KIND;
    if (secondKind == LSS_SLOT_AI_RANDOM) {
        p.session.slots[1].fields |= LSS_SLOT_HAS_LEVEL;
        p.session.slots[1].level = 14u;
        p.hasRandomPaint = true;
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
            LssFrozenRandomPaintV1& rp = p.randomPaints[h];
            rp.abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
            rp.struct_size = sizeof(rp);
            rp.generation = generation;
            rp.freeze_generation = generation;
            rp.world_slot = 3u;
            rp.hero_index = h;
            rp.valid = (h % 2u == 0u) ? 1u : 0u;
            rp.race = 1u;
            rp.ordinal = 10u + h;
            rp.definition = 200u + h;
            if (rp.valid) {
                std::strcpy(rp.chapter_key, "Space_Marines_Blood_Ravens");
            }
        }
    } else if (secondKind == LSS_SLOT_AI_CUSTOM) {
        p.session.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
        p.session.slots[1].fields |=
            LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        p.session.slots[1].level = 20u;
        p.session.slots[1].gear_count = 3u;
        std::strcpy(p.session.slots[1].hero, "farseer");
        p.session.slots[1].gear[0] = 11u;
        p.session.slots[1].gear[1] = 22u;
        p.session.slots[1].gear[2] = 33u;

        p.hasCustomPaint = true;
        p.customPaint.abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
        p.customPaint.struct_size = sizeof(p.customPaint);
        p.customPaint.generation = generation;
        p.customPaint.freeze_generation = generation;
        p.customPaint.world_slot = 3u;
        p.customPaint.kind = LSS_SLOT_AI_CUSTOM;
        p.customPaint.has_paint = 1u;
        p.customPaint.race = 2u;
        p.customPaint.ordinal = 7u;
        p.customPaint.definition = 99u;
        std::strcpy(p.customPaint.hero, "farseer");
        std::strcpy(p.customPaint.chapter_key, "Eldar_Ulthwe");

        p.hasHostBank = true;
        p.hostBank.abi_version = LSS_FROZEN_HOST_BANK_ABI_V1;
        p.hostBank.struct_size = sizeof(p.hostBank);
        p.hostBank.generation = generation;
        p.hostBank.freeze_generation = generation;
        p.hostBank.global_mode = LSS_MODE_AI;
        p.hostBank.configuration_revision = 42u;
        for (unsigned m = 0u; m < 2u; ++m) {
            for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
                LssFrozenHostProfileEntryV1& e = p.hostBank.profiles[m][h];
                e.state = LSS_FROZEN_HOST_ENTRY_ABSENT;
                e.origin = lss::CONFIG_ORIGIN_ABSENT;
                e.profile.abi_version = LSS_FROZEN_HOST_PROFILE_ABI_V1;
                e.profile.struct_size = sizeof(e.profile);
                e.profile.generation = generation;
                e.profile.freeze_generation = generation;
                e.profile.global_mode = (m == 0u) ? LSS_MODE_SOLO : LSS_MODE_AI;
                e.profile.target = LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1;
                e.profile.hero_id = h;
                e.profile.configuration_revision = 42u;
            }
        }
        LssFrozenHostProfileEntryV1& activeHost = p.hostBank.profiles[1][lss::HERO_CAPTAIN];
        activeHost.state = LSS_FROZEN_HOST_ENTRY_VALID;
        activeHost.origin = lss::CONFIG_ORIGIN_VALID;
        activeHost.profile.profile_present = 1u;
        activeHost.profile.level = 17u;
        activeHost.profile.gear_count = 2u;
        activeHost.profile.has_cells = 1u;
        activeHost.profile.gear[0] = 63u;
        activeHost.profile.gear[1] = 65u;
        activeHost.profile.cells[0] = 3u;
        activeHost.profile.cells[1] = 4u;

        p.hasHostPaint = true;
        p.hostPaint.hero_id = lss::HERO_CAPTAIN;
        std::strcpy(p.hostPaint.chapter_key, "Space_Marines_Ultramarines");
    }
    return p;
}

PeerAiProfileSnapshot MakePeerProfile(unsigned revision, unsigned captainLevel,
                                      unsigned farseerLevel, const char* paintChapter) {
    PeerAiProfileSnapshot p = {};
    p.valid = true;
    p.revision = revision;
    if (captainLevel > 0u) {
        auto& e = p.heroes[lss::HERO_CAPTAIN];
        e.valid = true;
        e.level = captainLevel;
        e.gearCount = 2u;
        e.gear[0] = 63u;
        e.gear[1] = 65u;
        e.hasCells = true;
        e.cells[0] = 1u;
        e.cells[1] = 4u;
    }
    if (farseerLevel > 0u) {
        auto& e = p.heroes[lss::HERO_FARSEER];
        e.valid = true;
        e.level = farseerLevel;
        e.gearCount = 1u;
        e.gear[0] = 1u;
        e.hasCells = true;
        e.cells[0] = 2u;
    }
    if (paintChapter && paintChapter[0]) {
        p.hasPaint = true;
        p.paint.hero_id = lss::HERO_FARSEER;
        std::strcpy(p.paint.chapter_key, paintChapter);
    }
    return p;
}

struct WireLog {
    struct Frame {
        bool toHost = false;
        unsigned partyUidLo = 0u;
        unsigned partyUidHi = 0u;
        std::vector<uint8_t> bytes;
    };
    std::vector<Frame> sent;
    bool failBroadcast = false;
    bool failSendToHost = false;
    bool failNextBind = false;
    unsigned bindCalls = 0u;
    unsigned restoreCalls = 0u;
    unsigned rotateCalls = 0u;
    unsigned boundUidLo = 0u;
    unsigned boundUidHi = 0u;
    bool miBound = false;
    bool bindSeenBeforeAck = false;
    bool lastRestorePartyGone = false;

    static bool SendBroadcast(void* ctx, const uint8_t* data, size_t size,
                              unsigned partyUidLo, unsigned partyUidHi) {
        auto* self = static_cast<WireLog*>(ctx);
        if (self->failBroadcast) {
            return false;
        }
        self->sent.push_back({false, partyUidLo, partyUidHi, std::vector<uint8_t>(data, data + size)});
        return true;
    }

    static bool SendToHost(void* ctx, const uint8_t* data, size_t size,
                           unsigned partyUidLo, unsigned partyUidHi) {
        auto* self = static_cast<WireLog*>(ctx);
        if (self->failSendToHost) {
            return false;
        }
        if (size > 0u && data[0] == kOpSyncAck && self->miBound) {
            self->bindSeenBeforeAck = true;
        }
        self->sent.push_back({true, partyUidLo, partyUidHi, std::vector<uint8_t>(data, data + size)});
        return true;
    }

    static bool BindGuestMatchUid(void* ctx, unsigned partyUidLo, unsigned partyUidHi) {
        auto* self = static_cast<WireLog*>(ctx);
        ++self->bindCalls;
        if (self->failNextBind) {
            self->failNextBind = false;
            return false;
        }
        self->boundUidLo = partyUidLo;
        self->boundUidHi = partyUidHi;
        self->miBound = true;
        return true;
    }

    static void RestoreGuestMatchUid(void* ctx, bool partyGone) {
        auto* self = static_cast<WireLog*>(ctx);
        ++self->restoreCalls;
        self->lastRestorePartyGone = partyGone;
        self->boundUidLo = 0u;
        self->boundUidHi = 0u;
        self->miBound = false;
    }

    static void RotateHostSteamLobby(void* ctx) {
        auto* self = static_cast<WireLog*>(ctx);
        ++self->rotateCalls;
    }

    WireTransportPorts Ports() {
        return {this, &WireLog::SendBroadcast, &WireLog::SendToHost,
                &WireLog::BindGuestMatchUid, &WireLog::RestoreGuestMatchUid,
                &WireLog::RotateHostSteamLobby};
    }
};

WireTransportPorts AppearancePorts(WireLog& log) {
    WireTransportPorts ports = {};
    ports.context = &log;
    ports.sendBroadcast = &WireLog::SendBroadcast;
    ports.sendToHost = &WireLog::SendToHost;
    return ports;
}

PeerAiProfileSnapshot PaletteFixtureGuestProfile() {
    PeerAiProfileSnapshot profile = {};
    profile.valid = true;
    profile.revision = 7u;
    profile.hasSelectedHero = true;
    profile.selectedHeroIndex = lss::HERO_FARSEER;
    profile.heroes[lss::HERO_FARSEER].valid = true;
    profile.heroes[lss::HERO_FARSEER].level = 15u;
    return profile;
}

SyncSnapshotPayload CaptainWithCustomPalette(bool finalStand) {
    auto payload = MakePayload(LSS_SLOT_AI_CUSTOM, 0u, 101u);
    auto& slot = payload.session.slots[1];
    const char* hero = finalStand ? "tactical_marine_hero" : lss::HeroToken(lss::HERO_CAPTAIN);
    std::strcpy(slot.hero, hero);
    std::memset(slot.gear, 0, sizeof(slot.gear));
    slot.gear_count = 1u;
    slot.gear[0] = finalStand ? 139u : 89u;
    auto& paint = payload.customPaint;
    std::strcpy(paint.hero, hero);
    std::strcpy(paint.chapter_key, "LSS Signal Marine");
    paint.palette = {1u, 1u, "Blood Red", "Sunburst Yellow", "Ice Blue", "Skull White",
                     "data:art\\badges\\units\\sm_bloodravens"};
    const auto guestProfile = PaletteFixtureGuestProfile();
    payload.hasHumanHeroes = true;
    payload.hostHeroIndex = lss::HERO_CAPTAIN;
    payload.guestHeroIndex = guestProfile.selectedHeroIndex;
    payload.hasGuestBank = lss::open_sync::BuildFrozenGuestBankFromLobbyProfile(
        payload.session, guestProfile, &payload.guestBank);
    return payload;
}

SyncSnapshotV3Payload FinalStandCaptain(const SyncSnapshotPayload& host) {
    SyncSnapshotV3Payload payload = {};
    payload.session = host.session;
    payload.origAiSlot = static_cast<uint8_t>(host.origAiSlot);
    payload.guestCount = 1u;
    const auto party = MakeParty(true, 2u);
    payload.hostSlot.occupied = 1u;
    payload.hostSlot.level = 20u;
    payload.hostSlot.worldSlot = 1u;
    payload.hostSlot.heroIndex = host.hostHeroIndex;
    payload.hostSlot.uidLo = party.members[0].uidLo;
    FillCompactPeerSlotFromLobbyProfile(
        2u, party.members[1].uidLo, 0u, PaletteFixtureGuestProfile(), &payload.guestSlots[0]);
    payload.hasCustomPaint = host.hasCustomPaint;
    payload.customPaint = host.customPaint;
    return payload;
}

bool StartPaletteHost(bool fs, OpenPartySyncState& state, WireLog& log) {
    const auto party = MakeParty(true, 2u);
    const auto payload = CaptainWithCustomPalette(fs);
    const auto ports = AppearancePorts(log);
    return fs ? state.BeginHostSyncV3(party, FinalStandCaptain(payload), 1000u, ports)
              : state.BeginHostSync(party, payload, 1000u, ports);
}

bool StartPaletteGuest(bool fs, const std::vector<uint8_t>& bytes, WireLog& log,
                       LssSessionStateV1& session, LssFrozenAiPaintV1& paint,
                       bool* hasPaintRecord = nullptr) {
    OpenPartySyncState guest;
    guest.SetLocalLobbyProfile(PaletteFixtureGuestProfile(), false);
    auto party = MakeParty(false, 2u);
    party.localUidLo = party.members[1].uidLo;
    if (!guest.OnWirePacket(party, party.members[0].uidLo, 0u, bytes.data(), bytes.size(),
                            1020u, AppearancePorts(log)) ||
        !guest.HasActiveGuestSession() ||
        !guest.ReadActiveGuestSession(&session) || log.sent.size() != 1u ||
        log.sent.front().bytes.front() != kOpSyncAck) {
        return false;
    }
    if (fs) {
        SyncSnapshotV3Payload payload = {};
        if (!guest.ReadActiveV3Payload(&payload)) {
            return false;
        }
        if (hasPaintRecord) {
            *hasPaintRecord = payload.hasCustomPaint;
        }
        if (payload.hasCustomPaint) {
            paint = payload.customPaint;
        }
    } else {
        const bool published = guest.ReadActiveGuestAiPaint(3u, &paint);
        if (hasPaintRecord) {
            *hasPaintRecord = published;
        }
    }
    return true;
}

SyncSnapshotV3Payload MakeValidV3Snapshot(unsigned generation, unsigned secondKind, unsigned origAiSlot) {
    SyncSnapshotV3Payload v3 = {};
    v3.session.abi_version = LSS_SESSION_STATE_ABI_V1;
    v3.session.struct_size = sizeof(v3.session);
    v3.session.phase = LSS_SESSION_FROZEN;
    v3.session.start_kind = LSS_START_LOCAL;
    v3.session.global_mode = LSS_MODE_AI;
    v3.session.legacy_mode = 2u;
    v3.session.generation = generation;
    v3.session.freeze_generation = generation;
    v3.session.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    v3.session.slots[0].kind = LSS_SLOT_HUMAN;
    v3.session.slots[0].fields = LSS_SLOT_HAS_KIND;
    v3.session.slots[1].kind = secondKind;
    v3.session.slots[1].fields = LSS_SLOT_HAS_KIND;
    v3.origAiSlot = static_cast<uint8_t>(origAiSlot);
    v3.guestCount = 1u;

    const auto party = MakeParty(true, 2u);
    v3.hostSlot.occupied = 1u;
    v3.hostSlot.worldSlot = 1u;
    v3.hostSlot.heroIndex = static_cast<uint8_t>(lss::HERO_CAPTAIN);
    v3.hostSlot.level = 17u;
    v3.hostSlot.gearCount = 2u;
    v3.hostSlot.hasCells = 1u;
    v3.hostSlot.hasPaint = 1u;
    v3.hostSlot.uidLo = party.members[0].uidLo;
    v3.hostSlot.items[0] = {63u, 3u};
    v3.hostSlot.items[1] = {65u, 4u};
    std::strcpy(v3.hostSlot.chapterKey, "Space_Marines_Ultramarines");

    v3.guestSlots[0].occupied = 1u;
    v3.guestSlots[0].worldSlot = 2u;
    v3.guestSlots[0].heroIndex = static_cast<uint8_t>(lss::HERO_FARSEER);
    v3.guestSlots[0].level = 15u;
    v3.guestSlots[0].gearCount = 1u;
    v3.guestSlots[0].hasCells = 1u;
    v3.guestSlots[0].hasPaint = 1u;
    v3.guestSlots[0].uidLo = party.members[1].uidLo;
    v3.guestSlots[0].items[0] = {1u, 2u};
    std::strcpy(v3.guestSlots[0].chapterKey, "Eldar_Ulthwe");

    if (secondKind == LSS_SLOT_AI_RANDOM) {
        v3.session.slots[1].fields |= LSS_SLOT_HAS_LEVEL;
        v3.session.slots[1].level = 14u;
        v3.hasRandomPaint = true;
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
            LssFrozenRandomPaintV1& rp = v3.randomPaints[h];
            rp.abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
            rp.struct_size = sizeof(rp);
            rp.generation = generation;
            rp.freeze_generation = generation;
            rp.world_slot = 3u;
            rp.hero_index = h;
            rp.valid = (h % 2u == 0u) ? 1u : 0u;
            rp.race = 1u;
            rp.ordinal = 10u + h;
            rp.definition = 200u + h;
            if (rp.valid) {
                std::strcpy(rp.chapter_key, "Space_Marines_Blood_Ravens");
            }
        }
    } else if (secondKind == LSS_SLOT_AI_CUSTOM) {
        v3.session.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
        v3.session.slots[1].fields |=
            LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        v3.session.slots[1].level = 20u;
        v3.session.slots[1].gear_count = 3u;
        std::strcpy(v3.session.slots[1].hero, "farseer");
        v3.session.slots[1].gear[0] = 11u;
        v3.session.slots[1].gear[1] = 22u;
        v3.session.slots[1].gear[2] = 33u;

        v3.hasCustomPaint = true;
        v3.customPaint.abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
        v3.customPaint.struct_size = sizeof(v3.customPaint);
        v3.customPaint.generation = generation;
        v3.customPaint.freeze_generation = generation;
        v3.customPaint.world_slot = 3u;
        v3.customPaint.kind = LSS_SLOT_AI_CUSTOM;
        v3.customPaint.has_paint = 1u;
        v3.customPaint.race = 2u;
        v3.customPaint.ordinal = 7u;
        v3.customPaint.definition = 99u;
        std::strcpy(v3.customPaint.hero, "farseer");
        std::strcpy(v3.customPaint.chapter_key, "Eldar_Ulthwe");
    }
    return v3;
}

// =============================================================================
// Shared Scenario Runners (invoked by GoogleTest+Allure AND CLI modes)
// =============================================================================

void RunWireCodecAndCorruption(const TestSink& sink) {
    uint8_t buf[kMaxWirePacketBytes] = {};
    const SyncSnapshotPayload src = MakePayload(LSS_SLOT_AI_CUSTOM, 0u, 19u);
    size_t len = 0u;

    sink.step("Encode v1 custom AI snapshot packet", [&]() {
        len = EncodeSnapshotPacket(src, 0x111u, 0x222u, 0x333u, 0x444u, buf, sizeof(buf));
        std::ostringstream oss;
        oss << "{\n"
            << "  \"encoded_bytes\": " << len << ",\n"
            << "  \"max_wire_bytes\": " << kMaxWirePacketBytes << "\n"
            << "}";
        sink.attachJson("Encoded v1 snapshot metadata", oss.str());
        sink.checkTrue("Encoded length exceeds 40-byte header", len > kSyncHeaderBytes);
        sink.checkTrue("Encoded length fits within kMaxWirePacketBytes", len < kMaxWirePacketBytes);
    });

    sink.step("Decode and verify v1 snapshot roundtrip fields", [&]() {
        WirePacketHeader hdr = {};
        SyncSnapshotPayload decoded = {};
        const bool ok = DecodeSnapshotPacket(buf, len, &hdr, &decoded);
        sink.checkTrue("DecodeSnapshotPacket accepts valid v1 packet", ok);
        sink.checkEq("Header opcode is kOpSyncSnapshot", hdr.opcode, kOpSyncSnapshot);
        sink.checkEq("Header origAiSlot is 0", hdr.origAiSlot, 0u);
        sink.checkEq("Header partyUidLo is 0x111", hdr.partyUidLo, 0x111u);
        sink.checkEq("Header partyUidHi is 0x222", hdr.partyUidHi, 0x222u);
        sink.checkEq("Session state roundtrips byte-identically",
                     std::memcmp(&decoded.session, &src.session, sizeof(src.session)), 0);
        sink.checkTrue("Custom paint present", decoded.hasCustomPaint);
        sink.checkEq("Custom paint chapter matches Eldar_Ulthwe",
                     std::strcmp(decoded.customPaint.chapter_key, "Eldar_Ulthwe"), 0);
        sink.checkTrue("Host bank present", decoded.hasHostBank);
        sink.checkEq("Host Captain level equals 17",
                     decoded.hostBank.profiles[1][lss::HERO_CAPTAIN].profile.level, 17u);
        sink.checkTrue("Host paint present", decoded.hasHostPaint);
        sink.checkEq("Host paint chapter matches Space_Marines_Ultramarines",
                     std::strcmp(decoded.hostPaint.chapter_key, "Space_Marines_Ultramarines"), 0);
    });

    sink.step("Reject corrupted magic, unsupported version, bad CRC, truncation, and small buffer", [&]() {
        WirePacketHeader hdr = {};
        SyncSnapshotPayload decoded = {};
        uint8_t corrupt[kMaxWirePacketBytes] = {};

        std::memcpy(corrupt, buf, len);
        corrupt[1] = 'X';
        sink.checkFalse("Corrupt magic rejected", DecodeSnapshotPacket(corrupt, len, &hdr, &decoded));

        std::memcpy(corrupt, buf, len);
        corrupt[5] = 2u;
        sink.checkFalse("Unsupported version 2 rejected", DecodeSnapshotPacket(corrupt, len, &hdr, &decoded));

        std::memcpy(corrupt, buf, len);
        corrupt[len - 1u] ^= 0x5Au;
        sink.checkFalse("CRC mismatch rejected", DecodeSnapshotPacket(corrupt, len, &hdr, &decoded));

        sink.checkFalse("Truncated payload rejected", DecodeSnapshotPacket(buf, len - 1u, &hdr, &decoded));
        sink.checkFalse("Short 4-byte header rejected", DecodePacketHeader(buf, 4u, &hdr));

        SyncSnapshotPayload smallBufTest = MakePayload(LSS_SLOT_EMPTY, 1u, 5u);
        uint8_t tooSmall[40] = {};
        sink.checkEq("Undersized 40-byte output buffer returns 0",
                     EncodeSnapshotPacket(smallBufTest, 1u, 2u, 3u, 4u, tooSmall, sizeof(tooSmall)),
                     static_cast<size_t>(0u));
    });
}

void RunCompactV3SnapshotPacket(const TestSink& sink) {
    SyncSnapshotV3Payload v3 = MakeValidV3Snapshot(42u, LSS_SLOT_AI_RANDOM, 0u);
    v3.hostSlot.heroIndex = static_cast<uint8_t>(lss::HERO_FARSEER);
    v3.hostSlot.level = 20u;
    v3.hostSlot.gearCount = 2u;
    v3.hostSlot.items[0] = {101u, 0u};
    v3.hostSlot.items[1] = {102u, 3u};
    std::strcpy(v3.hostSlot.chapterKey, "Eldar_Ulthwe");

    v3.guestSlots[0].heroIndex = static_cast<uint8_t>(lss::HERO_CHAOS_SORCERER);
    v3.guestSlots[0].level = 19u;
    v3.guestSlots[0].gearCount = 7u;
    v3.guestSlots[0].revision = 7u;
    for (unsigned i = 0u; i < 7u; ++i) {
        v3.guestSlots[0].items[i] = {200u + i, static_cast<uint8_t>(i)};
    }
    std::strcpy(v3.guestSlots[0].chapterKey, "Chaos_Black_Legion");

    v3.hasArenaKey = true;
    std::strcpy(v3.arenaKey, "survive08");
    for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
        v3.randomPaints[h].valid = 1u;
        std::strcpy(v3.randomPaints[h].chapter_key, "Space_Marines_Blood_Ravens");
    }

    uint8_t wire[kMaxCompactPacketBytes] = {};
    size_t encodedLen = 0u;

    sink.step("Encode and roundtrip 2-human + AI_RANDOM + arenaKey + 8 paints in <= 1536 bytes", [&]() {
        encodedLen = EncodeSnapshotV3Packet(
            v3, 0x12345678u, 0x9ABCDEF0u, v3.hostSlot.uidLo, 0u, wire, sizeof(wire));
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload decoded = {};
        const bool ok = DecodeSnapshotV3Packet(wire, encodedLen, &hdr, &decoded);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"two_human_v3_bytes\": " << encodedLen << ",\n"
            << "  \"max_compact_bytes\": " << kMaxCompactPacketBytes << ",\n"
            << "  \"decode_ok\": " << (ok ? "true" : "false") << "\n"
            << "}";
        sink.attachJson("Compact v3 2-human snapshot metrics", oss.str());

        sink.checkTrue("Encoded length exceeds header", encodedLen > kSyncHeaderBytes);
        sink.checkTrue("Encoded length fits <= kMaxCompactPacketBytes", encodedLen <= kMaxCompactPacketBytes);
        sink.checkTrue("ValidateSnapshotV3Payload passes", ValidateSnapshotV3Payload(v3));
        sink.checkTrue("DecodeSnapshotV3Packet succeeds", ok);
        sink.checkEq("Header version equals kSyncVersionV3", hdr.version, kSyncVersionV3);
        sink.checkEq("Decoded guestCount equals 1", decoded.guestCount, 1u);
        sink.checkFalse("Second guest slot remains unoccupied", decoded.guestSlots[1].occupied != 0u);
        sink.checkTrue("Arena key present", decoded.hasArenaKey);
        sink.checkEq("Arena key equals survive08", std::strcmp(decoded.arenaKey, "survive08"), 0);
        sink.checkEq("Host heroIndex equals HERO_FARSEER",
                     decoded.hostSlot.heroIndex, static_cast<uint8_t>(lss::HERO_FARSEER));
        sink.checkEq("Guest 0 uidLo equals 0xB1F5EA", decoded.guestSlots[0].uidLo, 0xB1F5EAu);
        sink.checkEq("Guest 0 gearCount equals 7", decoded.guestSlots[0].gearCount, 7u);
        sink.checkEq("Guest 0 item[6].itemId equals 206", decoded.guestSlots[0].items[6].itemId, 206u);
        sink.checkEq("Guest 0 chapter matches Chaos_Black_Legion",
                     std::strcmp(decoded.guestSlots[0].chapterKey, "Chaos_Black_Legion"), 0);
        sink.checkTrue("Random paints flag preserved", decoded.hasRandomPaint);
        sink.checkEq("Random paint[7] chapter matches Space_Marines_Blood_Ravens",
                     std::strcmp(decoded.randomPaints[7].chapter_key, "Space_Marines_Blood_Ravens"), 0);
    });

    sink.step("Reject corrupted CRC32 on proto v3 packet", [&]() {
        if (encodedLen > 0u && encodedLen <= sizeof(wire)) {
            wire[encodedLen - 1u] ^= 0x5Au;
        }
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload corrupt = {};
        sink.checkFalse("Corrupted v3 packet rejected",
                        DecodeSnapshotV3Packet(wire, encodedLen, &hdr, &corrupt));
    });

    sink.step("Encode and roundtrip 3-human proto v3 snapshot in <= 1536 bytes", [&]() {
        SyncSnapshotV3Payload v3Three = v3;
        v3Three.hasRandomPaint = false;
        std::memset(v3Three.randomPaints, 0, sizeof(v3Three.randomPaints));
        v3Three.session.generation = 43u;
        v3Three.session.freeze_generation = 43u;
        v3Three.session.slots[1].kind = LSS_SLOT_HUMAN;
        v3Three.session.slots[1].fields = LSS_SLOT_HAS_KIND;
        v3Three.session.slots[1].level = 0u;
        v3Three.guestCount = 2u;
        v3Three.guestSlots[1].occupied = 1u;
        v3Three.guestSlots[1].worldSlot = 3u;
        v3Three.guestSlots[1].heroIndex = static_cast<uint8_t>(lss::HERO_HIVE_TYRANT);
        v3Three.guestSlots[1].level = 18u;
        v3Three.guestSlots[1].gearCount = 5u;
        v3Three.guestSlots[1].hasCells = 1u;
        v3Three.guestSlots[1].hasPaint = 1u;
        v3Three.guestSlots[1].uidLo = 0x9C4134u;
        v3Three.guestSlots[1].revision = 9u;
        for (unsigned i = 0u; i < 5u; ++i) {
            v3Three.guestSlots[1].items[i] = {300u + i, static_cast<uint8_t>(i)};
        }
        std::strcpy(v3Three.guestSlots[1].chapterKey, "Tyranids_Leviathan");
        v3Three.hasArenaKey = true;
        std::strcpy(v3Three.arenaKey, "survive12");

        uint8_t wireThree[kMaxCompactPacketBytes] = {};
        const size_t threeLen = EncodeSnapshotV3Packet(
            v3Three, 0x12345678u, 0x9ABCDEF0u, v3Three.hostSlot.uidLo, 0u, wireThree, sizeof(wireThree));
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload decodedThree = {};
        const bool ok = DecodeSnapshotV3Packet(wireThree, threeLen, &hdr, &decodedThree);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"three_human_v3_bytes\": " << threeLen << ",\n"
            << "  \"decode_ok\": " << (ok ? "true" : "false") << "\n"
            << "}";
        sink.attachJson("Compact v3 3-human snapshot metrics", oss.str());

        sink.checkTrue("3-human encoded length exceeds header", threeLen > kSyncHeaderBytes);
        sink.checkTrue("3-human encoded length fits <= kMaxCompactPacketBytes", threeLen <= kMaxCompactPacketBytes);
        sink.checkTrue("3-human payload passes ValidateSnapshotV3Payload", ValidateSnapshotV3Payload(v3Three));
        sink.checkTrue("3-human packet decodes cleanly", ok);
        sink.checkEq("Header version equals kSyncVersionV3", hdr.version, kSyncVersionV3);
        sink.checkEq("Decoded guestCount equals 2", decodedThree.guestCount, 2u);
        sink.checkEq("Guest 0 occupied equals 1", decodedThree.guestSlots[0].occupied, 1u);
        sink.checkEq("Guest 0 worldSlot equals 2", decodedThree.guestSlots[0].worldSlot, 2u);
        sink.checkEq("Guest 1 occupied equals 1", decodedThree.guestSlots[1].occupied, 1u);
        sink.checkEq("Guest 1 worldSlot equals 3", decodedThree.guestSlots[1].worldSlot, 3u);
        sink.checkEq("Guest 1 uidLo equals 0x9C4134", decodedThree.guestSlots[1].uidLo, 0x9C4134u);
        sink.checkEq("Guest 1 heroIndex equals HERO_HIVE_TYRANT",
                     decodedThree.guestSlots[1].heroIndex, static_cast<uint8_t>(lss::HERO_HIVE_TYRANT));
        sink.checkEq("Guest 1 gearCount equals 5", decodedThree.guestSlots[1].gearCount, 5u);
        sink.checkEq("Guest 1 chapter matches Tyranids_Leviathan",
                     std::strcmp(decodedThree.guestSlots[1].chapterKey, "Tyranids_Leviathan"), 0);
        sink.checkTrue("Arena key present", decodedThree.hasArenaKey);
        sink.checkEq("Arena key equals survive12", std::strcmp(decodedThree.arenaKey, "survive12"), 0);
    });
}

void RunTwoHumanPaintSnapshots(const TestSink& sink) {
    auto source = CaptainWithCustomPalette(false);
    source.hasHostPaint = true;
    source.hasGuestPaint = true;
    source.hostPaint.hero_id = source.hostHeroIndex;
    source.guestPaint.hero_id = source.guestHeroIndex;
    std::strcpy(source.hostPaint.chapter_key, "Personal chapter");
    std::strcpy(source.guestPaint.chapter_key, "Personal chapter");
    source.hostPaint.palette = source.customPaint.palette;
    source.guestPaint.palette = source.customPaint.palette;
    std::strcpy(source.guestPaint.palette.primary, "Ice Blue");
    const auto hostParty = MakeParty(true, 2u);
    uint8_t bytes[kMaxWirePacketBytes] = {};

    sink.step("Reject declared human palette with empty material field", [&]() {
        auto invalid = source;
        invalid.hostPaint.palette.extra[0] = '\0';
        const size_t len = EncodeSnapshotPacket(
            invalid, hostParty.partyUidLo, hostParty.partyUidHi,
            hostParty.members[0].uidLo, 0u, bytes, sizeof(bytes));
        sink.checkEq("Incomplete palette material fails encode", len, static_cast<size_t>(0u));
    });

    sink.step("Roundtrip custom guest palette, preset-only guest paint, and absent guest paint", [&]() {
        for (unsigned mode = 0u; mode < 3u; ++mode) {
            if (mode == 1u) {
                source.guestPaint.palette = {};
            }
            if (mode == 2u) {
                source.hasGuestPaint = false;
            }
            const size_t len = EncodeSnapshotPacket(
                source, hostParty.partyUidLo, hostParty.partyUidHi,
                hostParty.members[0].uidLo, 0u, bytes, sizeof(bytes));
            SyncSnapshotPayload result = {};
            const bool decoded = (len > 0u) && DecodeSnapshotPacket(bytes, len, nullptr, &result);
            sink.checkTrue("Snapshot encodes and decodes", decoded);
            sink.checkEq("Host palette matches",
                         std::memcmp(&source.hostPaint.palette, &result.hostPaint.palette,
                                     sizeof(source.hostPaint.palette)), 0);
            sink.checkEq("hasGuestPaint matches", result.hasGuestPaint, source.hasGuestPaint);
            sink.checkEq("Guest palette matches",
                         std::memcmp(&source.guestPaint.palette, &result.guestPaint.palette,
                                     sizeof(source.guestPaint.palette)), 0);
            if (source.hasGuestPaint) {
                sink.checkEq("Guest chapter_key matches",
                             std::strcmp(source.guestPaint.chapter_key, result.guestPaint.chapter_key), 0);
            }
            sink.checkEq("AI custom palette matches",
                         std::memcmp(&source.customPaint.palette, &result.customPaint.palette,
                                     sizeof(source.customPaint.palette)), 0);
        }
    });
}

void RunPresetAndDefaultGuestStart(bool fs, unsigned mode, const TestSink& sink) {
    const bool namedPreset = (mode == 0u);
    const bool hasRecord = (mode != 2u);
    auto expected = CaptainWithCustomPalette(fs);
    expected.hasCustomPaint = hasRecord;
    expected.customPaint.has_paint = namedPreset ? 1u : 0u;
    expected.customPaint.palette = {};
    std::strcpy(expected.customPaint.chapter_key, namedPreset ? "sm_bloodravens" : "");
    WireLog send, receive;
    OpenPartySyncState host;
    const auto party = MakeParty(true, 2u);
    bool started = false;

    sink.step("Start host snapshot broadcast", [&]() {
        started = fs
            ? host.BeginHostSyncV3(party, FinalStandCaptain(expected), 1000u, AppearancePorts(send))
            : host.BeginHostSync(party, expected, 1000u, AppearancePorts(send));
        sink.checkTrue("Host sync starts", started);
        sink.checkEq("Host emits 1 outbound frame", send.sent.size(), static_cast<size_t>(1u));
    });
    if (!started || send.sent.size() != 1u) {
        return;
    }

    sink.step("Activate guest from snapshot and verify paint and gear state", [&]() {
        LssSessionStateV1 session = {};
        LssFrozenAiPaintV1 paint = {};
        bool foundRecord = false;
        const bool activated = StartPaletteGuest(
            fs, send.sent[0].bytes, receive, session, paint, &foundRecord);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"variant\": \"" << (fs ? "LSSFS_v3" : "LSS_v1") << "\",\n"
            << "  \"mode\": " << mode << ",\n"
            << "  \"found_record\": " << (foundRecord ? "true" : "false") << ",\n"
            << "  \"has_paint\": " << paint.has_paint << ",\n"
            << "  \"chapter_key\": \"" << JsonEscape(paint.chapter_key) << "\"\n"
            << "}";
        sink.attachJson("Guest preset/default activation", oss.str());

        sink.checkTrue("Guest activates cleanly", activated);
        sink.checkEq("Record presence matches mode", foundRecord, hasRecord);
        sink.checkFalse("Custom palette absent for preset/default", paint.palette.present != 0u);
        sink.checkEq("has_paint matches preset expectation", paint.has_paint, namedPreset ? 1u : 0u);
        sink.checkEq("chapter_key matches expected",
                     std::strcmp(paint.chapter_key, expected.customPaint.chapter_key), 0);
        sink.checkEq("Companion gear[0] preserved",
                     session.slots[1].gear[0], expected.session.slots[1].gear[0]);
    });
}

void RunGuestReadySelectionAtStart(bool compact, bool editPaint, const TestSink& sink) {
    auto published = PaletteFixtureGuestProfile();
    published.hasPaint = true;
    published.paint.hero_id = published.selectedHeroIndex;
    std::strcpy(published.paint.chapter_key, "My Eldar");
    published.paint.palette = {1u, 1u, "Blood Red", "Ice Blue", "Black", "White", "eldar"};
    const auto hostParty = MakeParty(true, 2u);
    const auto guestParty = MakeParty(false, 2u);
    OpenPartySyncState host, guest;
    WireLog send, replies;

    const auto start = [&](const PeerAiProfileSnapshot& snapshot, unsigned generation) {
        auto payload = MakePayload(LSS_SLOT_EMPTY, 1u, generation);
        payload.hasHumanHeroes = true;
        payload.guestHeroIndex = snapshot.selectedHeroIndex;
        payload.hasGuestBank = lss::open_sync::BuildFrozenGuestBankFromLobbyProfile(
            payload.session, snapshot, &payload.guestBank);
        payload.hasGuestPaint = snapshot.hasPaint;
        payload.guestPaint = snapshot.paint;
        if (!compact) {
            return host.BeginHostSync(hostParty, payload, 1000u, AppearancePorts(send));
        }
        auto v3 = FinalStandCaptain(payload);
        return FillCompactPeerSlotFromLobbyProfile(
                   2u, guestParty.members[1].uidLo, 0u, snapshot, &v3.guestSlots[0]) &&
            host.BeginHostSyncV3(hostParty, v3, 1000u, AppearancePorts(send));
    };
    const auto receive = [&]() {
        const auto& frame = send.sent.back().bytes;
        return guest.OnWirePacket(guestParty, hostParty.members[0].uidLo, 0u,
                                  frame.data(), frame.size(), 1010u, AppearancePorts(replies));
    };

    unsigned generation = 100u;
    auto prior = published;
    prior.hasPaint = editPaint;
    if (!editPaint) {
        prior.paint = {};
    }
    auto edited = prior;
    if (editPaint) {
        edited.paint.palette.pattern = 2u;
    } else {
        edited.selectedHeroIndex = lss::HERO_MEKBOY;
        edited.heroes[lss::HERO_MEKBOY] = prior.heroes[prior.selectedHeroIndex];
    }

    sink.step("Refuse stale Start when guest modified hero or palette at same revision", [&]() {
        guest.SetLocalLobbyProfile(edited, false);
        const size_t beforeReplies = replies.sent.size();
        sink.checkTrue("Host starts with prior snapshot", start(prior, ++generation));
        sink.checkFalse("Guest refuses stale Start snapshot", receive());
        sink.checkEq("No ACK emitted on refusal", replies.sent.size(), beforeReplies);
        sink.checkFalse("Guest remains inactive", guest.HasActiveGuestSession());
    });

    sink.step("Accept Start matching updated hero and palette, and restore prior on Cancel", [&]() {
        sink.checkTrue("Host starts with edited snapshot", start(edited, ++generation));
        sink.checkTrue("Guest accepts matching Start snapshot", receive());
        sink.checkFalse("Replies non-empty", replies.sent.empty());
        sink.checkEq("Guest transmits kOpSyncAck", replies.sent.back().bytes.front(), kOpSyncAck);

        guest.ClearGuestSession();
        guest.SetLocalLobbyProfile(prior, false);
        sink.checkTrue("Host starts with restored prior snapshot", start(prior, ++generation));
        sink.checkTrue("Guest accepts restored prior snapshot", receive());
        sink.checkTrue("Guest session becomes active", guest.HasActiveGuestSession());
        guest.ClearGuestSession();
    });
}

void RunConsecutiveGuestCountdowns(bool compact, const TestSink& sink) {
    const auto hostParty = MakeParty(true, 2u);
    const auto guestParty = MakeParty(false, 2u);
    OpenPartySyncState host, guest;
    WireLog commands, replies;
    const auto send = [&](unsigned generation) {
        auto p = MakePayload(LSS_SLOT_EMPTY, 1u, generation);
        return compact ? host.BeginHostSyncV3(hostParty, FinalStandCaptain(p), 100u, AppearancePorts(commands))
                       : host.BeginHostSync(hostParty, p, 100u, AppearancePorts(commands));
    };
    const auto receive = [&](const WireLog::Frame& frame) {
        return guest.OnWirePacket(guestParty, hostParty.members[0].uidLo, 0u, frame.bytes.data(),
                                  frame.bytes.size(), 200u, AppearancePorts(replies));
    };

    WireLog::Frame first = {};
    WireLog::Frame cancel = {};
    sink.step("Cancel first countdown and reject delayed initial delivery", [&]() {
        const bool started = send(40u);
        sink.checkTrue("First countdown starts", started);
        if (!started) {
            return;
        }
        first = commands.sent.back();
        host.CancelHostSync(hostParty, AppearancePorts(commands));
        cancel = commands.sent.back();
        sink.checkTrue("Guest processes cancel frame", receive(cancel));
        sink.checkFalse("Delayed first frame stays rejected after cancel", receive(first));
        sink.checkFalse("Guest session stays inactive", guest.HasActiveGuestSession());
        sink.checkTrue("No ACK emitted for cancelled countdown", replies.sent.empty());
    });

    sink.step("Acknowledge next countdown retries and ignore stale frames from prior countdown", [&]() {
        const bool startedNext = send(41u);
        sink.checkTrue("Second countdown starts", startedNext);
        if (!startedNext) {
            return;
        }
        const auto second = commands.sent.back();
        sink.checkTrue("First delivery of countdown 41 accepted", receive(second));
        sink.checkTrue("Retransmitted countdown 41 accepted", receive(second));
        const size_t ackCount = replies.sent.size();
        LssSessionStateV1 active = {};
        sink.checkFalse("Old countdown 40 frame rejected", receive(first));
        sink.checkFalse("Old cancel frame rejected", receive(cancel));
        sink.checkEq("ACK count unchanged by stale frames", replies.sent.size(), ackCount);
        sink.checkTrue("Active guest session readable", guest.ReadActiveGuestSession(&active));
        sink.checkEq("Active freeze_generation equals 41", active.freeze_generation, 41u);
    });

    sink.step("Reset countdown history on party leave and rejoin", [&]() {
        guest.Tick(MakeParty(false, 0u), 400u, AppearancePorts(replies));
        sink.checkTrue("Fresh countdown generation 1 starts", send(1u));
        sink.checkTrue("Guest accepts fresh countdown generation 1", receive(commands.sent.back()));
        LssSessionStateV1 active = {};
        sink.checkTrue("Active session readable after rejoin", guest.ReadActiveGuestSession(&active));
        sink.checkEq("Active freeze_generation equals 1", active.freeze_generation, 1u);
    });
}

void RunCustomPalettePartyStart(bool fs, const TestSink& sink) {
    const auto original = CaptainWithCustomPalette(fs);
    WireLog outbound;
    OpenPartySyncState host;
    bool started = false;

    sink.step("Begin host sync with custom AI palette and receive guest ACK", [&]() {
        started = StartPaletteHost(fs, host, outbound) && outbound.sent.size() == 1u;
        sink.checkTrue("Host start emits one custom palette snapshot", started);
        if (!started) {
            return;
        }
        WireLog inbound;
        LssSessionStateV1 session = {};
        LssFrozenAiPaintV1 paint = {};
        const bool active = StartPaletteGuest(fs, outbound.sent.front().bytes, inbound, session, paint);
        sink.checkTrue("Guest activates packet and transmits ACK", active);
        if (!active) {
            return;
        }
        sink.checkEq("Guest palette matches host palette",
                     std::memcmp(&paint.palette, &original.customPaint.palette, sizeof(paint.palette)), 0);
        sink.checkEq("Guest chapter_key matches",
                     std::strcmp(paint.chapter_key, original.customPaint.chapter_key), 0);
        sink.checkEq("Guest hero matches",
                     std::strcmp(session.slots[1].hero, original.session.slots[1].hero), 0);
        sink.checkEq("Guest summon gear[0] matches",
                     session.slots[1].gear[0], original.session.slots[1].gear[0]);

        const auto party = MakeParty(true, 2u);
        const auto& ack = inbound.sent.front().bytes;
        sink.checkTrue("Host ingests guest ACK",
                       host.OnWirePacket(party, party.members[1].uidLo, 0u, ack.data(), ack.size(),
                                         1040u, AppearancePorts(outbound)));
        sink.checkEq("Host status transitions to Acked",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::Acked));
    });

    if (!started) {
        return;
    }

    sink.step("Validate preset-only fallback, palette rejection rules, and maximum-length bounds", [&]() {
        uint8_t buffer[kMaxWirePacketBytes] = {};
        auto encode = [&](const SyncSnapshotPayload& data, size_t size) {
            return fs ? EncodeSnapshotV3Packet(FinalStandCaptain(data), 1u, 2u, 3u, 4u, buffer, size)
                      : EncodeSnapshotPacket(data, 1u, 2u, 3u, 4u, buffer, size);
        };
        auto altered = original;
        altered.customPaint.palette = {};
        const size_t presetSize = encode(altered, sizeof(buffer));
        SyncSnapshotPayload preset = {};
        SyncSnapshotV3Payload compact = {};
        const bool legacy = fs ? DecodeSnapshotV3Packet(buffer, presetSize, nullptr, &compact)
                               : DecodeSnapshotPacket(buffer, presetSize, nullptr, &preset);
        const auto& legacyPaint = fs ? compact.customPaint : preset.customPaint;
        sink.checkTrue("Preset-only snapshot decodes", legacy);
        sink.checkFalse("Preset-only snapshot omits custom palette", legacyPaint.palette.present != 0u);
        sink.checkEq("Preset-only chapter_key matches",
                     std::strcmp(legacyPaint.chapter_key, original.customPaint.chapter_key), 0);
        if (!fs) {
            sink.checkEq("Legacy v1 AI paint struct size low byte is 0x48",
                         buffer[kSyncHeaderBytes + 188u + 4u], static_cast<uint8_t>(0x48u));
            sink.checkEq("Legacy v1 AI paint struct size high byte is 0x01",
                         buffer[kSyncHeaderBytes + 188u + 5u], static_cast<uint8_t>(0x01u));
        }
        sink.checkEq("Undersized preset buffer refuses full custom palette",
                     encode(original, presetSize), static_cast<size_t>(0u));

        altered = original;
        altered.hasCustomPaint = false;
        sink.checkEq("Palette without hasCustomPaint rejected",
                     encode(altered, sizeof(buffer)), static_cast<size_t>(0u));

        altered = original;
        std::strcpy(altered.customPaint.hero, "other_hero");
        sink.checkEq("Mismatched customPaint hero rejected",
                     encode(altered, sizeof(buffer)), static_cast<size_t>(0u));

        altered = original;
        altered.customPaint.palette.extra[0] = '\0';
        sink.checkEq("Incomplete palette material names rejected",
                     encode(altered, sizeof(buffer)), static_cast<size_t>(0u));

        altered = original;
        altered.customPaint.chapter_key[0] = '\0';
        sink.checkTrue("Portable custom palette allowed with empty chapter label",
                       encode(altered, sizeof(buffer)) > 0u);

        auto fillName = [](auto& name, char ch) {
            std::memset(name, ch, sizeof(name) - 1u);
            name[sizeof(name) - 1u] = '\0';
        };
        auto& wide = altered.customPaint.palette;
        wide.pattern = 255u;
        fillName(wide.primary, 'a');
        fillName(wide.secondary, 'b');
        fillName(wide.tint, 'c');
        fillName(wide.extra, 'd');
        fillName(wide.badge, 'e');
        const size_t wideSize = encode(altered, sizeof(buffer));
        const bool wideRead = fs ? DecodeSnapshotV3Packet(buffer, wideSize, nullptr, &compact)
                                 : DecodeSnapshotPacket(buffer, wideSize, nullptr, &preset);
        sink.checkTrue("Maximum-length palette fields decode cleanly", wideRead);
        sink.checkEq("Maximum-length palette fields roundtrip byte-identically",
                     std::memcmp(&wide, &legacyPaint.palette, sizeof(wide)), 0);

        if (fs) {
            auto crowded = FinalStandCaptain(altered);
            crowded.hostSlot.hasPaint = 1u;
            crowded.guestSlots[0].hasPaint = 1u;
            fillName(crowded.hostSlot.chapterKey, 'h');
            fillName(crowded.guestSlots[0].chapterKey, 'g');
            fillName(crowded.customPaint.chapter_key, 'c');
            sink.checkTrue("Crowded v3 payload is structurally valid", ValidateSnapshotV3Payload(crowded));
            sink.checkEq("Crowded v3 exceeding 1536-byte limit refuses encode",
                         EncodeSnapshotV3Packet(crowded, 1u, 2u, 3u, 4u, buffer, sizeof(buffer)),
                         static_cast<size_t>(0u));
        }
    });
}

void RunLargestHumanPalettes(SyncSnapshotV3Payload payload,
                             const NativeLastStandPartySnapshot& hostParty,
                             const TestSink& sink) {
    unsigned human = 0u;
    for (auto* slot : {&payload.hostSlot, &payload.guestSlots[0], &payload.guestSlots[1]}) {
        auto& palette = slot->palette;
        ++human;
        for (auto* colour : {palette.primary, palette.secondary, palette.tint, palette.extra}) {
            std::memset(colour, static_cast<int>('A' + human), sizeof(palette.primary) - 1u);
            colour[sizeof(palette.primary) - 1u] = '\0';
        }
        std::memset(palette.badge, static_cast<int>('a' + human), sizeof(palette.badge) - 1u);
        palette.badge[sizeof(palette.badge) - 1u] = '\0';
        std::memset(slot->chapterKey, static_cast<int>('A' + human), sizeof(slot->chapterKey) - 1u);
        slot->chapterKey[sizeof(slot->chapterKey) - 1u] = '\0';
        slot->gearCount = LSS_FROZEN_HOST_GEAR_MAX;
        for (unsigned j = 0u; j < slot->gearCount; ++j) {
            slot->items[j].itemId = 1000u * human + j;
            slot->items[j].cellIndex = static_cast<uint8_t>(j);
        }
    }

    OpenPartySyncState host;
    WireLog log;
    bool began = false;
    std::vector<uint8_t> roster;
    std::vector<uint8_t> start;

    sink.step("Split maximum 3-human palettes into frozen roster + bounded Start frame", [&]() {
        began = host.BeginHostSyncV3(hostParty, payload, 1000u, log.Ports()) && log.sent.size() == 2u;
        sink.checkTrue("Maximum 3-human palettes emit roster and Start frames", began);
        if (!began) {
            return;
        }
        roster = log.sent.front().bytes;
        start = log.sent.back().bytes;
        std::ostringstream oss;
        oss << "{\n"
            << "  \"roster_bytes\": " << roster.size() << ",\n"
            << "  \"max_wire_bytes\": " << kMaxWirePacketBytes << ",\n"
            << "  \"start_bytes\": " << start.size() << ",\n"
            << "  \"max_compact_bytes\": " << kMaxCompactPacketBytes << "\n"
            << "}";
        sink.attachJson("Three maximum human palette frame sizes", oss.str());

        sink.checkTrue("Roster fits kMaxWirePacketBytes", roster.size() <= kMaxWirePacketBytes);
        sink.checkTrue("Start fits kMaxCompactPacketBytes", start.size() <= kMaxCompactPacketBytes);
        SyncSnapshotV3Payload decoded = {};
        sink.checkFalse("Referenced Start alone cannot decode as standalone snapshot",
                        DecodeSnapshotV3Packet(start.data(), start.size(), nullptr, &decoded));

        host.Tick(hostParty, 1400u, log.Ports());
        sink.checkEq("Retransmit emits both roster and Start", log.sent.size(), static_cast<size_t>(4u));
        sink.checkTrue("Retransmitted roster bytes match", log.sent[2].bytes == roster);
        sink.checkTrue("Retransmitted Start bytes match", log.sent[3].bytes == start);
    });
    if (!began) {
        return;
    }

    sink.step("Verify each guest restores all 3 palettes and rejects mismatched revisions", [&]() {
        for (unsigned g = 0u; g < 2u; ++g) {
            auto party = MakeParty(false, 3u);
            party.localUidLo = party.members[g + 1u].uidLo;
            OpenPartySyncState guest;
            WireLog incoming;
            auto receive = [&](const std::vector<uint8_t>& frame) {
                return guest.OnWirePacket(party, hostParty.localUidLo, 0u,
                                          frame.data(), frame.size(), 1500u, incoming.Ports());
            };
            sink.checkFalse("Start arriving before palette roster waits", receive(start));
            sink.checkFalse("Guest remains inactive", guest.HasActiveGuestSession());
            sink.checkTrue("No ACK sent before roster arrives", incoming.sent.empty());
            sink.checkEq("Refusal equals frozen_human_palette_roster_missing",
                         std::strcmp(guest.LastRefusal(), "frozen_human_palette_roster_missing"), 0);

            sink.checkTrue("Matching frozen lobby roster accepted", receive(roster));

            uint32_t update = 0u;
            WirePacketHeader header = {};
            SyncSnapshotV3Payload decoded = {};
            DecodeSnapshotV3Packet(start.data(), start.size(), &header, &decoded, &update);
            auto wrong = payload;
            ++wrong.guestSlots[0].revision;
            std::vector<uint8_t> wrongBytes(kMaxCompactPacketBytes);
            const size_t wrongLen = EncodeSnapshotV3Packet(
                wrong, header.partyUidLo, header.partyUidHi,
                header.senderUidLo, header.senderUidHi, wrongBytes.data(), wrongBytes.size(), update);
            wrongBytes.resize(wrongLen);
            sink.checkTrue("Mismatched revision Start frame built", wrongLen > 0u);
            sink.checkFalse("Different guest revision cannot reuse frozen palette roster",
                            receive(wrongBytes));
            sink.checkFalse("Guest stays inactive on revision mismatch", guest.HasActiveGuestSession());

            sink.checkTrue("Matching Start activates guest", receive(start));
            sink.checkTrue("ReadActiveV3Payload succeeds", guest.ReadActiveV3Payload(&decoded));
            sink.checkEq("Guest transmits kOpSyncAck", incoming.sent.back().bytes[0], kOpSyncAck);
            sink.checkEq("Host palette matches",
                         std::memcmp(&payload.hostSlot.palette, &decoded.hostSlot.palette,
                                     sizeof(payload.hostSlot.palette)), 0);
            sink.checkEq("Both guest slots and palettes match",
                         std::memcmp(&payload.guestSlots, &decoded.guestSlots,
                                     sizeof(payload.guestSlots)), 0);
        }
    });
}

void RunThreeHumanOpenSyncLockstep(const TestSink& sink) {
    auto makeHumanProfile = [](unsigned heroIndex, unsigned level, unsigned itemBase,
                               const char* chapter, unsigned revision) -> PeerAiProfileSnapshot {
        PeerAiProfileSnapshot prof = {};
        prof.valid = true;
        prof.revision = revision;
        prof.hasSelectedHero = true;
        prof.selectedHeroIndex = static_cast<uint8_t>(heroIndex);
        PeerAiProfileEntry& e = prof.heroes[heroIndex];
        e.valid = true;
        e.level = level;
        e.gearCount = 2u;
        e.gear[0] = itemBase;
        e.gear[1] = itemBase + 1u;
        e.hasCells = true;
        e.cells[0] = 0u;
        e.cells[1] = 1u;
        prof.hasPaint = true;
        prof.paint.hero_id = heroIndex;
        std::strcpy(prof.paint.chapter_key, chapter);
        return prof;
    };

    NativeLastStandPartySnapshot hostParty = MakeParty(true, 3u);
    hostParty.localUidLo = hostParty.members[0].uidLo;
    NativeLastStandPartySnapshot guest1Party = MakeParty(false, 3u);
    guest1Party.localUidLo = guest1Party.members[1].uidLo;
    NativeLastStandPartySnapshot guest2Party = MakeParty(false, 3u);
    guest2Party.localUidLo = guest2Party.members[2].uidLo;

    OpenPartySyncState host, guest1, guest2;
    WireLog hostLog, g1Log, g2Log;

    PeerAiProfileSnapshot hostProf =
        makeHumanProfile(lss::HERO_CAPTAIN, 20u, 100u, "Space_Marines_Ultramarines", 1u);
    PeerAiProfileSnapshot g1Prof =
        makeHumanProfile(lss::HERO_FARSEER, 19u, 200u, "Eldar_Ulthwe", 2u);
    PeerAiProfileSnapshot g2Prof =
        makeHumanProfile(lss::HERO_MEKBOY, 17u, 300u, "Orks_Evil_Sunz", 3u);
    hostProf.paint.palette = {1u, 1u, "Blood Red", "Sunburst Yellow", "Ice Blue", "Skull White",
                              "data:art\\badges\\units\\sm_bloodravens"};
    g1Prof.paint.palette = {1u, 2u, "Ice Blue", "Blood Red", "Skull White", "Sunburst Yellow",
                            "data:art\\badges\\units\\sm_bloodravens"};
    g2Prof.paint.palette = {1u, 3u, "Skull White", "Ice Blue", "Sunburst Yellow", "Blood Red",
                            "data:art\\badges\\units\\sm_bloodravens"};

    WireLog::Frame helloFrame = {};

    sink.step("Exchange 3-player Hello/HelloAck and verify UID-indexed lobby cards", [&]() {
        host.SetHostLobbyMode(LSS_MODE_AI);
        host.SetLocalLobbyProfile(hostProf, false);
        guest1.SetLocalLobbyProfile(g1Prof, false);
        guest2.SetLocalLobbyProfile(g2Prof, false);

        host.Tick(hostParty, 1000u, hostLog.Ports());
        sink.checkFalse("Host emits Hello frame", hostLog.sent.empty());
        sink.checkEq("Frame opcode is kOpHello", hostLog.sent.back().bytes[0], kOpHello);
        helloFrame = hostLog.sent.back();

        sink.checkTrue("Guest 1 accepts Hello",
                       guest1.OnWirePacket(guest1Party, hostParty.members[0].uidLo, 0u,
                                           helloFrame.bytes.data(), helloFrame.bytes.size(),
                                           1010u, g1Log.Ports()));
        sink.checkTrue("Guest 2 accepts Hello",
                       guest2.OnWirePacket(guest2Party, hostParty.members[0].uidLo, 0u,
                                           helloFrame.bytes.data(), helloFrame.bytes.size(),
                                           1010u, g2Log.Ports()));
        sink.checkEq("Guest 1 sends kOpHelloAck", g1Log.sent.back().bytes[0], kOpHelloAck);
        sink.checkEq("Guest 2 sends kOpHelloAck", g2Log.sent.back().bytes[0], kOpHelloAck);

        const auto g1Ack = g1Log.sent.back();
        const auto g2Ack = g2Log.sent.back();
        sink.checkTrue("Host processes Guest 1 HelloAck",
                       host.OnWirePacket(hostParty, guest1Party.members[1].uidLo, 0u,
                                         g1Ack.bytes.data(), g1Ack.bytes.size(), 1020u, hostLog.Ports()));
        sink.checkTrue("Host processes Guest 2 HelloAck",
                       host.OnWirePacket(hostParty, guest2Party.members[2].uidLo, 0u,
                                         g2Ack.bytes.data(), g2Ack.bytes.size(), 1025u, hostLog.Ports()));

        lss::GuestModCompatStatus compats[kMaxSyncedGuests] = {};
        bool editing[kMaxSyncedGuests] = {};
        unsigned compatCount = 0u;
        host.HostGuestCompatList(compats, editing, &compatCount);
        PeerAiProfileSnapshot readG1 = {}, readG2 = {};
        bool g1Ed = true, g2Ed = true;
        sink.checkEq("compatCount equals 2", compatCount, 2u);
        sink.checkEq("Guest 0 compat is Compatible",
                     static_cast<unsigned>(compats[0]),
                     static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        sink.checkEq("Guest 1 compat is Compatible",
                     static_cast<unsigned>(compats[1]),
                     static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        sink.checkFalse("Guest 0 not editing", editing[0]);
        sink.checkFalse("Guest 1 not editing", editing[1]);
        sink.checkTrue("ReadRemoteGuestLobbyProfileAt(0) succeeds",
                       host.ReadRemoteGuestLobbyProfileAt(0u, &readG1, &g1Ed));
        sink.checkTrue("ReadRemoteGuestLobbyProfileAt(1) succeeds",
                       host.ReadRemoteGuestLobbyProfileAt(1u, &readG2, &g2Ed));
        sink.checkEq("Guest 1 selected hero is Farseer",
                     readG1.selectedHeroIndex, static_cast<uint8_t>(lss::HERO_FARSEER));
        sink.checkEq("Guest 2 selected hero is Mekboy",
                     readG2.selectedHeroIndex, static_cast<uint8_t>(lss::HERO_MEKBOY));
        sink.checkFalse("Guest 1 editing flag false", g1Ed);
        sink.checkFalse("Guest 2 editing flag false", g2Ed);

        host.Tick(hostParty, 1040u, hostLog.Ports());
        const auto roster = hostLog.sent.back();
        sink.checkTrue("Guest 1 ingests lobby roster",
                       guest1.OnWirePacket(guest1Party, hostParty.localUidLo, 0u,
                                           roster.bytes.data(), roster.bytes.size(), 1050u, g1Log.Ports()));
        sink.checkTrue("Guest 2 ingests lobby roster",
                       guest2.OnWirePacket(guest2Party, hostParty.localUidLo, 0u,
                                           roster.bytes.data(), roster.bytes.size(), 1050u, g2Log.Ports()));
        PeerAiProfileSnapshot other = {};
        sink.checkTrue("Guest 1 reads Guest 2 profile by UID",
                       guest1.ReadRemoteLobbyProfileByUid(guest2Party.localUidLo, 0u, &other) &&
                       PeerAiProfilesEqual(other, g2Prof));
        sink.checkTrue("Guest 2 reads Guest 1 profile by UID",
                       guest2.ReadRemoteLobbyProfileByUid(guest1Party.localUidLo, 0u, &other) &&
                       PeerAiProfilesEqual(other, g1Prof));
        sink.checkTrue("Guest 2 reads Host profile by UID",
                       guest2.ReadRemoteLobbyProfileByUid(hostParty.localUidLo, 0u, &other) &&
                       PeerAiProfilesEqual(other, hostProf));
        sink.checkTrue("Host reads Guest 2 profile by UID",
                       host.ReadRemoteLobbyProfileByUid(guest2Party.localUidLo, 0u, &other) &&
                       PeerAiProfilesEqual(other, g2Prof));
        sink.checkFalse("Self UID lookup rejected",
                        guest2.ReadRemoteLobbyProfileByUid(guest2Party.localUidLo, 0u, &other));
        sink.checkFalse("Zero UID lookup rejected",
                        guest2.ReadRemoteLobbyProfileByUid(0u, 0u, &other));
        sink.checkFalse("Delayed initial Hello rejected",
                        guest2.OnWirePacket(guest2Party, hostParty.localUidLo, 0u,
                                            helloFrame.bytes.data(), helloFrame.bytes.size(),
                                            1055u, g2Log.Ports()));
        sink.checkTrue("Delayed Hello preserves Guest 1 card",
                       guest2.ReadRemoteLobbyProfileByUid(guest1Party.localUidLo, 0u, &other) &&
                       PeerAiProfilesEqual(other, g1Prof));
    });

    SyncSnapshotV3Payload v3 = {};
    v3.session.abi_version = LSS_SESSION_STATE_ABI_V1;
    v3.session.struct_size = sizeof(v3.session);
    v3.session.phase = LSS_SESSION_FROZEN;
    v3.session.start_kind = LSS_START_LOCAL;
    v3.session.global_mode = LSS_MODE_AI;
    v3.session.legacy_mode = 2u;
    v3.session.generation = 77u;
    v3.session.freeze_generation = 77u;
    v3.session.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    v3.session.slots[0].kind = LSS_SLOT_HUMAN;
    v3.session.slots[0].fields = LSS_SLOT_HAS_KIND;
    v3.session.slots[1].kind = LSS_SLOT_HUMAN;
    v3.session.slots[1].fields = LSS_SLOT_HAS_KIND;
    v3.origAiSlot = 0u;
    v3.guestCount = 2u;
    WireLog::Frame snapFrame = {};

    sink.step("Lockstep BeginHostSyncV3, guest ACK, and largest palette stress", [&]() {
        sink.checkTrue("Fill host compact slot",
                       FillCompactPeerSlotFromLobbyProfile(1u, hostParty.members[0].uidLo, 0u, hostProf, &v3.hostSlot));
        sink.checkTrue("Fill guest 0 compact slot",
                       FillCompactPeerSlotFromLobbyProfile(2u, guest1Party.members[1].uidLo, 0u, g1Prof, &v3.guestSlots[0]));
        sink.checkTrue("Fill guest 1 compact slot",
                       FillCompactPeerSlotFromLobbyProfile(3u, guest2Party.members[2].uidLo, 0u, g2Prof, &v3.guestSlots[1]));
        sink.checkTrue("Host BeginHostSyncV3 succeeds",
                       host.BeginHostSyncV3(hostParty, v3, 1100u, hostLog.Ports()));
        sink.checkEq("Host status is WaitingAck",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::WaitingAck));

        snapFrame = hostLog.sent.back();
        const size_t g1BeforeAck = g1Log.sent.size();
        const size_t g2BeforeAck = g2Log.sent.size();
        sink.checkTrue("Guest 1 accepts v3 snapshot",
                       guest1.OnWirePacket(guest1Party, hostParty.members[0].uidLo, 0u,
                                           snapFrame.bytes.data(), snapFrame.bytes.size(), 1110u, g1Log.Ports()));
        sink.checkTrue("Guest 2 accepts v3 snapshot",
                       guest2.OnWirePacket(guest2Party, hostParty.members[0].uidLo, 0u,
                                           snapFrame.bytes.data(), snapFrame.bytes.size(), 1110u, g2Log.Ports()));
        sink.checkTrue("Guest 1 session active", guest1.HasActiveGuestSession());
        sink.checkTrue("Guest 2 session active", guest2.HasActiveGuestSession());
        sink.checkTrue("Guest 1 emitted kOpSyncAck",
                       g1Log.sent.size() > g1BeforeAck && g1Log.sent.back().bytes[0] == kOpSyncAck);
        sink.checkTrue("Guest 2 emitted kOpSyncAck",
                       g2Log.sent.size() > g2BeforeAck && g2Log.sent.back().bytes[0] == kOpSyncAck);

        RunLargestHumanPalettes(v3, hostParty, sink);

        for (auto* receiver : {&guest1, &guest2}) {
            lss::LocalHostPaint owner = {}, first = {}, second = {};
            sink.checkTrue("Receiver exposes host paint", receiver->ReadActiveGuestHostPaint(v3.session, &owner));
            sink.checkTrue("Receiver exposes guest 0 paint", receiver->ReadActiveGuestPaintAt(0u, v3.session, &first));
            sink.checkTrue("Receiver exposes guest 1 paint", receiver->ReadActiveGuestPaintAt(1u, v3.session, &second));
            sink.checkEq("Host palette matches",
                         std::memcmp(&owner.palette, &hostProf.paint.palette, sizeof(owner.palette)), 0);
            sink.checkEq("Guest 0 palette matches",
                         std::memcmp(&first.palette, &g1Prof.paint.palette, sizeof(first.palette)), 0);
            sink.checkEq("Guest 1 palette matches",
                         std::memcmp(&second.palette, &g2Prof.paint.palette, sizeof(second.palette)), 0);
        }
    });

    sink.step("Verify multi-human heroes, banks, paints, and lockstep host ACK barrier", [&]() {
        ActiveMultiHumanHeroes g1Heroes = {}, g2Heroes = {};
        LssFrozenHostProfileBankV1 bank0 = {}, bank1 = {}, localG1Bank = {}, localG2Bank = {};
        lss::LocalHostPaint paint0 = {}, paint1 = {};

        sink.checkTrue("Guest 1 ReadActiveMultiHumanHeroes succeeds", guest1.ReadActiveMultiHumanHeroes(&g1Heroes));
        sink.checkTrue("Guest 2 ReadActiveMultiHumanHeroes succeeds", guest2.ReadActiveMultiHumanHeroes(&g2Heroes));
        sink.checkEq("g1Heroes.guestCount equals 2", g1Heroes.guestCount, 2u);
        sink.checkEq("g1Heroes.hostHeroIndex equals HERO_CAPTAIN",
                     g1Heroes.hostHeroIndex, static_cast<uint8_t>(lss::HERO_CAPTAIN));
        sink.checkEq("g1Heroes.guestHeroIndex[0] equals HERO_FARSEER",
                     g1Heroes.guestHeroIndex[0], static_cast<uint8_t>(lss::HERO_FARSEER));
        sink.checkEq("g1Heroes.guestHeroIndex[1] equals HERO_MEKBOY",
                     g1Heroes.guestHeroIndex[1], static_cast<uint8_t>(lss::HERO_MEKBOY));
        sink.checkEq("g2Heroes.guestCount equals 2", g2Heroes.guestCount, 2u);
        sink.checkEq("g2Heroes.guestUidLo[1] matches Guest 2",
                     g2Heroes.guestUidLo[1], guest2Party.members[2].uidLo);
        sink.checkEq("Guest 1 local bank available",
                     guest1.ReadActiveLocalGuestBank(&localG1Bank), LSS_FROZEN_HOST_QUERY_AVAILABLE);
        sink.checkEq("Guest 2 local bank available",
                     guest2.ReadActiveLocalGuestBank(&localG2Bank), LSS_FROZEN_HOST_QUERY_AVAILABLE);
        sink.checkEq("Guest 1 Farseer level equals 19",
                     localG1Bank.profiles[1][lss::HERO_FARSEER].profile.level, 19u);
        sink.checkEq("Guest 1 Farseer gear[0] equals 200",
                     localG1Bank.profiles[1][lss::HERO_FARSEER].profile.gear[0], 200u);
        sink.checkEq("Guest 2 Mekboy level equals 17",
                     localG2Bank.profiles[1][lss::HERO_MEKBOY].profile.level, 17u);
        sink.checkEq("Guest 2 Mekboy gear[0] equals 300",
                     localG2Bank.profiles[1][lss::HERO_MEKBOY].profile.gear[0], 300u);
        sink.checkTrue("Guest 2 ReadActiveGuestBankAt(0) available",
                       guest2.ReadActiveGuestBankAt(0u, &bank0) > 0);
        sink.checkTrue("Guest 2 ReadActiveGuestBankAt(1) available",
                       guest2.ReadActiveGuestBankAt(1u, &bank1) > 0);
        sink.checkEq("bank0 Farseer gear[0] equals 200",
                     bank0.profiles[1][lss::HERO_FARSEER].profile.gear[0], 200u);
        sink.checkEq("bank1 Mekboy gear[0] equals 300",
                     bank1.profiles[1][lss::HERO_MEKBOY].profile.gear[0], 300u);
        sink.checkTrue("Guest 2 reads guest 0 paint",
                       guest2.ReadActiveGuestPaintAt(0u, v3.session, &paint0));
        sink.checkEq("Guest 0 chapter matches Eldar_Ulthwe",
                     std::strcmp(paint0.chapter_key, "Eldar_Ulthwe"), 0);
        sink.checkTrue("Guest 2 reads guest 1 paint",
                       guest2.ReadActiveGuestPaintAt(1u, v3.session, &paint1));
        sink.checkEq("Guest 1 chapter matches Orks_Evil_Sunz",
                     std::strcmp(paint1.chapter_key, "Orks_Evil_Sunz"), 0);

        sink.checkTrue("Host accepts Guest 1 ACK",
                       host.OnWirePacket(hostParty, guest1Party.members[1].uidLo, 0u,
                                         g1Log.sent.back().bytes.data(), g1Log.sent.back().bytes.size(),
                                         1120u, hostLog.Ports()));
        sink.checkEq("Host remains WaitingAck after 1 of 2 ACKs",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::WaitingAck));
        sink.checkTrue("Host accepts Guest 2 ACK",
                       host.OnWirePacket(hostParty, guest2Party.members[2].uidLo, 0u,
                                         g2Log.sent.back().bytes.data(), g2Log.sent.back().bytes.size(),
                                         1130u, hostLog.Ports()));
        sink.checkEq("Host reaches Acked once both guests ACK",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::Acked));

        unsigned ackLos[kMaxSyncedGuests] = {}, ackHis[kMaxSyncedGuests] = {}, ackCount = 0u;
        ActiveMultiHumanHeroes hostHeroes = {};
        sink.checkTrue("Host ReadAckedGuestUids succeeds", host.ReadAckedGuestUids(ackLos, ackHis, &ackCount));
        sink.checkEq("ackCount equals 2", ackCount, 2u);
        sink.checkEq("ackLos[0] matches Guest 1", ackLos[0], guest1Party.members[1].uidLo);
        sink.checkEq("ackLos[1] matches Guest 2", ackLos[1], guest2Party.members[2].uidLo);
        sink.checkTrue("Host ReadActiveMultiHumanHeroes succeeds", host.ReadActiveMultiHumanHeroes(&hostHeroes));
        sink.checkEq("hostHeroes.guestCount equals 2", hostHeroes.guestCount, 2u);
        sink.checkEq("hostHeroes.guestHeroIndex[1] equals HERO_MEKBOY",
                     hostHeroes.guestHeroIndex[1], static_cast<uint8_t>(lss::HERO_MEKBOY));
    });

    sink.step("Verify member reorder resilience, seat replacement cancellation, and departure cleanup", [&]() {
        auto reorderedParty = guest1Party;
        std::swap(reorderedParty.members[1], reorderedParty.members[2]);
        guest1.Tick(reorderedParty, 1140u, g1Log.Ports());
        sink.checkTrue("Reordered member list keeps confirmed countdown", guest1.HasActiveGuestSession());

        auto partialParty = guest1Party;
        partialParty.members[2].uidLo = partialParty.members[2].uidHi = 0u;
        guest1.Tick(partialParty, 1145u, g1Log.Ports());
        sink.checkTrue("Temporarily unreadable member preserves confirmed countdown",
                       guest1.HasActiveGuestSession());

        auto replacementParty = guest1Party;
        ++replacementParty.members[2].uidHi;
        guest1.Tick(replacementParty, 1150u, g1Log.Ports());
        sink.checkFalse("Seat replacement drops confirmed countdown", guest1.HasActiveGuestSession());

        const size_t beforeLateStart = g1Log.sent.size();
        sink.checkFalse("Delayed Start rejected after seat replacement",
                        guest1.OnWirePacket(replacementParty, hostParty.localUidLo, 0u,
                                            snapFrame.bytes.data(), snapFrame.bytes.size(), 1160u, g1Log.Ports()));
        sink.checkFalse("Guest stays inactive", guest1.HasActiveGuestSession());
        sink.checkEq("No ACK emitted on delayed Start", g1Log.sent.size(), beforeLateStart);
        sink.checkFalse("Incomplete member list cannot confirm new countdown",
                        guest1.OnWirePacket(partialParty, hostParty.localUidLo, 0u,
                                            snapFrame.bytes.data(), snapFrame.bytes.size(), 1165u, g1Log.Ports()));
        sink.checkFalse("Guest stays inactive on incomplete member list", guest1.HasActiveGuestSession());

        auto hostAfterDeparture = hostParty;
        --hostAfterDeparture.memberCount;
        host.Tick(hostAfterDeparture, 1170u, hostLog.Ports());
        sink.checkEq("Host cancels confirmed countdown on guest departure",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::Cancelled));
        sink.checkEq("Host broadcasts kOpSyncCancel", hostLog.sent.back().bytes[0], kOpSyncCancel);

        v3.session.generation = 78u;
        v3.session.freeze_generation = 78u;
        sink.checkTrue("Host re-arms second v3 sync",
                       host.BeginHostSyncV3(hostParty, v3, 2000u, hostLog.Ports()));
        sink.checkEq("Host enters WaitingAck",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::WaitingAck));
        host.Tick(MakeParty(true, 2u), 2050u, hostLog.Ports());
        guest1.Tick(MakeParty(false, 2u), 2050u, g1Log.Ports());
        PeerAiProfileSnapshot other = {};
        sink.checkFalse("Guest 1 drops departed Guest 2 lobby card",
                        guest1.ReadRemoteLobbyProfileByUid(guest2Party.localUidLo, 0u, &other));
        sink.checkFalse("Host drops departed Guest 2 lobby card",
                        host.ReadRemoteLobbyProfileByUid(guest2Party.localUidLo, 0u, &other));
        sink.checkEq("Host cancels WaitingAck sync on Guest 2 departure",
                     static_cast<unsigned>(host.Status()),
                     static_cast<unsigned>(HostSyncStatus::Cancelled));
        sink.checkEq("Host broadcasts kOpSyncCancel", hostLog.sent.back().bytes[0], kOpSyncCancel);
    });
}

// =============================================================================
// Module Tests
// =============================================================================

TEST(OpenPartySyncModule, WireCodecAndCorruption) {
    allure::test()
        .name("v1 snapshot wire codec roundtrips payloads and rejects corrupt frames")
        .description(
            "Before broadcasting frozen lobby settings to party peers, the v1 snapshot codec "
            "must preserve every field exactly and reject altered magic bytes, unsupported versions, "
            "bad CRC32 checksums, truncated frames, and undersized buffers.\n\n"
            "**Technical terms:**\n\n"
            "1. `EncodeSnapshotPacket` / `DecodeSnapshotPacket` — v1 wire serializer and CRC32 validator.\n"
            "2. `kMaxWirePacketBytes` — 8192-byte wire frame ceiling.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("v1 snapshot codec integrity and error rejection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    TestSink sink;
    RunWireCodecAndCorruption(sink);
}

TEST(OpenPartySyncModule, CompactV3PacketNegativeBoundaries) {
    allure::test()
        .name("Compact v3 protocol rejects truncated packets, guestCount > 2, and gearCount > MAX")
        .description(
            "Malformed or oversized compact proto v3 packets arriving from the network or constructed "
            "locally must fail validation cleanly without buffer overruns.\n\n"
            "This test verifies that:\n\n"
            "1. truncated v3 packets (both raw byte truncation and re-CRC'd truncated payloads missing "
            "fields) are rejected by `DecodeSnapshotV3Packet`;\n"
            "2. `guestCount == 0` and `guestCount > 2` (`kMaxSyncedGuests`) are rejected by "
            "`ValidateSnapshotV3Payload`, `EncodeSnapshotV3Packet`, `DecodeSnapshotV3Packet`, and "
            "`EncodeHelloWithProfilePacket`;\n"
            "3. `gearCount > 7` (`LSS_FROZEN_HOST_GEAR_MAX`) and invalid/duplicate cell indices are "
            "rejected on `CompactPeerSlot`, `HostLobbySlotEntry`, `PeerAiProfileEntry`, and wire decode.\n\n"
            "**Technical terms:**\n\n"
            "1. `kMaxSyncedGuests` — maximum of 2 synced remote guest seats.\n"
            "2. `LSS_FROZEN_HOST_GEAR_MAX` — maximum of 7 wargear slots per hero.\n"
            "3. `kMaxCompactPacketBytes` — 1536-byte Steam lobby packet ceiling for proto v3.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Proto v3 negative boundaries for truncation, guest count, and gear count")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    TestSink sink;
    const SyncSnapshotV3Payload valid = MakeValidV3Snapshot(11u, LSS_SLOT_AI_CUSTOM, 0u);
    uint8_t baseWire[kMaxCompactPacketBytes] = {};
    const size_t baseLen = EncodeSnapshotV3Packet(
        valid, 0x12345678u, 0x9ABCDEF0u, valid.hostSlot.uidLo, 0u, baseWire, sizeof(baseWire));
    ASSERT_GT(baseLen, kSyncHeaderBytes);

    sink.step("Reject truncated v3 packets (raw truncation and re-CRC'd truncated payloads)", [&]() {
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload dec = {};

        sink.checkFalse("Raw truncated length (baseLen - 1) rejected",
                        DecodeSnapshotV3Packet(baseWire, baseLen - 1u, &hdr, &dec));

        uint8_t mut[kMaxCompactPacketBytes] = {};
        std::memcpy(mut, baseWire, baseLen);
        // Truncate right after session (before guestCount byte) with valid CRC.
        const size_t cutBeforeGuestCount = kSyncHeaderBytes + 188u;
        RecomputeWireCrc(mut, cutBeforeGuestCount);
        sink.checkFalse("Re-CRC'd payload truncated before guestCount rejected",
                        DecodeSnapshotV3Packet(mut, cutBeforeGuestCount, &hdr, &dec));

        // Truncate inside guestSlots[0] with valid CRC.
        std::memcpy(mut, baseWire, baseLen);
        const size_t cutMidGuestSlot = kSyncHeaderBytes + 188u + 1u + 25u;
        RecomputeWireCrc(mut, cutMidGuestSlot);
        sink.checkFalse("Re-CRC'd payload truncated mid-slot rejected",
                        DecodeSnapshotV3Packet(mut, cutMidGuestSlot, &hdr, &dec));

        // Truncate 1 byte off the tail with valid CRC.
        std::memcpy(mut, baseWire, baseLen);
        RecomputeWireCrc(mut, baseLen - 1u);
        sink.checkFalse("Re-CRC'd payload missing final byte rejected",
                        DecodeSnapshotV3Packet(mut, baseLen - 1u, &hdr, &dec));

        std::ostringstream oss;
        oss << "{\n"
            << "  \"base_v3_len\": " << baseLen << ",\n"
            << "  \"tested_cuts\": [" << cutBeforeGuestCount << ", " << cutMidGuestSlot << ", " << (baseLen - 1u) << "]\n"
            << "}";
        sink.attachJson("Truncated v3 boundary offsets", oss.str());
    });

    sink.step("Reject guestCount == 0 and guestCount > 2 across validator, encoder, and decoder", [&]() {
        SyncSnapshotV3Payload zeroGuests = valid;
        zeroGuests.guestCount = 0u;
        sink.checkFalse("ValidateSnapshotV3Payload rejects guestCount == 0",
                        ValidateSnapshotV3Payload(zeroGuests));
        uint8_t tmp[kMaxCompactPacketBytes] = {};
        sink.checkEq("EncodeSnapshotV3Packet rejects guestCount == 0",
                     EncodeSnapshotV3Packet(zeroGuests, 1u, 2u, 3u, 4u, tmp, sizeof(tmp)),
                     static_cast<size_t>(0u));

        SyncSnapshotV3Payload tooManyGuests = valid;
        tooManyGuests.guestCount = static_cast<uint8_t>(kMaxSyncedGuests + 1u);
        sink.checkFalse("ValidateSnapshotV3Payload rejects guestCount == 3",
                        ValidateSnapshotV3Payload(tooManyGuests));
        sink.checkEq("EncodeSnapshotV3Packet rejects guestCount == 3",
                     EncodeSnapshotV3Packet(tooManyGuests, 1u, 2u, 3u, 4u, tmp, sizeof(tmp)),
                     static_cast<size_t>(0u));

        uint8_t mut[kMaxCompactPacketBytes] = {};
        std::memcpy(mut, baseWire, baseLen);
        mut[kSyncHeaderBytes + 188u] = 0u;
        RecomputeWireCrc(mut, baseLen);
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload dec = {};
        sink.checkFalse("DecodeSnapshotV3Packet rejects wire guestCount == 0",
                        DecodeSnapshotV3Packet(mut, baseLen, &hdr, &dec));

        std::memcpy(mut, baseWire, baseLen);
        mut[kSyncHeaderBytes + 188u] = 3u;
        RecomputeWireCrc(mut, baseLen);
        sink.checkFalse("DecodeSnapshotV3Packet rejects wire guestCount == 3",
                        DecodeSnapshotV3Packet(mut, baseLen, &hdr, &dec));

        HelloPayload hello = {};
        hello.protoVersion = static_cast<uint8_t>(lss::version::kProductProtoV2);
        hello.productId = static_cast<uint8_t>(lss::version::kProductLss);
        hello.major = static_cast<uint16_t>(lss::version::kMajor);
        hello.minor = static_cast<uint16_t>(lss::version::kMinor);
        hello.patch = static_cast<uint16_t>(lss::version::kPatch);
        hello.globalMode = LSS_MODE_AI;
        PartyGuestLobbyProfiles badGuests = {};
        badGuests.count = kMaxSyncedGuests + 1u;
        uint8_t helloBuf[kMaxWirePacketBytes] = {};
        sink.checkEq("EncodeHelloWithProfilePacket rejects PartyGuestLobbyProfiles count == 3",
                     EncodeHelloWithProfilePacket(kOpHello, hello, nullptr, 1u, 2u, 3u, 4u,
                                                  helloBuf, sizeof(helloBuf), nullptr, &badGuests),
                     static_cast<size_t>(0u));
    });

    sink.step("Reject gearCount > LSS_FROZEN_HOST_GEAR_MAX and invalid/duplicate cells", [&]() {
        SyncSnapshotV3Payload badHostGear = valid;
        badHostGear.hostSlot.gearCount = static_cast<uint8_t>(LSS_FROZEN_HOST_GEAR_MAX + 1u);
        sink.checkFalse("ValidateSnapshotV3Payload rejects hostSlot gearCount > 7",
                        ValidateSnapshotV3Payload(badHostGear));
        uint8_t tmp[kMaxCompactPacketBytes] = {};
        sink.checkEq("EncodeSnapshotV3Packet rejects hostSlot gearCount > 7",
                     EncodeSnapshotV3Packet(badHostGear, 1u, 2u, 3u, 4u, tmp, sizeof(tmp)),
                     static_cast<size_t>(0u));

        SyncSnapshotV3Payload badGuestGear = valid;
        badGuestGear.guestSlots[0].gearCount = static_cast<uint8_t>(LSS_FROZEN_HOST_GEAR_MAX + 1u);
        sink.checkFalse("ValidateSnapshotV3Payload rejects guestSlots[0] gearCount > 7",
                        ValidateSnapshotV3Payload(badGuestGear));

        SyncSnapshotV3Payload badCellRange = valid;
        badCellRange.hostSlot.items[0].cellIndex = 7u;
        sink.checkFalse("ValidateSnapshotV3Payload rejects cellIndex == 7",
                        ValidateSnapshotV3Payload(badCellRange));

        SyncSnapshotV3Payload dupCell = valid;
        dupCell.hostSlot.items[1].cellIndex = dupCell.hostSlot.items[0].cellIndex;
        sink.checkFalse("ValidateSnapshotV3Payload rejects duplicate cellIndex",
                        ValidateSnapshotV3Payload(dupCell));

        // Mutate hostSlot.gearCount byte on the wire (offset: header + session(188) + guestCount(1) + 4)
        uint8_t mut[kMaxCompactPacketBytes] = {};
        std::memcpy(mut, baseWire, baseLen);
        mut[kSyncHeaderBytes + 188u + 1u + 4u] = static_cast<uint8_t>(LSS_FROZEN_HOST_GEAR_MAX + 1u);
        RecomputeWireCrc(mut, baseLen);
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload dec = {};
        sink.checkFalse("DecodeSnapshotV3Packet rejects wire hostSlot gearCount > 7",
                        DecodeSnapshotV3Packet(mut, baseLen, &hdr, &dec));

        HelloPayload hello = {};
        hello.protoVersion = static_cast<uint8_t>(lss::version::kProductProtoV2);
        hello.productId = static_cast<uint8_t>(lss::version::kProductLss);
        hello.major = static_cast<uint16_t>(lss::version::kMajor);
        hello.minor = static_cast<uint16_t>(lss::version::kMinor);
        hello.patch = static_cast<uint16_t>(lss::version::kPatch);
        hello.globalMode = LSS_MODE_AI;
        PeerAiProfileSnapshot badProf = MakePeerProfile(1u, 10u, 0u, nullptr);
        badProf.heroes[lss::HERO_CAPTAIN].gearCount = LSS_FROZEN_HOST_GEAR_MAX + 1u;
        uint8_t helloBuf[kMaxWirePacketBytes] = {};
        sink.checkEq("EncodeHelloWithProfilePacket rejects hero gearCount > 7",
                     EncodeHelloWithProfilePacket(kOpHello, hello, &badProf, 1u, 2u, 3u, 4u,
                                                  helloBuf, sizeof(helloBuf)),
                     static_cast<size_t>(0u));

        HostLobbySlotsSnapshot badSlots = {};
        badSlots.valid = true;
        badSlots.slots[0].kind = LSS_SLOT_AI_CUSTOM;
        badSlots.slots[0].gearCount = LSS_FROZEN_HOST_GEAR_MAX + 1u;
        sink.checkFalse("HostLobbySlotsValid rejects gearCount > 7",
                        lss::open_sync::HostLobbySlotsValid(badSlots));
    });

    sink.step("Reject null pointers and oversized packets", [&]() {
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload dec = {};
        uint8_t tmp[kMaxCompactPacketBytes] = {};
        sink.checkFalse("DecodeSnapshotV3Packet rejects null data",
                        DecodeSnapshotV3Packet(nullptr, baseLen, &hdr, &dec));
        sink.checkFalse("DecodeSnapshotV3Packet rejects null payloadOut",
                        DecodeSnapshotV3Packet(baseWire, baseLen, &hdr, nullptr));
        sink.checkEq("EncodeSnapshotV3Packet rejects null output buffer",
                     EncodeSnapshotV3Packet(valid, 1u, 2u, 3u, 4u, nullptr, kMaxCompactPacketBytes),
                     static_cast<size_t>(0u));
        sink.checkFalse("DecodeSnapshotV3Packet rejects > kMaxCompactPacketBytes",
                        DecodeSnapshotV3Packet(tmp, kMaxCompactPacketBytes + 1u, &hdr, &dec));
    });
}

TEST(OpenPartySyncModule, StubBuilder) {
    allure::test()
        .name("Open-party sync arbiter detour stub emits exact 33-byte trampoline")
        .description(
            "To intercept incoming multiplayer messages in the game engine, the native sync stub "
            "must preserve registers and flags around the C++ handler call and reject short buffers.\n\n"
            "**Technical terms:**\n\n"
            "1. `BuildOpenPartySyncStub` — emits the 33-byte x86 `pushad`/`pushfd` message hook trampoline.\n"
            "2. `kOpenPartySyncStubCodeBytes` — expected 33-byte stub code length.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Arbiter detour stub machine code emission")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    unsigned char stub[kOpenPartySyncStubLength] = {};
    unsigned written = 0u;

    allure::step("Emit 33-byte detour stub and verify prologue/epilogue bytes", [&]() {
        written = lss::open_sync::BuildOpenPartySyncStub(
            stub, sizeof(stub), 0x004A0000u, 0x12345678u, 0x00449996u);
        std::ostringstream oss;
        oss << "{\n  \"written_bytes\": " << written << ",\n  \"expected_bytes\": "
            << kOpenPartySyncStubCodeBytes << "\n}";
        lss::test::AttachJson("Arbiter detour stub metrics", oss.str());

        lss::test::CheckEq("Stub builder emits 33 bytes", written, kOpenPartySyncStubCodeBytes);
        lss::test::CheckEq("Byte 0 is pushad (0x60)", stub[0], static_cast<unsigned char>(0x60u));
        lss::test::CheckEq("Byte 1 is pushfd (0x9C)", stub[1], static_cast<unsigned char>(0x9Cu));
        lss::test::CheckEq("Byte 10 is mov eax (0xB8)", stub[10], static_cast<unsigned char>(0xB8u));
        lss::test::CheckEq("Byte 20 is popfd (0x9D)", stub[20], static_cast<unsigned char>(0x9Du));
        lss::test::CheckEq("Byte 21 is popad (0x61)", stub[21], static_cast<unsigned char>(0x61u));
        lss::test::CheckEq("Byte 22 is push ebp (0x55)", stub[22], static_cast<unsigned char>(0x55u));
        lss::test::CheckEq("Byte 28 is jmp rel32 (0xE9)", stub[28], static_cast<unsigned char>(0xE9u));
    });

    allure::step("Reject invalid buffers, null VAs, uint32 wraparound, and out-of-range rel32", [&]() {
        lss::test::CheckEq("Null output buffer rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               nullptr, sizeof(stub), 0x004A0000u, 0x12345678u, 0x00449996u),
                           0u);
        lss::test::CheckEq("10-byte buffer rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               stub, 10u, 0x004A0000u, 0x12345678u, 0x00449996u),
                           0u);
        lss::test::CheckEq("Null stubVa rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               stub, sizeof(stub), 0u, 0x12345678u, 0x00449996u),
                           0u);
        lss::test::CheckEq("Null handlerVa rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               stub, sizeof(stub), 0x004A0000u, 0u, 0x00449996u),
                           0u);
        lss::test::CheckEq("Null resumeVa rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               stub, sizeof(stub), 0x004A0000u, 0x12345678u, 0u),
                           0u);
        lss::test::CheckEq("Wraparound stubVa 0xFFFFFFF0 rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               stub, sizeof(stub), 0xFFFFFFF0u, 0x12345678u, 0xFFFF0000u),
                           0u);
        lss::test::CheckEq("Out-of-range resumeVa rejected with 0",
                           lss::open_sync::BuildOpenPartySyncStub(
                               stub, sizeof(stub), 0x004A0000u, 0x12345678u, 0x90000000u),
                           0u);
    });
}

TEST(OpenPartySyncModule, HelloCompatibilityAndWireRoundtrip) {
    allure::test()
        .name("Hello compatibility classifier and Hello wire codec roundtrip across proto 1..3")
        .description(
            "Before exchanging lobby profiles, peers compare mod product, version, and protocol "
            "version via Hello frames. Version mismatches must be classified accurately and malformed "
            "Hello packets rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `ComparePeerHelloCompat` — classifies `Compatible`, `DifferentMod`, `VersionOlder`, `VersionNewer`.\n"
            "2. `EncodeHelloPacket` / `DecodeHelloPacket` — 52-byte Hello/HelloAck wire codec.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Hello compatibility classification and wire codec")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    auto makeHello = [](uint8_t proto, uint8_t prod, uint16_t maj, uint16_t min, uint16_t pat,
                        uint8_t mode = LSS_MODE_AI, uint8_t editing = 0u) -> HelloPayload {
        HelloPayload p = {};
        p.protoVersion = proto;
        p.productId = prod;
        p.major = maj;
        p.minor = min;
        p.patch = pat;
        p.globalMode = mode;
        p.peerEditing = editing;
        return p;
    };

    allure::step("Classify exact match, mod mismatch, older, and newer versions", [&]() {
        const auto maj = static_cast<uint16_t>(lss::version::kMajor);
        const auto min = static_cast<uint16_t>(lss::version::kMinor);
        const auto pat = static_cast<uint16_t>(lss::version::kPatch);
        const HelloPayload exact = makeHello(
            static_cast<uint8_t>(lss::version::kProductProtoV2),
            static_cast<uint8_t>(lss::version::kProductLss),
            maj, min, pat);
        lss::test::CheckEq("Exact match returns Compatible",
                           static_cast<unsigned>(ComparePeerHelloCompat(exact)),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        lss::test::CheckEq("LSSFS remote rejected as DifferentMod",
                           static_cast<unsigned>(ComparePeerHelloCompat(
                               makeHello(2u, static_cast<uint8_t>(lss::version::kProductLssFs), maj, min, pat))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::DifferentMod));
        lss::test::CheckEq("Older 0.9.9 classified VersionOlder",
                           static_cast<unsigned>(ComparePeerHelloCompat(makeHello(2u, 1u, 0u, 9u, 9u))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::VersionOlder));
        lss::test::CheckEq("Older proto 1 classified VersionOlder",
                           static_cast<unsigned>(ComparePeerHelloCompat(makeHello(1u, 1u, maj, min, pat))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::VersionOlder));
        lss::test::CheckEq("Newer patch classified VersionNewer",
                           static_cast<unsigned>(ComparePeerHelloCompat(makeHello(2u, 1u, maj, min, static_cast<uint16_t>(pat + 1u)))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::VersionNewer));
        lss::test::CheckEq("Newer minor classified VersionNewer",
                           static_cast<unsigned>(ComparePeerHelloCompat(makeHello(2u, 1u, maj, static_cast<uint16_t>(min + 1u), 0u))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::VersionNewer));
        lss::test::CheckEq("Newer major classified VersionNewer",
                           static_cast<unsigned>(ComparePeerHelloCompat(makeHello(2u, 1u, static_cast<uint16_t>(maj + 1u), 0u, 0u))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::VersionNewer));
        lss::test::CheckEq("Newer proto 3 classified VersionNewer",
                           static_cast<unsigned>(ComparePeerHelloCompat(makeHello(3u, 1u, maj, min, pat))),
                           static_cast<unsigned>(lss::GuestModCompatStatus::VersionNewer));
        lss::test::CheckEq("Proto v3 against expected v3 is Compatible",
                           static_cast<unsigned>(ComparePeerHelloCompat(
                               makeHello(3u, lss::version::kProductThirdVariant, maj, min, pat),
                               lss::version::kProductThirdVariant, lss::version::kProductProtoV3)),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
    });

    allure::step("Roundtrip EncodeHelloPacket/DecodeHelloPacket across protoVersion 1..3 and reject bad frames", [&]() {
        for (uint8_t proto = 1u; proto <= 3u; ++proto) {
            const uint8_t opcode = (proto % 2u == 0u) ? kOpHello : kOpHelloAck;
            HelloPayload in = makeHello(proto, 1u, 1u, 2u, 3u, LSS_MODE_AI, 1u);
            in.flags = 0x1234u;
            uint8_t buf[128] = {};
            const size_t n = EncodeHelloPacket(
                opcode, in, 0x11112222u, 0x33334444u, 0x55556666u, 0x77778888u, buf, sizeof(buf));
            WirePacketHeader hdr = {};
            HelloPayload out = {};
            lss::test::CheckEq("Hello packet size is header + body", n, kSyncHeaderBytes + kHelloBodyBytes);
            lss::test::CheckTrue("DecodeHelloPacket succeeds", DecodeHelloPacket(buf, n, &hdr, &out));
            lss::test::CheckEq("Decoded opcode matches", hdr.opcode, opcode);
            lss::test::CheckEq("Decoded partyUidLo matches", hdr.partyUidLo, 0x11112222u);
            lss::test::CheckEq("Decoded partyUidHi matches", hdr.partyUidHi, 0x33334444u);
            lss::test::CheckEq("Decoded senderUidLo matches", hdr.senderUidLo, 0x55556666u);
            lss::test::CheckEq("Decoded senderUidHi matches", hdr.senderUidHi, 0x77778888u);
            lss::test::CheckEq("Decoded protoVersion matches", out.protoVersion, proto);
            lss::test::CheckEq("Decoded globalMode matches", out.globalMode, static_cast<uint8_t>(LSS_MODE_AI));
            lss::test::CheckEq("Decoded peerEditing matches", out.peerEditing, static_cast<uint8_t>(1u));
            lss::test::CheckEq("Decoded flags match", out.flags, static_cast<uint16_t>(0x1234u));

            WirePacketHeader badHdr = {};
            HelloPayload badOut = {};
            lss::test::CheckFalse("Truncated Hello rejected", DecodeHelloPacket(buf, n - 1u, &badHdr, &badOut));
            uint8_t corrupt[128] = {};
            std::memcpy(corrupt, buf, n);
            corrupt[n - 1u] ^= 0xFFu;
            lss::test::CheckFalse("Corrupt CRC Hello rejected", DecodeHelloPacket(corrupt, n, &badHdr, &badOut));

            uint8_t badOp[128] = {};
            const size_t ctrlLen = EncodeControlPacket(
                kOpSyncAck, 0u, 1u, 2u, 3u, 4u, 5u, 5u, badOp, sizeof(badOp));
            lss::test::CheckTrue("Control packet encoded", ctrlLen > 0u);
            lss::test::CheckFalse("Non-Hello opcode rejected by DecodeHelloPacket",
                                  DecodeHelloPacket(badOp, ctrlLen, &badHdr, &badOut));
        }

        const HelloPayload inviteBase = makeHello(
            static_cast<uint8_t>(lss::version::kProductProtoV2),
            static_cast<uint8_t>(lss::version::kProductLss),
            1u, 0u, 0u, LSS_MODE_VANILLA, 0u);
        uint8_t baseWire[256] = {};
        uint8_t inviteWire[256] = {};
        uint8_t ackWire[256] = {};
        const size_t baseLen = EncodeHelloWithProfilePacket(
            kOpHello, inviteBase, nullptr, 0x11112222u, 0x33334444u,
            0x55556666u, 0x77778888u, baseWire, sizeof(baseWire), nullptr, nullptr, 1u, 0u, 0u);
        const size_t inviteLen = EncodeHelloWithProfilePacket(
            kOpHello, inviteBase, nullptr, 0x11112222u, 0x33334444u,
            0x55556666u, 0x77778888u, inviteWire, sizeof(inviteWire), nullptr, nullptr, 1u, 0u, 0x8D7F99DCu);
        const size_t ackLen = EncodeHelloWithProfilePacket(
            kOpHelloAck, inviteBase, nullptr, 0x11112222u, 0x33334444u,
            0x55556666u, 0x77778888u, ackWire, sizeof(ackWire), nullptr, nullptr, 1u, 0u, 0x8D7F99DCu);
        lss::test::CheckEq("Zero invite ID keeps baseline length", baseLen, ackLen);
        lss::test::CheckEq("Nonzero invite ID adds 4 trailing bytes", inviteLen, baseLen + 4u);

        WirePacketHeader inviteHdr = {};
        HelloPayload inviteOut = {};
        uint32_t decodedId = 1u;
        lss::test::CheckTrue("Baseline Hello decodes zero invite ID",
                             DecodeHelloWithProfilePacket(baseWire, baseLen, &inviteHdr, &inviteOut,
                                                          nullptr, nullptr, nullptr, &decodedId) &&
                             (inviteHdr.flags & kHelloFlagHasInviteLobbyId) == 0u &&
                             decodedId == 0u);
        lss::test::CheckTrue("HelloAck ignores invite ID flag",
                             DecodeHelloWithProfilePacket(ackWire, ackLen, &inviteHdr, &inviteOut,
                                                          nullptr, nullptr, nullptr, &decodedId) &&
                             (inviteHdr.flags & kHelloFlagHasInviteLobbyId) == 0u &&
                             decodedId == 0u);
        lss::test::CheckTrue("Hello with kHelloFlagHasInviteLobbyId roundtrips lobby ID",
                             DecodeHelloWithProfilePacket(inviteWire, inviteLen, &inviteHdr, &inviteOut,
                                                          nullptr, nullptr, nullptr, &decodedId) &&
                             (inviteHdr.flags & kHelloFlagHasInviteLobbyId) != 0u &&
                             decodedId == 0x8D7F99DCu);
        lss::test::CheckFalse("Truncated kHelloFlagHasInviteLobbyId Hello rejected",
                              DecodeHelloWithProfilePacket(inviteWire, inviteLen - 1u, &inviteHdr, &inviteOut,
                                                           nullptr, nullptr, nullptr, &decodedId));
    });
}

struct ProductCompatCase {
    const char* caseId;
    unsigned remoteProduct;
    unsigned localProduct;
    lss::GuestModCompatStatus expected;
};

inline void PrintTo(const ProductCompatCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct CaseParamName {
    template <typename T>
    std::string operator()(const ::testing::TestParamInfo<T>& info) const {
        return info.param.caseId;
    }
};

class MultiProductHelloCompatMatrixSuite : public ::testing::TestWithParam<ProductCompatCase> {};

TEST_P(MultiProductHelloCompatMatrixSuite, EnforcesStrictProductMatching) {
    const ProductCompatCase& tc = GetParam();
    const std::string title = std::string("Hello product compatibility: ") +
                              ProductName(tc.remoteProduct) + " vs " + ProductName(tc.localProduct);

    allure::test()
        .name(title)
        .description(
            "In multiplayer lobbies, Retribution (`LSS`), Final Stand (`LSSFS`), and a third variant "
            "must never treat a different mod product as compatible.\n\n"
            "**Technical terms:**\n\n"
            "1. `ComparePeerHelloCompat` — enforces strict equality on `productId` before checking version.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("3x3 multi-product compatibility matrix")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("remote_product", ProductName(tc.remoteProduct))
        .parameter("local_product", ProductName(tc.localProduct))
        .hiddenParameter("value", tc.caseId);

    HelloPayload probe = {};
    probe.protoVersion = static_cast<uint8_t>(lss::version::kProductProtoV2);
    probe.productId = static_cast<uint8_t>(tc.remoteProduct);
    probe.major = static_cast<uint16_t>(lss::version::kMajor);
    probe.minor = static_cast<uint16_t>(lss::version::kMinor);
    probe.patch = static_cast<uint16_t>(lss::version::kPatch);
    probe.globalMode = LSS_MODE_AI;

    lss::GuestModCompatStatus actual = lss::GuestModCompatStatus::None;
    allure::step("Evaluate ComparePeerHelloCompat across product pair", [&]() {
        actual = ComparePeerHelloCompat(probe, tc.localProduct, lss::version::kProductProtoV2);
        std::ostringstream oss;
        oss << "{\n"
            << "  \"remote_product\": \"" << ProductName(tc.remoteProduct) << "\",\n"
            << "  \"local_product\": \"" << ProductName(tc.localProduct) << "\",\n"
            << "  \"actual\": \"" << CompatName(actual) << "\",\n"
            << "  \"expected\": \"" << CompatName(tc.expected) << "\"\n"
            << "}";
        lss::test::AttachJson("Product compatibility evaluation", oss.str());
    });

    allure::step("Verify compatibility status matches matrix expectation", [&]() {
        lss::test::CheckEq("Compatibility status matches",
                           static_cast<unsigned>(actual), static_cast<unsigned>(tc.expected));
    });
}

std::vector<ProductCompatCase> BuildProductCompatMatrix() {
    const unsigned products[3] = {
        lss::version::kProductLss,
        lss::version::kProductLssFs,
        lss::version::kProductThirdVariant
    };
    static const char* const kIds[9] = {
        "LSS_vs_LSS", "LSS_vs_LSSFS", "LSS_vs_Third",
        "LSSFS_vs_LSS", "LSSFS_vs_LSSFS", "LSSFS_vs_Third",
        "Third_vs_LSS", "Third_vs_LSSFS", "Third_vs_Third"
    };
    std::vector<ProductCompatCase> cases;
    size_t idx = 0u;
    for (unsigned a : products) {
        for (unsigned b : products) {
            const lss::GuestModCompatStatus expected = (a == b)
                ? lss::GuestModCompatStatus::Compatible
                : lss::GuestModCompatStatus::DifferentMod;
            cases.push_back({kIds[idx++], a, b, expected});
        }
    }
    return cases;
}

INSTANTIATE_TEST_SUITE_P(
    ProductMatrix,
    MultiProductHelloCompatMatrixSuite,
    ::testing::ValuesIn(BuildProductCompatMatrix()),
    CaseParamName());

TEST(OpenPartySyncModule, CompactV3SnapshotAndCustomNecron) {
    allure::test()
        .name("Compact proto v3 snapshots pack 2/3-human rosters and CUSTOM Necron Overlord within 1536 bytes")
        .description(
            "Steam lobby broadcasts for proto v3 are bounded to 1536 bytes. Full 2-human + AI_RANDOM "
            "with 8 paints, 3-human rosters, and CUSTOM Necron Overlord (`hero10`) must encode under "
            "1536 bytes and roundtrip accurately.\n\n"
            "**Technical terms:**\n\n"
            "1. `EncodeSnapshotV3Packet` / `DecodeSnapshotV3Packet` — compact proto v3 wire codec.\n"
            "2. `kMaxCompactPacketBytes` — 1536-byte Steam lobby payload budget.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Proto v3 compact snapshot packing and Necron Overlord roundtrip")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    TestSink sink;
    RunCompactV3SnapshotPacket(sink);

    sink.step("Validate and roundtrip SyncSnapshotV3Payload for CUSTOM Necron Overlord", [&]() {
        SyncSnapshotV3Payload v3 = MakeValidV3Snapshot(201u, LSS_SLOT_AI_CUSTOM, 1u);
        std::strcpy(v3.session.slots[1].hero, "hero10");
        v3.session.slots[1].gear_count = 1u;
        v3.session.slots[1].gear[0] = 430u;
        v3.hostSlot.heroIndex = 3u;
        v3.hostSlot.level = 20u;
        v3.hostSlot.gearCount = 1u;
        v3.hostSlot.hasPaint = 0u;
        v3.hostSlot.chapterKey[0] = '\0';
        v3.hostSlot.items[0] = {150u, 0u};
        v3.guestSlots[0].heroIndex = 6u;
        v3.guestSlots[0].gearCount = 1u;
        v3.guestSlots[0].hasPaint = 0u;
        v3.guestSlots[0].chapterKey[0] = '\0';
        v3.guestSlots[0].items[0] = {201u, 1u};
        v3.hasArenaKey = true;
        std::strcpy(v3.arenaKey, "survive_lssfs_anvil");
        v3.customPaint.race = 7u;
        v3.customPaint.ordinal = 10u;
        std::strcpy(v3.customPaint.hero, "hero10");
        std::strcpy(v3.customPaint.chapter_key, "Necron_Nephrekh");

        uint8_t wire[kMaxCompactPacketBytes] = {};
        const size_t len = EncodeSnapshotV3Packet(
            v3, 0x12345678u, 0u, v3.hostSlot.uidLo, 0u, wire, sizeof(wire));
        WirePacketHeader hdr = {};
        SyncSnapshotV3Payload dec = {};

        sink.checkTrue("Necron Overlord v3 payload validates", ValidateSnapshotV3Payload(v3));
        sink.checkTrue("Encoded length exceeds header", len > kSyncHeaderBytes);
        sink.checkTrue("Encoded length fits <= kMaxCompactPacketBytes", len <= kMaxCompactPacketBytes);
        sink.checkTrue("DecodeSnapshotV3Packet succeeds", DecodeSnapshotV3Packet(wire, len, &hdr, &dec));
        sink.checkEq("Slot 1 kind is LSS_SLOT_AI_CUSTOM", dec.session.slots[1].kind, static_cast<LssU32>(LSS_SLOT_AI_CUSTOM));
        sink.checkEq("Slot 1 hero token is hero10", std::strcmp(dec.session.slots[1].hero, "hero10"), 0);
        sink.checkTrue("Custom paint present", dec.hasCustomPaint);
        sink.checkEq("Custom paint hero is hero10", std::strcmp(dec.customPaint.hero, "hero10"), 0);
    });
}

TEST(OpenPartySyncModule, BlueprintBasenameResolution) {
    allure::test()
        .name("BlueprintBasename strips Windows and POSIX paths while handling empty and null inputs")
        .description(
            "When normalizing hero blueprint identifiers across platforms and wire packets, "
            "`BlueprintBasename` extracts the final token cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `BlueprintBasename` — returns substring after final `\\\\` or `/` separator.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Blueprint basename extraction")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify backslash, forward-slash, bare, empty, and null paths", [&]() {
        const char* necronSlash =
            lss::BlueprintBasename("sbps\\core\\race_necron\\survive\\necron_overlord_hero");
        const char* forwardSlash =
            lss::BlueprintBasename("sbps/races/eldar/troops/farseer_hero");
        const char* bare = lss::BlueprintBasename("necron_overlord_hero");
        const char* empty = lss::BlueprintBasename("");
        const char* nullRes = lss::BlueprintBasename(nullptr);

        lss::test::CheckTrue("Backslash blueprint resolves basename",
                             necronSlash && std::strcmp(necronSlash, "necron_overlord_hero") == 0);
        lss::test::CheckTrue("Forward-slash blueprint resolves basename",
                             forwardSlash && std::strcmp(forwardSlash, "farseer_hero") == 0);
        lss::test::CheckTrue("Bare token returned unchanged",
                             bare && std::strcmp(bare, "necron_overlord_hero") == 0);
        lss::test::CheckTrue("Empty path returns empty string", empty && empty[0] == '\0');
        lss::test::CheckTrue("Null path returns empty string", nullRes && nullRes[0] == '\0');
    });
}

TEST(OpenPartySyncModule, TwoHumanPaintSnapshots) {
    allure::test()
        .name("Two-human v1 snapshot preserves host, guest, and AI palettes and rejects incomplete materials")
        .description(
            "When two human players start a match together with a custom AI companion, each player's "
            "army painter palette and the AI's palette must serialize independently.\n\n"
            "**Technical terms:**\n\n"
            "1. `hostPaint` / `guestPaint` / `customPaint` — separate paint and palette payloads in `SyncSnapshotPayload`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Two-human palette snapshot serialization")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    TestSink sink;
    RunTwoHumanPaintSnapshots(sink);
}

// =============================================================================
// Integration Tests: Parameterized Handshake Shapes (v1 & v3)
// =============================================================================

struct HandshakeShapeCase {
    const char* caseId;
    bool useV3;
    unsigned secondKind;
    unsigned origAiSlot;
};

inline void PrintTo(const HandshakeShapeCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class HandshakeShapeSuite : public ::testing::TestWithParam<HandshakeShapeCase> {};

TEST_P(HandshakeShapeSuite, HostAndGuestSyncHandshake) {
    const HandshakeShapeCase& tc = GetParam();
    const std::string title = std::string("Handshake shape (") +
                              (tc.useV3 ? "v3" : "v1") + "): " +
                              SlotKindName(tc.secondKind) + ", origAiSlot=" +
                              std::to_string(tc.origAiSlot);

    allure::test()
        .name(title)
        .description(
            "At match start in AI mode, the host freezes the lobby snapshot and broadcasts it to the "
            "guest. The guest validates the session, activates local readback mirrors for AI/host "
            "profiles and paints, and replies with an ACK identifying its party member UID.\n\n"
            "This test verifies that across both v1 and compact v3 protocols:\n\n"
            "1. host broadcasts `0xA1` and keeps `ReadAckedGuestUid` unavailable until `0xA2` arrives;\n"
            "2. guest activates the session, serves matching slot kind, `origAiSlot`, random/custom "
            "paints, and host bank/paint, and replies with `0xA2` ACK;\n"
            "3. host resolves the exact guest UID even when the transport envelope carries a peer index "
            "or a zero header sender UID, and clears it on `ClearHostSync`.\n\n"
            "**Technical terms:**\n\n"
            "1. `BeginHostSync` / `BeginHostSyncV3` — initiates host `0xA1` snapshot broadcast.\n"
            "2. `kOpSyncAck` (`0xA2`) — guest confirmation unlocking host `Acked` state.\n"
            "3. `origAiSlot` — original AI slot index (`0` or `1`) preserved across open-seat swaps.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("v1 and v3 host-guest handshake across slot shapes")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("protocol", tc.useV3 ? "v3_compact" : "v1")
        .parameter("companion_slot", SlotKindName(tc.secondKind))
        .parameter("orig_ai_slot", std::to_string(tc.origAiSlot))
        .hiddenParameter("value", tc.caseId);

    OpenPartySyncState host, guest;
    WireLog log;
    const auto hostParty = MakeParty(true, 2u);
    const auto guestParty = MakeParty(false, 2u);
    const unsigned generation = 100u + tc.secondKind * 2u + tc.origAiSlot + (tc.useV3 ? 20u : 0u);
    const SyncSnapshotPayload payloadV1 = MakePayload(tc.secondKind, tc.origAiSlot, generation);
    const SyncSnapshotV3Payload payloadV3 = MakeValidV3Snapshot(generation, tc.secondKind, tc.origAiSlot);

    allure::step("Begin host sync and verify WaitingAck before ACK", [&]() {
        const bool began = tc.useV3
            ? host.BeginHostSyncV3(hostParty, payloadV3, 1000u, log.Ports())
            : host.BeginHostSync(hostParty, payloadV1, 1000u, log.Ports());
        lss::test::CheckTrue("Host begin sync succeeds", began);
        unsigned ackedLo = 1u, ackedHi = 1u;
        lss::test::CheckFalse("Acked guest UID unavailable before ACK",
                              host.ReadAckedGuestUid(&ackedLo, &ackedHi));
        lss::test::CheckEq("Host status is WaitingAck",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::WaitingAck));
        lss::test::CheckEq("Host sent 1 initial frame", log.sent.size(), static_cast<size_t>(1u));
        lss::test::CheckFalse("Initial snapshot is broadcast (not direct toHost)", log.sent[0].toHost);
    });

    allure::step("Deliver 0xA1 snapshot to guest and verify mirrored session and paints", [&]() {
        lss::test::CheckTrue("Guest accepts valid 0xA1 snapshot",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                1020u, log.Ports()));
        lss::test::CheckTrue("Guest becomes active", guest.HasActiveGuestSession());
        lss::test::CheckEq("Guest emitted 0xA2 ACK frame", log.sent.size(), static_cast<size_t>(2u));
        lss::test::CheckTrue("0xA2 ACK directed toHost", log.sent[1].toHost);

        LssSessionStateV1 guestSession = {};
        lss::test::CheckTrue("Guest serves active session", guest.ReadActiveGuestSession(&guestSession));
        lss::test::CheckEq("Guest slot 0 is HUMAN", guestSession.slots[0].kind, static_cast<LssU32>(LSS_SLOT_HUMAN));
        lss::test::CheckEq("Guest slot 1 matches configured kind",
                           guestSession.slots[1].kind, static_cast<LssU32>(tc.secondKind));
        lss::test::CheckEq("Guest active origAiSlot matches", guest.ActiveOrigAiSlot(), tc.origAiSlot);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"protocol\": \"" << (tc.useV3 ? "v3" : "v1") << "\",\n"
            << "  \"slot_1_kind\": \"" << SlotKindName(tc.secondKind) << "\",\n"
            << "  \"orig_ai_slot\": " << tc.origAiSlot << ",\n"
            << "  \"snapshot_bytes\": " << log.sent[0].bytes.size() << "\n"
            << "}";
        lss::test::AttachJson("Activated guest handshake state", oss.str());

        if (tc.secondKind == LSS_SLOT_AI_RANDOM) {
            LssFrozenRandomPaintV1 rp = {};
            lss::test::CheckTrue("Guest serves random paint on world slot 3",
                                 guest.ReadActiveGuestRandomPaint(3u, 0u, &rp) && rp.valid == 1u);
            lss::test::CheckFalse("Guest rejects random paint query on world slot 2",
                                  guest.ReadActiveGuestRandomPaint(2u, 0u, &rp));
        }
        if (tc.secondKind == LSS_SLOT_AI_CUSTOM) {
            LssFrozenAiPaintV1 cp = {};
            LssFrozenHostProfileBankV1 bank = {};
            lss::LocalHostPaint hp = {};
            lss::test::CheckTrue("Guest serves custom AI paint on slot 3",
                                 guest.ReadActiveGuestAiPaint(3u, &cp) && cp.has_paint == 1u);
            lss::test::CheckEq("Guest serves host bank",
                               guest.ReadActiveGuestHostBank(&bank), LSS_FROZEN_HOST_QUERY_AVAILABLE);
            lss::test::CheckEq("Host Captain level equals 17",
                               bank.profiles[1][lss::HERO_CAPTAIN].profile.level, 17u);
            lss::test::CheckTrue("Guest serves host paint",
                                 guest.ReadActiveGuestHostPaint(guestSession, &hp));
            lss::test::CheckEq("Host paint chapter matches Ultramarines",
                               std::strcmp(hp.chapter_key, "Space_Marines_Ultramarines"), 0);
        }

        lss::test::CheckFalse("Host party ignores incoming 0xA1 snapshot",
                              guest.OnWirePacket(hostParty, 0u, 0u,
                                                 log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                 1025u, log.Ports()));
    });

    allure::step("Complete host ACK transition, ClearHostSync, and zero-sender fallback ACK", [&]() {
        lss::test::CheckTrue("Host accepts 0xA2 ACK with transport peer id envelope",
                             host.OnWirePacket(hostParty, 3u, 0u,
                                               log.sent[1].bytes.data(), log.sent[1].bytes.size(),
                                               1040u, log.Ports()));
        lss::test::CheckEq("Host transitions to Acked",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::Acked));
        lss::test::CheckEq("Host origAiSlot matches", host.ActiveOrigAiSlot(), tc.origAiSlot);

        unsigned ackedLo = 0u, ackedHi = 0u;
        lss::test::CheckTrue("ReadAckedGuestUid succeeds", host.ReadAckedGuestUid(&ackedLo, &ackedHi));
        lss::test::CheckEq("Acked guest UID matches party member 1 (not peer id 3)", ackedLo, 0xB1F5EAu);
        lss::test::CheckEq("Acked guest UID hi equals 0", ackedHi, 0u);

        host.ClearHostSync();
        lss::test::CheckFalse("Acked guest UID cleared after ClearHostSync",
                              host.ReadAckedGuestUid(&ackedLo, &ackedHi));

        OpenPartySyncState hostFallback;
        WireLog fallbackLog;
        const bool beganFb = tc.useV3
            ? hostFallback.BeginHostSyncV3(hostParty, payloadV3, 1000u, fallbackLog.Ports())
            : hostFallback.BeginHostSync(hostParty, payloadV1, 1000u, fallbackLog.Ports());
        lss::test::CheckTrue("Begin fallback ACK host sync", beganFb);
        uint8_t zeroSenderAck[kSyncHeaderBytes] = {};
        const size_t fallbackAckLen = EncodeControlPacket(
            kOpSyncAck, tc.origAiSlot,
            hostParty.partyUidLo, hostParty.partyUidHi,
            0u, 0u,
            generation, generation,
            zeroSenderAck, sizeof(zeroSenderAck));
        lss::test::CheckEq("Fallback ACK control packet is 40 bytes", fallbackAckLen, kSyncHeaderBytes);
        lss::test::CheckTrue("Host accepts 0xA2 with zero header sender",
                             hostFallback.OnWirePacket(hostParty, 3u, 0u, zeroSenderAck, fallbackAckLen,
                                                       1050u, fallbackLog.Ports()));
        lss::test::CheckTrue("Fallback ACK resolves guest UID",
                             hostFallback.ReadAckedGuestUid(&ackedLo, &ackedHi));
        lss::test::CheckEq("Fallback ACK resolves member 1 UID", ackedLo, 0xB1F5EAu);
        lss::test::CheckEq("Fallback ACK resolves UID hi 0", ackedHi, 0u);
    });
}

std::vector<HandshakeShapeCase> BuildHandshakeShapeCases() {
    std::vector<HandshakeShapeCase> cases;
    const unsigned kinds[3] = {LSS_SLOT_EMPTY, LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_CUSTOM};
    static const char* const kIds[12] = {
        "V1_Empty_Orig0", "V1_Empty_Orig1",
        "V1_AiRandom_Orig0", "V1_AiRandom_Orig1",
        "V1_AiCustom_Orig0", "V1_AiCustom_Orig1",
        "V3_Empty_Orig0", "V3_Empty_Orig1",
        "V3_AiRandom_Orig0", "V3_AiRandom_Orig1",
        "V3_AiCustom_Orig0", "V3_AiCustom_Orig1"
    };
    size_t idx = 0u;
    for (bool useV3 : {false, true}) {
        for (unsigned kind : kinds) {
            for (unsigned orig = 0u; orig < 2u; ++orig) {
                cases.push_back({kIds[idx++], useV3, kind, orig});
            }
        }
    }
    return cases;
}

INSTANTIATE_TEST_SUITE_P(
    HandshakeShapes,
    HandshakeShapeSuite,
    ::testing::ValuesIn(BuildHandshakeShapeCases()),
    CaseParamName());

// =============================================================================
// Integration Tests: State Machine, Lobby Sync, and Multi-Human Lockstep
// =============================================================================

TEST(OpenPartySyncIntegration, RetransmitTimeoutCancelAndLeave) {
    allure::test()
        .name("Host retransmit timer, 5s timeout, explicit cancel, party UID mismatch, and leave cleanup")
        .description(
            "When a guest drops or delays responses during countdown sync, the host retransmits "
            "every 250ms, times out at 5000ms with a cancel packet, and both peers clear active "
            "sync state if a member leaves or the host returns to a different party.\n\n"
            "**Technical terms:**\n\n"
            "1. `kRetransmitIntervalMs` (250ms) / `kAckTimeoutMs` (5000ms) — sync retry and timeout windows.\n"
            "2. `kOpSyncCancel` (`0xA3`) — cancel control packet clearing guest session.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Sync retransmit, timeout, cancellation, and party departure")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    OpenPartySyncState host, guest;
    WireLog log;
    const auto hostParty = MakeParty(true, 2u);
    const auto guestParty = MakeParty(false, 2u);
    const SyncSnapshotPayload payload = MakePayload(LSS_SLOT_AI_RANDOM, 1u, 33u);

    allure::step("Verify 250ms retransmit interval and 5000ms timeout broadcasting 0xA3", [&]() {
        lss::test::CheckTrue("Begin host sync", host.BeginHostSync(hostParty, payload, 1000u, log.Ports()));
        host.Tick(hostParty, 1249u, log.Ports());
        lss::test::CheckEq("Zero retransmits at 249ms", host.HostRetransmitCount(), 0u);
        lss::test::CheckEq("Still 1 frame sent at 249ms", log.sent.size(), static_cast<size_t>(1u));
        host.Tick(hostParty, 1250u, log.Ports());
        lss::test::CheckEq("1 retransmit at 250ms", host.HostRetransmitCount(), 1u);
        lss::test::CheckEq("2 frames sent at 250ms", log.sent.size(), static_cast<size_t>(2u));
        host.Tick(hostParty, 6000u, log.Ports());
        lss::test::CheckEq("Host times out at 5000ms",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::TimedOut));
        lss::test::CheckEq("Timeout broadcasts 0xA3 cancel", log.sent.back().bytes[0], kOpSyncCancel);
    });

    allure::step("Verify explicit CancelHostSync clears active guest session", [&]() {
        WireLog cancelLog;
        lss::test::CheckTrue("Re-arm host sync", host.BeginHostSync(hostParty, payload, 2000u, cancelLog.Ports()));
        lss::test::CheckTrue("Guest activates before cancel",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                cancelLog.sent[0].bytes.data(), cancelLog.sent[0].bytes.size(),
                                                2010u, cancelLog.Ports()));
        host.CancelHostSync(hostParty, cancelLog.Ports());
        lss::test::CheckEq("Host enters Cancelled",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::Cancelled));
        lss::test::CheckEq("Cancel sends 0xA3", cancelLog.sent.back().bytes[0], kOpSyncCancel);
        lss::test::CheckTrue("Guest processes 0xA3 cancel",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                cancelLog.sent.back().bytes.data(),
                                                cancelLog.sent.back().bytes.size(),
                                                2020u, cancelLog.Ports()));
        lss::test::CheckFalse("Guest session cleared", guest.HasActiveGuestSession());
    });

    allure::step("Verify mismatched party UID rejection, 1-member drop, and foreign party cancel guard", [&]() {
        WireLog leaveLog;
        lss::test::CheckTrue("Begin fresh sync",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_AI_RANDOM, 1u, 34u),
                                                3000u, leaveLog.Ports()));
        const auto wrongParty = MakeParty(false, 2u, 0xDEADu, 0xBEEFu);
        lss::test::CheckFalse("Guest rejects mismatched party UID",
                              guest.OnWirePacket(wrongParty, 0x9C4132u, 0u,
                                                 leaveLog.sent[0].bytes.data(), leaveLog.sent[0].bytes.size(),
                                                 3010u, leaveLog.Ports()));
        lss::test::CheckFalse("Guest stays inactive", guest.HasActiveGuestSession());

        lss::test::CheckTrue("Guest activates on matching party",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                leaveLog.sent[0].bytes.data(), leaveLog.sent[0].bytes.size(),
                                                3015u, leaveLog.Ports()));
        lss::test::CheckTrue("Guest session active", guest.HasActiveGuestSession());

        host.Tick(MakeParty(true, 1u), 3050u, leaveLog.Ports());
        lss::test::CheckEq("Host cancels on 1-member drop",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::Cancelled));
        lss::test::CheckEq("Host sends 0xA3 on drop", leaveLog.sent.back().bytes[0], kOpSyncCancel);
        guest.Tick(MakeParty(false, 1u), 3060u, leaveLog.Ports());
        lss::test::CheckFalse("Guest clears session on 1-member drop", guest.HasActiveGuestSession());

        lss::test::CheckFalse("Host rejects BeginHostSync with 1 member",
                              host.BeginHostSync(MakeParty(true, 1u), payload, 4000u, leaveLog.Ports()));

        lss::test::CheckTrue("Re-arm old party", host.BeginHostSync(hostParty, payload, 5000u, leaveLog.Ports()));
        const size_t oldFrameCount = leaveLog.sent.size();
        host.CancelHostSync(MakeParty(true, 2u, 0xCCu, 0xDDu), leaveLog.Ports());
        lss::test::CheckEq("Host enters Cancelled on foreign party",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::Cancelled));
        lss::test::CheckEq("Foreign party cancel does not broadcast into new party",
                           leaveLog.sent.size(), oldFrameCount);
    });
}

TEST(OpenPartySyncIntegration, GuestMatchInternalUidBindAndRestore) {
    allure::test()
        .name("Guest binds MatchInternal party UID before ACK and restores it on cancel or leave")
        .description(
            "Before acknowledging a host snapshot, the guest must bind the host's party UID in "
            "`MatchInternal` so engine match setup aligns, and restore it when cancelled or leaving.\n\n"
            "**Technical terms:**\n\n"
            "1. `bindGuestMatchUid` / `restoreGuestMatchUid` — transport hooks synchronizing `MatchInternal` UID.\n"
            "2. `guest_mi_uid_bind_failed` — refusal reason when binding fails before ACK.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Guest MatchInternal UID bind and restore lifecycle")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    OpenPartySyncState host, guest;
    WireLog log;
    const auto hostParty = MakeParty(true, 2u, 0x0424BCADu, 0x00000000u);
    const auto guestParty = MakeParty(false, 2u, 0x0424BCADu, 0x00000000u);
    const SyncSnapshotPayload payload = MakePayload(LSS_SLOT_AI_RANDOM, 1u, 77u);

    allure::step("Refuse 0xA1 without ACK when bindGuestMatchUid fails", [&]() {
        lss::test::CheckTrue("Host begins sync", host.BeginHostSync(hostParty, payload, 1000u, log.Ports()));
        lss::test::CheckEq("Snapshot buffered", log.sent.size(), static_cast<size_t>(1u));

        log.failNextBind = true;
        lss::test::CheckFalse("Guest rejects 0xA1 when bind fails",
                              guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                 log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                 1010u, log.Ports()));
        lss::test::CheckFalse("Guest stays inactive", guest.HasActiveGuestSession());
        lss::test::CheckEq("Zero ACK sent on bind failure", log.sent.size(), static_cast<size_t>(1u));
        lss::test::CheckEq("Refusal equals guest_mi_uid_bind_failed",
                           std::strcmp(guest.LastRefusal(), "guest_mi_uid_bind_failed"), 0);
    });

    allure::step("Bind UID before ACK and handle idempotent 0xA1 retransmission", [&]() {
        lss::test::CheckTrue("Guest accepts 0xA1 once bind succeeds",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                1020u, log.Ports()));
        lss::test::CheckTrue("Guest session active", guest.HasActiveGuestSession());
        lss::test::CheckTrue("Bind seen before ACK", log.bindSeenBeforeAck);
        lss::test::CheckTrue("MI bound flag set", log.miBound);
        lss::test::CheckEq("Bound UID lo matches", log.boundUidLo, 0x0424BCADu);
        lss::test::CheckEq("Bound UID hi matches", log.boundUidHi, 0u);
        lss::test::CheckEq("0xA2 ACK transmitted", log.sent[1].bytes[0], kOpSyncAck);

        lss::test::CheckTrue("Retransmitted 0xA1 handled idempotently",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                1030u, log.Ports()));
        lss::test::CheckTrue("Session stays active", guest.HasActiveGuestSession());
        lss::test::CheckEq("bindCalls equals 3", log.bindCalls, 3u);
        lss::test::CheckEq("3 outbound frames recorded", log.sent.size(), static_cast<size_t>(3u));
    });

    allure::step("Restore MatchInternal UID on 0xA3 cancel and on party drop", [&]() {
        host.CancelHostSync(hostParty, log.Ports());
        lss::test::CheckEq("Host emits 0xA3 cancel", log.sent.back().bytes[0], kOpSyncCancel);
        lss::test::CheckTrue("Guest handles 0xA3 cancel",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1040u, log.Ports()));
        lss::test::CheckFalse("Guest inactive after cancel", guest.HasActiveGuestSession());
        lss::test::CheckFalse("MI unbound after cancel", log.miBound);
        lss::test::CheckEq("restoreCalls equals 1", log.restoreCalls, 1u);

        lss::test::CheckTrue("Host starts new countdown",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_AI_RANDOM, 1u, 78u),
                                                1045u, log.Ports()));
        lss::test::CheckTrue("Guest re-binds on 0xA1",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1050u, log.Ports()));
        lss::test::CheckTrue("MI bound before leave", log.miBound);
        lss::test::CheckTrue("Guest active before leave", guest.HasActiveGuestSession());

        guest.Tick(MakeParty(false, 1u, 0x0424BCADu, 0x00000000u), 1060u, log.Ports());
        lss::test::CheckFalse("Guest inactive after leave", guest.HasActiveGuestSession());
        lss::test::CheckFalse("MI unbound after leave", log.miBound);
        lss::test::CheckEq("restoreCalls equals 2", log.restoreCalls, 2u);
    });
}

TEST(OpenPartySyncIntegration, HostSteamLobbyRotationAndGuestPartyGone) {
    allure::test()
        .name("Host Steam lobby rotates once after acked party ends and guest distinguishes cancel vs partyGone")
        .description(
            "After an acknowledged multiplayer start, the host rotates its Steam lobby ID exactly "
            "once when the match party ends, never rotating on unacked timeouts. On the guest side, "
            "`0xA3` cancel sets `partyGone=false` while party teardown sets `partyGone=true`.\n\n"
            "**Technical terms:**\n\n"
            "1. `rotateHostSteamLobby` — port called once after an acked party closes or changes UID.\n"
            "2. `partyGone` — boolean passed to `restoreGuestMatchUid` distinguishing cancel vs teardown.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Steam lobby rotation and guest partyGone distinction")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify unacked timeout never rotates host Steam lobby", [&]() {
        OpenPartySyncState host;
        WireLog log;
        const auto hostParty = MakeParty(true, 2u, 0x0424BD86u, 0u);
        lss::test::CheckTrue("Begin sync",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_AI_RANDOM, 1u, 55u),
                                                1000u, log.Ports()));
        host.Tick(hostParty, 6500u, log.Ports());
        lss::test::CheckEq("Status is TimedOut",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::TimedOut));
        lss::test::CheckEq("Zero rotations on timeout", log.rotateCalls, 0u);
        host.Tick(MakeParty(true, 0u, 0u, 0u), 6600u, log.Ports());
        host.NotifyHostMatchStopped(MakeParty(true, 0u, 0u, 0u), log.Ports());
        lss::test::CheckEq("Zero rotations after unacked party ends", log.rotateCalls, 0u);
    });

    allure::step("Verify acked party rotates once after exit even if guest dropped first", [&]() {
        OpenPartySyncState host, guest;
        WireLog log;
        const auto hostParty = MakeParty(true, 2u, 0x0424BD86u, 0u);
        const auto guestParty = MakeParty(false, 2u, 0x0424BD86u, 0u);
        lss::test::CheckTrue("Host begins sync",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_AI_RANDOM, 1u, 60u),
                                                1000u, log.Ports()));
        lss::test::CheckTrue("Guest ACKs",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                1010u, log.Ports()));
        lss::test::CheckTrue("Host ingests ACK",
                             host.OnWirePacket(hostParty, 3u, 0u,
                                               log.sent[1].bytes.data(), log.sent[1].bytes.size(),
                                               1020u, log.Ports()));
        host.Tick(hostParty, 2000u, log.Ports());
        lss::test::CheckEq("No rotation while party active", log.rotateCalls, 0u);

        host.Tick(MakeParty(true, 1u, 0x0424BD86u, 0u), 2100u, log.Ports());
        lss::test::CheckEq("Guest drop cancels sync",
                           static_cast<unsigned>(host.Status()),
                           static_cast<unsigned>(HostSyncStatus::Cancelled));
        lss::test::CheckEq("No premature rotation on guest drop", log.rotateCalls, 0u);

        host.Tick(MakeParty(true, 0u, 0u, 0u), 2200u, log.Ports());
        lss::test::CheckEq("Rotates once when dirty party ends", log.rotateCalls, 1u);
        host.Tick(MakeParty(true, 0u, 0u, 0u), 2300u, log.Ports());
        host.NotifyHostMatchStopped(MakeParty(true, 0u, 0u, 0u), log.Ports());
        lss::test::CheckEq("Does not double-rotate", log.rotateCalls, 1u);
    });

    allure::step("Verify NotifyHostMatchStopped rotates once on new party UID", [&]() {
        OpenPartySyncState host, guest;
        WireLog log;
        const auto hostParty = MakeParty(true, 2u, 0x0424BD86u, 0u);
        const auto guestParty = MakeParty(false, 2u, 0x0424BD86u, 0u);
        lss::test::CheckTrue("Begin sync",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_AI_CUSTOM, 0u, 61u),
                                                1000u, log.Ports()));
        lss::test::CheckTrue("Guest ACKs",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                1010u, log.Ports()));
        lss::test::CheckTrue("Host ingests ACK",
                             host.OnWirePacket(hostParty, 3u, 0u,
                                               log.sent[1].bytes.data(), log.sent[1].bytes.size(),
                                               1020u, log.Ports()));
        host.NotifyHostMatchStopped(MakeParty(true, 1u, 0x0424BE46u, 0u), log.Ports());
        lss::test::CheckEq("New party UID triggers one rotation", log.rotateCalls, 1u);
    });

    allure::step("Verify guest partyGone=false on 0xA3 cancel vs partyGone=true on party teardown", [&]() {
        OpenPartySyncState host, guest;
        WireLog log;
        const auto hostParty = MakeParty(true, 2u, 0x0424BD86u, 0u);
        const auto guestParty = MakeParty(false, 2u, 0x0424BD86u, 0u);
        lss::test::CheckTrue("Begin sync",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_EMPTY, 1u, 62u),
                                                1000u, log.Ports()));
        lss::test::CheckTrue("Guest activates",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[0].bytes.data(), log.sent[0].bytes.size(),
                                                1010u, log.Ports()));
        host.CancelHostSync(hostParty, log.Ports());
        lss::test::CheckTrue("Guest processes 0xA3 cancel",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1020u, log.Ports()));
        lss::test::CheckFalse("0xA3 cancel passes partyGone=false", log.lastRestorePartyGone);

        lss::test::CheckTrue("Host re-syncs",
                             host.BeginHostSync(hostParty, MakePayload(LSS_SLOT_EMPTY, 1u, 63u),
                                                2000u, log.Ports()));
        size_t snapIdx = log.sent.size();
        for (size_t i = log.sent.size(); i > 0u; --i) {
            if (log.sent[i - 1u].bytes[0] == kOpSyncSnapshot) {
                snapIdx = i - 1u;
                break;
            }
        }
        lss::test::CheckTrue("Snapshot index located", snapIdx < log.sent.size());
        lss::test::CheckTrue("Guest re-activates",
                             guest.OnWirePacket(guestParty, 0x9C4132u, 0u,
                                                log.sent[snapIdx].bytes.data(),
                                                log.sent[snapIdx].bytes.size(),
                                                2020u, log.Ports()));
        guest.Tick(MakeParty(false, 0u, 0u, 0u), 2050u, log.Ports());
        lss::test::CheckFalse("Guest deactivated", guest.HasActiveGuestSession());
        lss::test::CheckTrue("Party teardown passes partyGone=true", log.lastRestorePartyGone);
    });
}

TEST(OpenPartySyncIntegration, HelloLifecycleModeSwitchAndMultiProductExchange) {
    allure::test()
        .name("Hello state machine tracks retransmit, MissingMod recovery, heartbeats, and product isolation")
        .description(
            "In the multiplayer lobby, the host periodically broadcasts Hello frames to detect whether "
            "guests have the matching mod installed, enters `MissingMod` after 2800ms, recovers on late "
            "`HelloAck`, pauses Hello during `WaitingAck`, and isolates different mod products.\n\n"
            "**Technical terms:**\n\n"
            "1. `kHelloRetransmitMs` (400ms) / `kHelloMissingModTimeoutMs` (2800ms) / `kHelloHeartbeatIntervalMs` (2000ms).\n"
            "2. `SetHostLobbyMode` — dirties Hello broadcast immediately when host switches global mode.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Hello lobby heartbeat, timeout recovery, and cross-product handshake")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    auto makeHello = [](uint8_t proto, uint8_t prod, uint16_t maj, uint16_t min, uint16_t pat,
                        uint8_t mode = LSS_MODE_AI, uint8_t editing = 0u) -> HelloPayload {
        HelloPayload p = {};
        p.protoVersion = proto;
        p.productId = prod;
        p.major = maj;
        p.minor = min;
        p.patch = pat;
        p.globalMode = mode;
        p.peerEditing = editing;
        return p;
    };

    WireLog log;
    OpenPartySyncState host, guest;
    const NativeLastStandPartySnapshot hostParty = MakeParty(true, 2u);
    const NativeLastStandPartySnapshot guestParty = MakeParty(false, 2u);
    const unsigned hostUidLo = hostParty.members[0].uidLo;
    const unsigned guestUidLo = hostParty.members[1].uidLo;

    allure::step("Verify Hello retransmit (400ms), MissingMod (2800ms), and late HelloAck recovery", [&]() {
        host.SetHostLobbyMode(LSS_MODE_AI);
        host.Tick(hostParty, 1000u, log.Ports());
        bool editing = true;
        lss::test::CheckEq("Initial compat is Checking",
                           static_cast<unsigned>(host.HostGuestCompat(&editing)),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Checking));
        lss::test::CheckFalse("Editing initially false", editing);
        lss::test::CheckEq("1 Hello sent", log.sent.size(), static_cast<size_t>(1u));
        lss::test::CheckFalse("Hello is broadcast", log.sent[0].toHost);
        lss::test::CheckEq("Opcode is kOpHello", log.sent[0].bytes[0], kOpHello);

        host.Tick(hostParty, 1000u + kHelloRetransmitMs - 1u, log.Ports());
        lss::test::CheckEq("No retransmit before 400ms", host.HelloRetransmitCount(), 0u);
        host.Tick(hostParty, 1000u + kHelloRetransmitMs, log.Ports());
        lss::test::CheckEq("Retransmits at 400ms", host.HelloRetransmitCount(), 1u);
        lss::test::CheckEq("Second frame is kOpHello", log.sent[1].bytes[0], kOpHello);

        host.Tick(hostParty, 1000u + kHelloMissingModTimeoutMs, log.Ports());
        lss::test::CheckEq("Marks MissingMod at 2800ms",
                           static_cast<unsigned>(host.HostGuestCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::MissingMod));

        const size_t beforeGuestAck = log.sent.size();
        lss::test::CheckTrue("Guest processes kOpHello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent[1].bytes.data(), log.sent[1].bytes.size(),
                                                3810u, log.Ports()));
        lss::test::CheckTrue("Guest records host Hello", guest.HasHostHello());
        lss::test::CheckEq("Guest records AI mode", guest.HostHelloGlobalMode(), static_cast<unsigned>(LSS_MODE_AI));
        lss::test::CheckEq("Guest compat is Compatible",
                           static_cast<unsigned>(guest.HostHelloCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        lss::test::CheckEq("Guest emits kOpHelloAck", log.sent.size(), beforeGuestAck + 1u);
        lss::test::CheckTrue("HelloAck sent toHost", log.sent.back().toHost);
        lss::test::CheckEq("Opcode is kOpHelloAck", log.sent.back().bytes[0], kOpHelloAck);

        lss::test::CheckTrue("Host processes late kOpHelloAck",
                             host.OnWirePacket(hostParty, guestUidLo, 0u,
                                               log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                               3820u, log.Ports()));
        lss::test::CheckEq("Host recovers to Compatible",
                           static_cast<unsigned>(host.HostGuestCompat(&editing)),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        lss::test::CheckFalse("Editing remains false", editing);
    });

    allure::step("Verify HelloAck status classification, heartbeat, mode switch, and 1-human reset", [&]() {
        const auto maj = static_cast<uint16_t>(lss::version::kMajor);
        const auto min = static_cast<uint16_t>(lss::version::kMinor);
        const auto pat = static_cast<uint16_t>(lss::version::kPatch);
        uint8_t ackBuf[128] = {};
        const struct {
            HelloPayload p;
            lss::GuestModCompatStatus expect;
            bool wantEdit;
            const char* msg;
        } ackCases[] = {
            {makeHello(2u, 1u, 0u, 9u, 0u), lss::GuestModCompatStatus::VersionOlder, false, "HelloAck 0.9.0 -> VersionOlder"},
            {makeHello(2u, 1u, maj, min, static_cast<uint16_t>(pat + 1u)), lss::GuestModCompatStatus::VersionNewer, false, "HelloAck newer patch -> VersionNewer"},
            {makeHello(2u, 2u, maj, min, pat), lss::GuestModCompatStatus::DifferentMod, false, "HelloAck LSSFS -> DifferentMod"},
            {makeHello(2u, 1u, maj, min, pat, LSS_MODE_AI, 1u), lss::GuestModCompatStatus::Compatible, true, "HelloAck peerEditing -> editing"},
        };
        for (const auto& ac : ackCases) {
            const size_t n = EncodeHelloPacket(kOpHelloAck, ac.p, hostParty.partyUidLo, hostParty.partyUidHi,
                                               guestUidLo, 0u, ackBuf, sizeof(ackBuf));
            bool ed = false;
            lss::test::CheckTrue(ac.msg, host.OnWirePacket(hostParty, guestUidLo, 0u, ackBuf, n, 3830u, log.Ports()));
            lss::test::CheckEq(ac.msg, static_cast<unsigned>(host.HostGuestCompat(&ed)), static_cast<unsigned>(ac.expect));
            lss::test::CheckEq("peerEditing matches", ed, ac.wantEdit);
        }

        const size_t beforeBeat = log.sent.size();
        host.Tick(hostParty, 3800u + kHelloHeartbeatIntervalMs - 1u, log.Ports());
        lss::test::CheckEq("No heartbeat before 2000ms", log.sent.size(), beforeBeat);
        host.Tick(hostParty, 3800u + kHelloHeartbeatIntervalMs, log.Ports());
        lss::test::CheckEq("Heartbeat fires at 2000ms", log.sent.size(), beforeBeat + 1u);
        lss::test::CheckEq("Heartbeat opcode is kOpHello", log.sent.back().bytes[0], kOpHello);

        const size_t beforeModeSwitch = log.sent.size();
        host.SetHostLobbyMode(LSS_MODE_VANILLA);
        host.Tick(hostParty, 5810u, log.Ports());
        lss::test::CheckEq("Mode switch triggers immediate Hello", log.sent.size(), beforeModeSwitch + 1u);
        lss::test::CheckTrue("Guest processes VANILLA Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                5820u, log.Ports()));
        lss::test::CheckEq("Guest mode updated to VANILLA",
                           guest.HostHelloGlobalMode(), static_cast<unsigned>(LSS_MODE_VANILLA));

        const HelloPayload exact = makeHello(
            static_cast<uint8_t>(lss::version::kProductProtoV2),
            static_cast<uint8_t>(lss::version::kProductLss),
            static_cast<uint16_t>(lss::version::kMajor),
            static_cast<uint16_t>(lss::version::kMinor),
            static_cast<uint16_t>(lss::version::kPatch));
        uint8_t wrongPartyHello[128] = {};
        const size_t wrongN = EncodeHelloPacket(kOpHello, exact, 0xDEADBEEFu, 0u, hostUidLo, 0u,
                                                wrongPartyHello, sizeof(wrongPartyHello));
        lss::test::CheckFalse("Mismatched partyUid Hello rejected",
                              guest.OnWirePacket(guestParty, hostUidLo, 0u, wrongPartyHello, wrongN, 5830u, log.Ports()));

        host.Tick(MakeParty(true, 1u), 5900u, log.Ports());
        guest.Tick(MakeParty(false, 1u), 5900u, log.Ports());
        lss::test::CheckEq("1-human resets host compat",
                           static_cast<unsigned>(host.HostGuestCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::None));
        lss::test::CheckFalse("1-human resets guest Hello state", guest.HasHostHello());
    });

    allure::step("Verify Hello TX pauses during WaitingAck and multi-product Hello/HelloAck exchange", [&]() {
        OpenPartySyncState syncHost;
        WireLog syncLog;
        syncHost.SetHostLobbyMode(LSS_MODE_AI);
        syncHost.Tick(hostParty, 1000u, syncLog.Ports());
        lss::test::CheckEq("Initial Hello emitted", syncLog.sent.size(), static_cast<size_t>(1u));
        lss::test::CheckTrue("Snapshot sync starts",
                             syncHost.BeginHostSync(hostParty, MakePayload(LSS_SLOT_AI_CUSTOM, 0u, 1u),
                                                    1010u, syncLog.Ports()));
        lss::test::CheckEq("Status is WaitingAck",
                           static_cast<unsigned>(syncHost.Status()),
                           static_cast<unsigned>(HostSyncStatus::WaitingAck));
        const size_t syncStartIdx = syncLog.sent.size();
        syncHost.Tick(hostParty, 1010u + 250u, syncLog.Ports());
        syncHost.Tick(hostParty, 1010u + 400u, syncLog.Ports());
        syncHost.Tick(hostParty, 1010u + 2200u, syncLog.Ports());
        bool sawHelloDuringWaitingAck = false;
        bool sawSnapRetransmit = false;
        for (size_t i = syncStartIdx; i < syncLog.sent.size(); ++i) {
            if (syncLog.sent[i].bytes[0] == kOpHello || syncLog.sent[i].bytes[0] == kOpHelloAck) {
                sawHelloDuringWaitingAck = true;
            }
            if (syncLog.sent[i].bytes[0] == kOpSyncSnapshot) {
                sawSnapRetransmit = true;
            }
        }
        lss::test::CheckFalse("Hello TX paused during WaitingAck", sawHelloDuringWaitingAck);
        lss::test::CheckTrue("Snapshot retransmitted during WaitingAck", sawSnapRetransmit);

        WireLog mpLog;
        OpenPartySyncState hostFs, guestLss, guestFs;
        hostFs.SetLocalProductId(lss::version::kProductLssFs);
        guestLss.SetLocalProductId(lss::version::kProductLss);
        guestFs.SetLocalProductId(lss::version::kProductLssFs);
        hostFs.SetHostLobbyMode(LSS_MODE_AI);
        hostFs.Tick(hostParty, 100u, mpLog.Ports());
        const auto hostHello = mpLog.sent.back();

        lss::test::CheckTrue("LSS guest receives LSSFS host Hello",
                             guestLss.OnWirePacket(guestParty, hostUidLo, 0u,
                                                   hostHello.bytes.data(), hostHello.bytes.size(),
                                                   110u, mpLog.Ports()));
        lss::test::CheckEq("LSS guest flags DifferentMod",
                           static_cast<unsigned>(guestLss.HostHelloCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::DifferentMod));
        lss::test::CheckTrue("LSSFS host receives LSS guest HelloAck",
                             hostFs.OnWirePacket(hostParty, guestUidLo, 0u,
                                                 mpLog.sent.back().bytes.data(), mpLog.sent.back().bytes.size(),
                                                 120u, mpLog.Ports()));
        lss::test::CheckEq("LSSFS host flags DifferentMod",
                           static_cast<unsigned>(hostFs.HostGuestCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::DifferentMod));

        lss::test::CheckTrue("LSSFS guest receives LSSFS host Hello",
                             guestFs.OnWirePacket(guestParty, hostUidLo, 0u,
                                                  hostHello.bytes.data(), hostHello.bytes.size(),
                                                  210u, mpLog.Ports()));
        lss::test::CheckEq("LSSFS guest flags Compatible",
                           static_cast<unsigned>(guestFs.HostHelloCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        lss::test::CheckTrue("LSSFS host receives LSSFS guest HelloAck",
                             hostFs.OnWirePacket(hostParty, guestUidLo, 0u,
                                                 mpLog.sent.back().bytes.data(), mpLog.sent.back().bytes.size(),
                                                 220u, mpLog.Ports()));
        lss::test::CheckEq("LSSFS host flags Compatible",
                           static_cast<unsigned>(hostFs.HostGuestCompat()),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        lss::test::CheckTrue("GuestPeer[0] present", hostFs.GuestPeer(0u).present);
        lss::test::CheckEq("GuestPeer[0] uidLo matches", hostFs.GuestPeer(0u).uidLo, guestUidLo);
    });
}

TEST(OpenPartySyncIntegration, StageBGuestProfileAndSync) {
    allure::test()
        .name("Stage B exchanges lobby AI profiles, gates editing/stale snapshots, and freezes rev-6 guest bank")
        .description(
            "In multiplayer lobbies, guests and hosts exchange their hero loadouts and paints over "
            "Hello packets. While a guest is actively editing (`guest_editing_active`) or holds a newer "
            "revision (`guest_profile_revision_mismatch`), snapshots are refused until synchronized.\n\n"
            "**Technical terms:**\n\n"
            "1. `EncodeHelloWithProfilePacket` — appends peer AI hero profile bank and paint to Hello.\n"
            "2. `BuildFrozenGuestBankFromLobbyProfile` — freezes lobby profile into match-start bank.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Stage B peer profile sync, editing gate, and revision barrier")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    HelloPayload hello = {};
    hello.protoVersion = static_cast<uint8_t>(lss::version::kProductProtoV2);
    hello.productId = static_cast<uint8_t>(lss::version::kProductLss);
    hello.major = static_cast<uint16_t>(lss::version::kMajor);
    hello.minor = static_cast<uint16_t>(lss::version::kMinor);
    hello.patch = static_cast<uint16_t>(lss::version::kPatch);
    hello.globalMode = LSS_MODE_AI;
    hello.peerEditing = 1u;
    uint8_t buf[kMaxWirePacketBytes] = {};

    allure::step("Roundtrip HelloWithProfilePacket and reject out-of-range level", [&]() {
        const PeerAiProfileSnapshot prof = MakePeerProfile(7u, 18u, 12u, "Eldar_Ulthwe");
        const size_t fullLen = EncodeHelloWithProfilePacket(
            kOpHelloAck, hello, &prof, 10u, 20u, 30u, 40u, buf, sizeof(buf));
        lss::test::CheckTrue("Encoded within wire bounds",
                             fullLen > kSyncHeaderBytes + kHelloBodyBytes && fullLen < kMaxWirePacketBytes);

        WirePacketHeader hdr = {};
        HelloPayload outHello = {};
        PeerAiProfileSnapshot outProf = {};
        lss::test::CheckTrue("Header carries profile and paint flags",
                             DecodePacketHeader(buf, fullLen, &hdr) &&
                             (hdr.flags & (kHelloFlagHasProfileBank | kHelloFlagHasPaint)) ==
                             (kHelloFlagHasProfileBank | kHelloFlagHasPaint));
        lss::test::CheckTrue("DecodeHelloPacket remains compatible",
                             DecodeHelloPacket(buf, fullLen, &hdr, &outHello) &&
                             outHello.globalMode == LSS_MODE_AI && outHello.peerEditing == 1u);
        lss::test::CheckTrue("DecodeHelloWithProfilePacket roundtrips bank + paint",
                             DecodeHelloWithProfilePacket(buf, fullLen, &hdr, &outHello, &outProf) &&
                             outProf.valid && outProf.revision == 7u &&
                             outProf.heroes[lss::HERO_CAPTAIN].level == 18u &&
                             outProf.heroes[lss::HERO_CAPTAIN].cells[1] == 4u &&
                             outProf.heroes[lss::HERO_FARSEER].level == 12u &&
                             outProf.hasPaint && outProf.paint.hero_id == lss::HERO_FARSEER &&
                             std::strcmp(outProf.paint.chapter_key, "Eldar_Ulthwe") == 0);

        PeerAiProfileSnapshot invalidLvl = prof;
        invalidLvl.heroes[lss::HERO_CAPTAIN].level = 25u;
        lss::test::CheckEq("Level 25 rejected on encode",
                           EncodeHelloWithProfilePacket(kOpHello, hello, &invalidLvl, 1u, 2u, 3u, 4u, buf, sizeof(buf)),
                           static_cast<size_t>(0u));
    });

    OpenPartySyncState host, guest;
    WireLog log;
    const auto hostParty = MakeParty(true, 2u);
    const auto guestParty = MakeParty(false, 2u);
    const unsigned hostUidLo = hostParty.members[0].uidLo;
    const unsigned guestUidLo = hostParty.members[1].uidLo;
    const PeerAiProfileSnapshot hostProf = MakePeerProfile(3u, 20u, 0u, nullptr);
    const PeerAiProfileSnapshot guestProf5 = MakePeerProfile(5u, 0u, 9u, "Eldar_Alaitoc");
    PeerAiProfileSnapshot observedGuest = {};
    SyncSnapshotPayload payload = MakePayload(LSS_SLOT_AI_CUSTOM, 0u, 88u);
    size_t snapLen = 0u;

    allure::step("Exchange initial Host/Guest profiles and verify editing and stale revision gates", [&]() {
        host.SetHostLobbyMode(LSS_MODE_AI);
        host.SetLocalLobbyProfile(hostProf, false);
        guest.SetLocalLobbyProfile(guestProf5, true);

        host.Tick(hostParty, 1000u, log.Ports());
        lss::test::CheckEq("Host emits kOpHello", log.sent.back().bytes[0], kOpHello);
        lss::test::CheckTrue("Guest receives Hello and replies",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1010u, log.Ports()));
        PeerAiProfileSnapshot observedHost = {};
        lss::test::CheckTrue("Guest reads host profile",
                             guest.ReadRemoteHostLobbyProfile(&observedHost) && observedHost.valid &&
                             observedHost.revision == 3u && observedHost.heroes[lss::HERO_CAPTAIN].level == 20u);

        lss::test::CheckTrue("Host receives guest HelloAck",
                             host.OnWirePacket(hostParty, guestUidLo, 0u,
                                               log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                               1020u, log.Ports()));
        bool guestEditing = false;
        lss::test::CheckEq("Host sees Compatible",
                           static_cast<unsigned>(host.HostGuestCompat(&guestEditing)),
                           static_cast<unsigned>(lss::GuestModCompatStatus::Compatible));
        lss::test::CheckTrue("Host sees guestEditing=true", guestEditing);
        lss::test::CheckTrue("Host reads guest rev 5",
                             host.ReadRemoteGuestLobbyProfile(&observedGuest, &guestEditing) &&
                             guestEditing && observedGuest.revision == 5u &&
                             observedGuest.heroes[lss::HERO_FARSEER].level == 9u);

        lss::test::CheckTrue("Build frozen guest bank at rev 5",
                             lss::open_sync::BuildFrozenGuestBankFromLobbyProfile(
                                 payload.session, observedGuest, &payload.guestBank));
        payload.hasGuestBank = true;
        payload.hasGuestPaint = true;
        payload.guestPaint = observedGuest.paint;

        snapLen = EncodeSnapshotPacket(
            payload, hostParty.partyUidLo, hostParty.partyUidHi, hostUidLo, 0u, buf, sizeof(buf));
        WirePacketHeader hdr = {};
        SyncSnapshotPayload decodedSnap = {};
        lss::test::CheckTrue("Snapshot roundtrips guestBank + guestPaint",
                             snapLen > 0u && DecodeSnapshotPacket(buf, snapLen, &hdr, &decodedSnap) &&
                             decodedSnap.hasGuestBank && decodedSnap.hasGuestPaint &&
                             decodedSnap.guestBank.configuration_revision == 5u &&
                             std::strcmp(decodedSnap.guestPaint.chapter_key, "Eldar_Alaitoc") == 0);

        lss::test::CheckFalse("Guest refuses snapshot while editing",
                              guest.OnWirePacket(guestParty, hostUidLo, 0u, buf, snapLen, 1030u, log.Ports()));
        lss::test::CheckEq("Refusal equals guest_editing_active",
                           std::strcmp(guest.LastRefusal(), "guest_editing_active"), 0);
    });

    allure::step("Commit rev 6, reject stale rev-5 snapshot, and freeze rev-6 guest bank on both peers", [&]() {
        const PeerAiProfileSnapshot guestProf6 = MakePeerProfile(6u, 0u, 15u, "Eldar_Biel_Tan");
        const size_t beforeDirty = log.sent.size();
        guest.SetLocalLobbyProfile(guestProf6, false);
        guest.Tick(guestParty, 1040u, log.Ports());
        lss::test::CheckEq("Guest emits dirty HelloAck", log.sent.size(), beforeDirty + 1u);
        lss::test::CheckEq("Dirty frame opcode is kOpHelloAck", log.sent.back().bytes[0], kOpHelloAck);
        lss::test::CheckTrue("Host ingests rev 6",
                             host.OnWirePacket(hostParty, guestUidLo, 0u,
                                               log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                               1050u, log.Ports()));
        bool guestEditing = true;
        lss::test::CheckTrue("Host sees guestEditing=false and rev 6",
                             host.ReadRemoteGuestLobbyProfile(&observedGuest, &guestEditing) &&
                             !guestEditing && observedGuest.revision == 6u);

        lss::test::CheckFalse("Guest refuses stale rev-5 snapshot at rev 6",
                              guest.OnWirePacket(guestParty, hostUidLo, 0u, buf, snapLen, 1060u, log.Ports()));
        lss::test::CheckEq("Refusal equals guest_profile_revision_mismatch",
                           std::strcmp(guest.LastRefusal(), "guest_profile_revision_mismatch"), 0);

        lss::test::CheckTrue("Rebuild frozen guest bank at rev 6",
                             lss::open_sync::BuildFrozenGuestBankFromLobbyProfile(
                                 payload.session, observedGuest, &payload.guestBank));
        payload.guestPaint = observedGuest.paint;
        lss::test::CheckTrue("Host BeginHostSync succeeds at rev 6",
                             host.BeginHostSync(hostParty, payload, 1100u, log.Ports()));
        lss::test::CheckTrue("Guest accepts rev-6 snapshot",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1110u, log.Ports()) && guest.HasActiveGuestSession());
        lss::test::CheckTrue("Host receives SyncAck",
                             host.OnWirePacket(hostParty, guestUidLo, 0u,
                                               log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                               1120u, log.Ports()) && host.Status() == HostSyncStatus::Acked);

        LssFrozenHostProfileBankV1 guestBankRead = {}, hostSideGuestBank = {};
        lss::LocalHostPaint guestPaintRead = {}, hostSideGuestPaint = {};
        lss::test::CheckEq("Guest reads rev-6 bank",
                           guest.ReadActiveGuestBank(&guestBankRead), LSS_FROZEN_HOST_QUERY_AVAILABLE);
        lss::test::CheckEq("Guest bank rev equals 6", guestBankRead.configuration_revision, 6u);
        lss::test::CheckEq("Guest Farseer level equals 15",
                           guestBankRead.profiles[1][lss::HERO_FARSEER].profile.level, 15u);
        lss::test::CheckTrue("Guest reads rev-6 paint",
                             guest.ReadActiveGuestPaint(payload.session, &guestPaintRead));
        lss::test::CheckEq("Guest paint chapter matches Eldar_Biel_Tan",
                           std::strcmp(guestPaintRead.chapter_key, "Eldar_Biel_Tan"), 0);
        lss::test::CheckEq("Host reads rev-6 guest bank",
                           host.ReadActiveGuestBank(&hostSideGuestBank), LSS_FROZEN_HOST_QUERY_AVAILABLE);
        lss::test::CheckEq("Host guest bank rev equals 6", hostSideGuestBank.configuration_revision, 6u);
        lss::test::CheckTrue("Host reads rev-6 guest paint",
                             host.ReadActiveGuestPaint(payload.session, &hostSideGuestPaint));
        lss::test::CheckEq("Host guest paint chapter matches Eldar_Biel_Tan",
                           std::strcmp(hostSideGuestPaint.chapter_key, "Eldar_Biel_Tan"), 0);
    });
}

TEST(OpenPartySyncIntegration, HostLobbySlotsSync) {
    allure::test()
        .name("HostLobbySlotsSnapshot syncs slot layout to guests, rejects duplicate cells, and clears in VANILLA")
        .description(
            "When the host reconfigures companion slots in AI mode, `HostLobbySlotsSnapshot` carries "
            "the exact slot kinds, levels, custom readiness, and cell assignments inside Hello packets, "
            "and clears remote state when returning to VANILLA.\n\n"
            "**Technical terms:**\n\n"
            "1. `SetHostLobbySlots` / `ReadRemoteHostLobbySlots` — host broadcast and guest readback of companion slots.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Host lobby slot replication and VANILLA clear")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    HostLobbySlotsSnapshot src = {};
    src.valid = true;
    src.slots[0].kind = LSS_SLOT_OPEN;
    src.slots[0].level = 0u;
    src.slots[0].heroIndex = 0xFFu;
    src.slots[1].kind = LSS_SLOT_AI_CUSTOM;
    src.slots[1].level = 17u;
    src.slots[1].heroIndex = static_cast<uint8_t>(lss::HERO_FARSEER);
    src.slots[1].gearCount = 2u;
    src.slots[1].hasCells = 1u;
    src.slots[1].customReady = 1u;
    src.slots[1].gear[0] = 0u;
    src.slots[1].cells[0] = 0u;
    src.slots[1].gear[1] = 1u;
    src.slots[1].cells[1] = 3u;

    allure::step("Roundtrip HostLobbySlotsSnapshot and reject duplicate cells", [&]() {
        HelloPayload hello = {};
        hello.protoVersion = lss::version::kProductProtoV2;
        hello.productId = lss::version::kProductLss;
        hello.major = lss::version::kMajor;
        hello.minor = lss::version::kMinor;
        hello.patch = lss::version::kPatch;
        hello.globalMode = LSS_MODE_AI;
        hello.flags = kHelloFlagHasHostSlots;

        uint8_t wire[kMaxWirePacketBytes] = {};
        const size_t wireLen = EncodeHelloWithProfilePacket(
            kOpHello, hello, nullptr, 100u, 1u, 10u, 1u, wire, sizeof(wire), &src);
        lss::test::CheckTrue("HostLobbySlotsSnapshot encodes", wireLen > kSyncHeaderBytes + kHelloBodyBytes);

        WirePacketHeader hdr = {};
        HelloPayload decodedHello = {};
        HostLobbySlotsSnapshot decodedSlots = {};
        lss::test::CheckTrue("DecodeHelloWithProfilePacket decodes host slots",
                             DecodeHelloWithProfilePacket(wire, wireLen, &hdr, &decodedHello, nullptr, &decodedSlots) &&
                             decodedSlots.valid &&
                             decodedSlots.slots[0].kind == LSS_SLOT_OPEN &&
                             decodedSlots.slots[1].kind == LSS_SLOT_AI_CUSTOM &&
                             decodedSlots.slots[1].level == 17u &&
                             decodedSlots.slots[1].heroIndex == static_cast<uint8_t>(lss::HERO_FARSEER) &&
                             decodedSlots.slots[1].gearCount == 2u &&
                             decodedSlots.slots[1].hasCells == 1u &&
                             decodedSlots.slots[1].customReady == 1u &&
                             decodedSlots.slots[1].gear[1] == 1u &&
                             decodedSlots.slots[1].cells[1] == 3u);

        HostLobbySlotsSnapshot bad = src;
        bad.slots[1].cells[1] = 0u;
        const size_t badLen = EncodeHelloWithProfilePacket(
            kOpHello, hello, nullptr, 100u, 1u, 10u, 1u, wire, sizeof(wire), &bad);
        HostLobbySlotsSnapshot badDecoded = {};
        lss::test::CheckTrue("Duplicate cell rejected",
                             badLen == 0u ||
                             !DecodeHelloWithProfilePacket(wire, badLen, &hdr, &decodedHello, nullptr, &badDecoded));
    });

    allure::step("Sync OPEN+CUSTOM, update to RANDOM+OPEN, and clear in VANILLA", [&]() {
        OpenPartySyncState host, guest;
        WireLog log;
        const auto hostParty = MakeParty(true, 2u);
        const auto guestParty = MakeParty(false, 2u);
        const unsigned hostUidLo = hostParty.members[0].uidLo;

        host.SetHostLobbyMode(LSS_MODE_AI);
        host.SetHostLobbySlots(src);
        host.Tick(hostParty, 1000u, log.Ports());
        lss::test::CheckEq("Host emits Hello", log.sent.back().bytes[0], kOpHello);
        lss::test::CheckTrue("Guest accepts Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1010u, log.Ports()));
        HostLobbySlotsSnapshot guestObserved = {};
        lss::test::CheckTrue("Guest mirrors OPEN + AI_CUSTOM",
                             guest.ReadRemoteHostLobbySlots(&guestObserved) &&
                             guestObserved.valid &&
                             guestObserved.slots[0].kind == LSS_SLOT_OPEN &&
                             guestObserved.slots[1].kind == LSS_SLOT_AI_CUSTOM &&
                             guestObserved.slots[1].level == 17u);

        HostLobbySlotsSnapshot swapped = {};
        swapped.valid = true;
        swapped.slots[0].kind = LSS_SLOT_AI_RANDOM;
        swapped.slots[0].level = 12u;
        swapped.slots[0].heroIndex = 0xFFu;
        swapped.slots[1].kind = LSS_SLOT_OPEN;
        swapped.slots[1].heroIndex = 0xFFu;
        const size_t beforeSwap = log.sent.size();
        host.SetHostLobbySlots(swapped);
        host.Tick(hostParty, 1050u, log.Ports());
        lss::test::CheckEq("Dirty slot swap emits Hello", log.sent.size(), beforeSwap + 1u);
        lss::test::CheckTrue("Guest updates to RANDOM + OPEN",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1060u, log.Ports()) &&
                             guest.ReadRemoteHostLobbySlots(&guestObserved) &&
                             guestObserved.slots[0].kind == LSS_SLOT_AI_RANDOM &&
                             guestObserved.slots[0].level == 12u &&
                             guestObserved.slots[1].kind == LSS_SLOT_OPEN);

        HostLobbySlotsSnapshot cleared = {};
        const size_t beforeVanilla = log.sent.size();
        host.SetHostLobbyMode(LSS_MODE_VANILLA);
        host.SetHostLobbySlots(cleared);
        host.Tick(hostParty, 1100u, log.Ports());
        lss::test::CheckEq("VANILLA switch emits Hello", log.sent.size(), beforeVanilla + 1u);
        lss::test::CheckTrue("Guest accepts VANILLA Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1110u, log.Ports()));
        lss::test::CheckFalse("Guest clears remote HostLobbySlotsSnapshot",
                              guest.ReadRemoteHostLobbySlots(&guestObserved));
    });
}

TEST(OpenPartySyncIntegration, HostShareableInviteLobbyIdSyncAndPauseRotation) {
    allure::test()
        .name("Host syncs shareable invite lobby ID to 2-human guests and suppresses it across pause/rotate")
        .description(
            "In 2-human lobbies where a 3rd player can still join, guests receive the host's live "
            "shareable invite lobby ID via HELLO, lose it while paused or permanently rotated at start, "
            "recover it upon unpause, and never expose it across incompatible mods.\n\n"
            "**Technical terms:**\n\n"
            "1. `SetHostShareableInviteLobbyId` / `QueryGuestHostInviteLobbyId` — wire invite-ID state.\n"
            "2. `kPauseZero` / `kUnpauseRestore` / `kRotatePermanent` — invite pause/rotation lifecycle.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Guest 3rd-slot Share invite lobby ID replication and pause suppression")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    OpenPartySyncState host, guest;
    WireLog log;
    const auto hostParty = MakeParty(true, 2u, 0x0424BD86u, 0u);
    const auto guestParty = MakeParty(false, 2u, 0x0424BD86u, 0u);
    const unsigned hostUidLo = hostParty.members[0].uidLo;
    const uint32_t kLobbyId = 0x8D7F99DCu;

    allure::step("Sync active invite lobby ID from host to compatible guest", [&]() {
        host.SetHostLobbyMode(LSS_MODE_VANILLA);
        host.SetHostShareableInviteLobbyId(kLobbyId);
        host.Tick(hostParty, 1000u, log.Ports());
        lss::test::CheckTrue("Host emitted Hello with invite ID", !log.sent.empty());
        lss::test::CheckTrue("Guest accepts Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1010u, log.Ports()));
        uint32_t guestId = 0u;
        lss::test::CheckTrue("Guest reads host invite lobby ID",
                             guest.QueryGuestHostInviteLobbyId(&guestId) && guestId == kLobbyId);
    });

    allure::step("Verify kPauseZero clears wire invite ID and kUnpauseRestore restores it", [&]() {
        const size_t beforePause = log.sent.size();
        host.CommitHostInviteSyncAction(hostParty, HostInviteSyncAction::kPauseZero, kLobbyId);
        host.Tick(hostParty, 1020u, log.Ports());
        lss::test::CheckTrue("Pause triggers immediate Hello", log.sent.size() > beforePause);
        lss::test::CheckTrue("Guest processes paused Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1030u, log.Ports()));
        uint32_t pausedId = 1u;
        lss::test::CheckFalse("Guest hides invite ID while host paused",
                              guest.QueryGuestHostInviteLobbyId(&pausedId) || pausedId != 0u);

        const size_t beforeUnpause = log.sent.size();
        host.CommitHostInviteSyncAction(hostParty, HostInviteSyncAction::kUnpauseRestore, kLobbyId);
        host.Tick(hostParty, 1040u, log.Ports());
        lss::test::CheckTrue("Unpause triggers immediate Hello", log.sent.size() > beforeUnpause);
        lss::test::CheckTrue("Guest processes unpaused Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1050u, log.Ports()));
        uint32_t restoredId = 0u;
        lss::test::CheckTrue("Guest restores invite ID after unpause",
                             guest.QueryGuestHostInviteLobbyId(&restoredId) && restoredId == kLobbyId);
    });

    allure::step("Verify kRotatePermanent suppresses wire invite ID and incompatible product stays blocked", [&]() {
        const size_t beforeRotate = log.sent.size();
        host.CommitHostInviteSyncAction(hostParty, HostInviteSyncAction::kRotatePermanent, kLobbyId);
        host.Tick(hostParty, 1060u, log.Ports());
        lss::test::CheckTrue("Rotate triggers immediate Hello", log.sent.size() > beforeRotate);
        lss::test::CheckTrue("Guest processes rotated Hello",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1070u, log.Ports()));
        uint32_t rotatedId = 1u;
        lss::test::CheckFalse("Guest keeps invite ID cleared after kRotatePermanent",
                              guest.QueryGuestHostInviteLobbyId(&rotatedId) || rotatedId != 0u);

        OpenPartySyncState fsHost, lssGuest;
        WireLog crossLog;
        fsHost.SetLocalProductId(lss::version::kProductLssFs);
        lssGuest.SetLocalProductId(lss::version::kProductLss);
        fsHost.SetHostLobbyMode(LSS_MODE_VANILLA);
        fsHost.SetHostShareableInviteLobbyId(kLobbyId);
        fsHost.Tick(hostParty, 2000u, crossLog.Ports());
        lss::test::CheckTrue("Cross-product Hello arrives", !crossLog.sent.empty());
        (void)lssGuest.OnWirePacket(guestParty, hostUidLo, 0u,
                                    crossLog.sent.back().bytes.data(), crossLog.sent.back().bytes.size(),
                                    2010u, crossLog.Ports());
        uint32_t crossId = 1u;
        lss::test::CheckFalse("Incompatible mod guest never exposes host invite ID",
                              lssGuest.QueryGuestHostInviteLobbyId(&crossId) || crossId != 0u);
    });
}

TEST(OpenPartySyncIntegration, StageBTwoHumanHeroesAndCustomSync) {
    allure::test()
        .name("Stage B syncs selectedHeroIndex, 0-item CUSTOM, cell reorder deltas, and two-human heroes")
        .description(
            "In 2-human AI lobbies, peers exchange their active hero selection, mirror 0-item "
            "custom AI companions, replicate wargear cell reorder deltas, and read back both "
            "human heroes and UIDs after snapshot confirmation.\n\n"
            "**Technical terms:**\n\n"
            "1. `selectedHeroIndex` — currently selected hero index carried in Hello/HelloAck.\n"
            "2. `ReadActiveTwoHumanHeroes` — readback of host and guest hero indices and UIDs.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Two-human hero selection, 0-item CUSTOM, and cell reorder sync")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    OpenPartySyncState host, guest;
    WireLog log;
    const auto hostParty = MakeParty(true, 2u);
    const auto guestParty = MakeParty(false, 2u);
    const unsigned hostUidLo = hostParty.members[0].uidLo;
    const unsigned guestUidLo = hostParty.members[1].uidLo;

    PeerAiProfileSnapshot hostProf = MakePeerProfile(4u, 0u, 20u, "Eldar_Ulthwe");
    hostProf.hasSelectedHero = true;
    hostProf.selectedHeroIndex = static_cast<uint8_t>(lss::HERO_FARSEER);
    PeerAiProfileSnapshot guestProf = MakePeerProfile(8u, 12u, 0u, "Chaos_Black_Legion");
    guestProf.hasSelectedHero = true;
    guestProf.selectedHeroIndex = static_cast<uint8_t>(lss::HERO_CHAOS_SORCERER);
    guestProf.heroes[lss::HERO_CHAOS_SORCERER].valid = true;
    guestProf.heroes[lss::HERO_CHAOS_SORCERER].level = 15u;
    guestProf.heroes[lss::HERO_CHAOS_SORCERER].gearCount = 1u;
    guestProf.heroes[lss::HERO_CHAOS_SORCERER].gear[0] = 10u;
    guestProf.heroes[lss::HERO_CHAOS_SORCERER].hasCells = true;
    guestProf.heroes[lss::HERO_CHAOS_SORCERER].cells[0] = 0u;
    uint8_t wire[kMaxWirePacketBytes] = {};

    allure::step("Roundtrip selectedHeroIndex and reject out-of-range hero index", [&]() {
        HelloPayload hello = {};
        hello.protoVersion = static_cast<uint8_t>(lss::version::kProductProtoV2);
        hello.productId = static_cast<uint8_t>(lss::version::kProductLss);
        hello.major = static_cast<uint16_t>(lss::version::kMajor);
        hello.minor = static_cast<uint16_t>(lss::version::kMinor);
        hello.patch = static_cast<uint16_t>(lss::version::kPatch);
        hello.globalMode = LSS_MODE_AI;

        const size_t hl = EncodeHelloWithProfilePacket(
            kOpHelloAck, hello, &guestProf, 1u, 2u, 3u, 4u, wire, sizeof(wire));
        WirePacketHeader hdr = {};
        HelloPayload decodedHello = {};
        PeerAiProfileSnapshot decodedProf = {};
        lss::test::CheckTrue("selectedHeroIndex wire roundtrip exact",
                             hl > 0u && DecodeHelloWithProfilePacket(wire, hl, &hdr, &decodedHello, &decodedProf) &&
                             (hdr.flags & kHelloFlagHasSelectedHero) != 0u &&
                             decodedProf.hasSelectedHero &&
                             decodedProf.selectedHeroIndex == static_cast<uint8_t>(lss::HERO_CHAOS_SORCERER));

        PeerAiProfileSnapshot badHeroProf = guestProf;
        badHeroProf.selectedHeroIndex = static_cast<uint8_t>(lss::kHeroCount);
        lss::test::CheckEq("Out-of-range selectedHeroIndex rejected on encode",
                           EncodeHelloWithProfilePacket(kOpHelloAck, hello, &badHeroProf, 1u, 2u, 3u, 4u,
                                                        wire, sizeof(wire)),
                           static_cast<size_t>(0u));
    });

    allure::step("Sync 0-item AI_CUSTOM and cells[] reorder delta via HostLobbySlotsSnapshot", [&]() {
        HostLobbySlotsSnapshot zeroCustom = {};
        zeroCustom.valid = true;
        zeroCustom.slots[0].kind = LSS_SLOT_OPEN;
        zeroCustom.slots[0].heroIndex = 0xFFu;
        zeroCustom.slots[1].kind = LSS_SLOT_AI_CUSTOM;
        zeroCustom.slots[1].level = 19u;
        zeroCustom.slots[1].heroIndex = static_cast<uint8_t>(lss::HERO_MEKBOY);
        zeroCustom.slots[1].gearCount = 0u;
        zeroCustom.slots[1].hasCells = 1u;
        zeroCustom.slots[1].customReady = 1u;

        host.SetHostLobbyMode(LSS_MODE_AI);
        host.SetLocalLobbyProfile(hostProf, false);
        host.SetHostLobbySlots(zeroCustom);
        guest.SetLocalLobbyProfile(guestProf, false);
        host.Tick(hostParty, 1000u, log.Ports());
        lss::test::CheckTrue("2-human Hello/HelloAck exchanges 0-item CUSTOM",
                             !log.sent.empty() && log.sent.back().bytes[0] == kOpHello &&
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1010u, log.Ports()) &&
                             host.OnWirePacket(hostParty, guestUidLo, 0u,
                                               log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                               1020u, log.Ports()));

        HostLobbySlotsSnapshot guestSlots = {};
        lss::test::CheckTrue("Guest mirrors 0-item AI CUSTOM with customReady=1",
                             guest.ReadRemoteHostLobbySlots(&guestSlots) &&
                             guestSlots.valid &&
                             guestSlots.slots[1].kind == LSS_SLOT_AI_CUSTOM &&
                             guestSlots.slots[1].level == 19u &&
                             guestSlots.slots[1].heroIndex == static_cast<uint8_t>(lss::HERO_MEKBOY) &&
                             guestSlots.slots[1].gearCount == 0u &&
                             guestSlots.slots[1].hasCells == 1u &&
                             guestSlots.slots[1].customReady == 1u);

        HostLobbySlotsSnapshot reorderedA = zeroCustom;
        reorderedA.slots[1].gearCount = 2u;
        reorderedA.slots[1].gear[0] = 5u;
        reorderedA.slots[1].gear[1] = 6u;
        reorderedA.slots[1].cells[0] = 0u;
        reorderedA.slots[1].cells[1] = 3u;
        host.SetHostLobbySlots(reorderedA);
        host.Tick(hostParty, 1030u, log.Ports());
        lss::test::CheckTrue("Guest accepts initial 2-item CUSTOM layout",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1040u, log.Ports()));

        HostLobbySlotsSnapshot reorderedB = reorderedA;
        reorderedB.slots[1].cells[0] = 2u;
        reorderedB.slots[1].cells[1] = 5u;
        const size_t beforeCellReorder = log.sent.size();
        host.SetHostLobbySlots(reorderedB);
        host.Tick(hostParty, 1050u, log.Ports());
        lss::test::CheckEq("cells[] reorder emits dirty Hello", log.sent.size(), beforeCellReorder + 1u);
        lss::test::CheckTrue("Guest syncs reordered cells [2, 5]",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1060u, log.Ports()) &&
                             guest.ReadRemoteHostLobbySlots(&guestSlots) &&
                             guestSlots.slots[1].cells[0] == 2u &&
                             guestSlots.slots[1].cells[1] == 5u);
    });

    allure::step("Verify 2-human hero indices and ReadActiveTwoHumanHeroes on Host and Guest", [&]() {
        SyncSnapshotPayload payload = MakePayload(LSS_SLOT_AI_CUSTOM, 0u, 99u);
        payload.hasHumanHeroes = true;
        payload.hostHeroIndex = static_cast<uint8_t>(lss::HERO_FARSEER);
        payload.guestHeroIndex = static_cast<uint8_t>(lss::HERO_CHAOS_SORCERER);
        payload.hasHostPaint = true;
        payload.hostPaint.hero_id = lss::HERO_FARSEER;
        std::strcpy(payload.hostPaint.chapter_key, "Eldar_Ulthwe");
        payload.hasGuestBank = lss::open_sync::BuildFrozenGuestBankFromLobbyProfile(
            payload.session, guestProf, &payload.guestBank);
        payload.hasGuestPaint = true;
        payload.guestPaint = guestProf.paint;

        const size_t snapLen = EncodeSnapshotPacket(
            payload, hostParty.partyUidLo, hostParty.partyUidHi, hostUidLo, 0u, wire, sizeof(wire));
        WirePacketHeader hdr = {};
        SyncSnapshotPayload decodedSnap = {};
        lss::test::CheckTrue("2-human hero indices and paints roundtrip",
                             snapLen > 0u && DecodeSnapshotPacket(wire, snapLen, &hdr, &decodedSnap) &&
                             (hdr.flags & kFlagHasHumanHeroes) != 0u &&
                             decodedSnap.hasHumanHeroes &&
                             decodedSnap.hostHeroIndex == static_cast<uint8_t>(lss::HERO_FARSEER) &&
                             decodedSnap.guestHeroIndex == static_cast<uint8_t>(lss::HERO_CHAOS_SORCERER) &&
                             decodedSnap.hasHostPaint &&
                             std::strcmp(decodedSnap.hostPaint.chapter_key, "Eldar_Ulthwe") == 0 &&
                             decodedSnap.hasGuestPaint &&
                             std::strcmp(decodedSnap.guestPaint.chapter_key, "Chaos_Black_Legion") == 0);

        lss::test::CheckTrue("Host BeginHostSync succeeds", host.BeginHostSync(hostParty, payload, 1100u, log.Ports()));
        lss::test::CheckTrue("Guest ACKs snapshot",
                             guest.OnWirePacket(guestParty, hostUidLo, 0u,
                                                log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                                1110u, log.Ports()));
        lss::test::CheckTrue("Host ingests ACK",
                             host.OnWirePacket(hostParty, guestUidLo, 0u,
                                               log.sent.back().bytes.data(), log.sent.back().bytes.size(),
                                               1120u, log.Ports()));

        ActiveTwoHumanHeroes hostHeroes = {}, guestHeroes = {};
        lss::test::CheckTrue("Host ReadActiveTwoHumanHeroes matches",
                             host.ReadActiveTwoHumanHeroes(&hostHeroes) &&
                             hostHeroes.hostHeroIndex == lss::HERO_FARSEER &&
                             hostHeroes.guestHeroIndex == lss::HERO_CHAOS_SORCERER &&
                             hostHeroes.hostUidLo == hostUidLo &&
                             hostHeroes.guestUidLo == guestUidLo);
        lss::test::CheckTrue("Guest ReadActiveTwoHumanHeroes matches",
                             guest.ReadActiveTwoHumanHeroes(&guestHeroes) &&
                             guestHeroes.hostHeroIndex == lss::HERO_FARSEER &&
                             guestHeroes.guestHeroIndex == lss::HERO_CHAOS_SORCERER &&
                             guestHeroes.hostUidLo == hostUidLo &&
                             guestHeroes.guestUidLo == guestUidLo);

        SyncSnapshotPayload missingHeroPayload = payload;
        missingHeroPayload.hasHumanHeroes = false;
        const size_t noHeroLen = EncodeSnapshotPacket(
            missingHeroPayload, hostParty.partyUidLo, hostParty.partyUidHi, hostUidLo, 0u, wire, sizeof(wire));
        OpenPartySyncState badGuest;
        badGuest.SetLocalLobbyProfile(guestProf, false);
        ActiveTwoHumanHeroes badHeroes = {};
        lss::test::CheckTrue("Guest accepts snapshot without human heroes",
                             badGuest.OnWirePacket(guestParty, hostUidLo, 0u, wire, noHeroLen, 1200u, log.Ports()));
        lss::test::CheckFalse("ReadActiveTwoHumanHeroes returns false when unset",
                              badGuest.ReadActiveTwoHumanHeroes(&badHeroes));
    });
}

TEST(OpenPartySyncIntegration, ThreeHumanOpenSyncLockstep) {
    allure::test()
        .name("Three-human open sync lockstep tracks cards by UID, splits large palettes, and enforces ACK barrier")
        .description(
            "In a 3-player open lobby, both guests receive peer lobby cards indexed by UID, split "
            "maximum-length human palettes into a frozen roster + bounded Start frame, require both "
            "guest ACKs before host `Acked`, and cancel cleanly if a seat changes or departs.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadRemoteLobbyProfileByUid` — UID-keyed peer profile lookup excluding self and absent seats.\n"
            "2. `BeginHostSyncV3` — compact proto v3 3-player handshake with optional split palette roster.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Three-human open sync lockstep and palette split")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    TestSink sink;
    RunThreeHumanOpenSyncLockstep(sink);
}

TEST(OpenPartySyncIntegration, LssFsTwelveHeroAndArenaV3) {
    allure::test()
        .name("Final Stand 12-hero profiles and non-Colosseum arena keys roundtrip under 1536 bytes")
        .description(
            "Final Stand extends the hero roster to 12 heroes (`0..11`) and supports custom arena "
            "keys (`survive_lssfs_anvil`, `calderis`, `quickplay_07`) inside compact proto v3 frames.\n\n"
            "**Technical terms:**\n\n"
            "1. `kProductLssFs` — Final Stand product ID enabling 16-slot peer profile banks.\n"
            "2. `arenaKey` — compact ASCII map identifier propagated in proto v3 snapshots.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Final Stand 12-hero profile and arena v3 replication")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    using namespace lss::open_sync;
    using namespace lss::version;

    allure::step("Roundtrip 12-hero LSSFS HelloWithProfile indices 8..11", [&]() {
        PeerAiProfileSnapshot fsProf = {};
        fsProf.valid = true;
        fsProf.revision = 55u;
        fsProf.hasSelectedHero = true;
        fsProf.selectedHeroIndex = 11u;
        for (unsigned h = 8u; h < 12u; ++h) {
            PeerAiProfileEntry& e = fsProf.heroes[h];
            e.valid = true;
            e.level = 15u + (h - 8u);
            e.gearCount = 2u;
            e.gear[0] = 400u + h;
            e.gear[1] = 420u + h;
            e.hasCells = true;
            e.cells[0] = 1u;
            e.cells[1] = 4u;
        }
        fsProf.hasPaint = true;
        fsProf.paint.hero_id = 11u;
        std::strcpy(fsProf.paint.chapter_key, "Chaos_Black_Legion");

        HelloPayload helloIn = {};
        helloIn.protoVersion = kProductProtoV2;
        helloIn.productId = kProductLssFs;
        helloIn.major = static_cast<uint16_t>(kMajor);
        helloIn.minor = static_cast<uint16_t>(kMinor);
        helloIn.patch = static_cast<uint16_t>(kPatch);
        helloIn.globalMode = LSS_MODE_AI;

        uint8_t helloWire[kMaxWirePacketBytes] = {};
        const size_t helloLen = EncodeHelloWithProfilePacket(
            kOpHelloAck, helloIn, &fsProf, 0x2222u, 0u, 0x3333u, 0u, helloWire, sizeof(helloWire));
        WirePacketHeader helloHdr = {};
        HelloPayload helloOut = {};
        PeerAiProfileSnapshot decodedProf = {};
        lss::test::CheckTrue("LSSFS HelloWithProfile encodes within wire bounds",
                             helloLen > kSyncHeaderBytes && helloLen <= kMaxWirePacketBytes);
        lss::test::CheckTrue("LSSFS HelloWithProfile decodes heroes 8..11",
                             DecodeHelloWithProfilePacket(helloWire, helloLen, &helloHdr, &helloOut, &decodedProf) &&
                             helloOut.productId == kProductLssFs &&
                             decodedProf.valid &&
                             decodedProf.hasSelectedHero &&
                             decodedProf.selectedHeroIndex == 11u &&
                             decodedProf.heroes[8].valid && decodedProf.heroes[8].level == 15u &&
                             decodedProf.heroes[11].valid && decodedProf.heroes[11].level == 18u &&
                             decodedProf.heroes[11].gear[0] == 411u &&
                             decodedProf.hasPaint && decodedProf.paint.hero_id == 11u &&
                             std::strcmp(decodedProf.paint.chapter_key, "Chaos_Black_Legion") == 0);
    });

    auto makeFsV3Base = [&](unsigned gen, uint8_t guestCount) -> SyncSnapshotV3Payload {
        SyncSnapshotV3Payload v3 = {};
        v3.session.abi_version = LSS_SESSION_STATE_ABI_V1;
        v3.session.struct_size = sizeof(v3.session);
        v3.session.phase = LSS_SESSION_FROZEN;
        v3.session.start_kind = LSS_START_LOCAL;
        v3.session.global_mode = LSS_MODE_AI;
        v3.session.legacy_mode = 2u;
        v3.session.generation = gen;
        v3.session.freeze_generation = gen;
        v3.session.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        v3.session.slots[0].kind = LSS_SLOT_HUMAN;
        v3.session.slots[0].fields = LSS_SLOT_HAS_KIND;
        v3.origAiSlot = 0u;
        v3.guestCount = guestCount;

        v3.hostSlot.occupied = 1u;
        v3.hostSlot.worldSlot = 1u;
        v3.hostSlot.heroIndex = 9u;
        v3.hostSlot.level = 20u;
        v3.hostSlot.gearCount = 3u;
        v3.hostSlot.hasCells = 1u;
        v3.hostSlot.hasPaint = 1u;
        v3.hostSlot.uidLo = 0x9C4132u;
        v3.hostSlot.items[0] = {450u, 0u};
        v3.hostSlot.items[1] = {451u, 3u};
        v3.hostSlot.items[2] = {452u, 4u};
        std::strcpy(v3.hostSlot.chapterKey, "Space_Marines_Blood_Ravens");

        v3.guestSlots[0].occupied = 1u;
        v3.guestSlots[0].worldSlot = 2u;
        v3.guestSlots[0].heroIndex = 11u;
        v3.guestSlots[0].level = 19u;
        v3.guestSlots[0].gearCount = 4u;
        v3.guestSlots[0].hasCells = 1u;
        v3.guestSlots[0].hasPaint = 1u;
        v3.guestSlots[0].uidLo = 0xB1F5EAu;
        for (unsigned i = 0u; i < 4u; ++i) {
            v3.guestSlots[0].items[i] = {470u + i, static_cast<uint8_t>(i)};
        }
        std::strcpy(v3.guestSlots[0].chapterKey, "Chaos_Black_Legion");
        return v3;
    };

    uint8_t wire[kMaxCompactPacketBytes] = {};
    WirePacketHeader hdr = {};

    allure::step("Roundtrip LSSFS 2-human AI_CUSTOM + arenaKey=survive_lssfs_anvil", [&]() {
        SyncSnapshotV3Payload v3Custom = makeFsV3Base(101u, 1u);
        v3Custom.session.slots[1].kind = LSS_SLOT_AI_CUSTOM;
        v3Custom.session.slots[1].fields =
            LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        v3Custom.session.slots[1].level = 18u;
        v3Custom.session.slots[1].gear_count = 2u;
        std::strcpy(v3Custom.session.slots[1].hero, "hero10");
        v3Custom.session.slots[1].gear[0] = 440u;
        v3Custom.session.slots[1].gear[1] = 441u;
        v3Custom.session.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
        v3Custom.hasArenaKey = true;
        std::strcpy(v3Custom.arenaKey, "survive_lssfs_anvil");
        v3Custom.hasCustomPaint = true;
        v3Custom.customPaint.abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
        v3Custom.customPaint.struct_size = sizeof(v3Custom.customPaint);
        v3Custom.customPaint.generation = 101u;
        v3Custom.customPaint.freeze_generation = 101u;
        v3Custom.customPaint.world_slot = 3u;
        v3Custom.customPaint.kind = LSS_SLOT_AI_CUSTOM;
        v3Custom.customPaint.has_paint = 1u;
        v3Custom.customPaint.race = 6u;
        v3Custom.customPaint.ordinal = 10u;
        std::strcpy(v3Custom.customPaint.hero, "hero10");
        std::strcpy(v3Custom.customPaint.chapter_key, "IG_Cadian");

        const size_t lenCustom = EncodeSnapshotV3Packet(
            v3Custom, 0x12345678u, 0u, v3Custom.hostSlot.uidLo, 0u, wire, sizeof(wire));
        SyncSnapshotV3Payload decCustom = {};
        lss::test::CheckTrue("AI_CUSTOM + anvil roundtrips <= 1536B",
                             lenCustom > kSyncHeaderBytes && lenCustom <= kMaxCompactPacketBytes &&
                             DecodeSnapshotV3Packet(wire, lenCustom, &hdr, &decCustom) &&
                             decCustom.hostSlot.heroIndex == 9u &&
                             decCustom.guestSlots[0].heroIndex == 11u &&
                             decCustom.hasArenaKey &&
                             std::strcmp(decCustom.arenaKey, "survive_lssfs_anvil") == 0 &&
                             decCustom.hasCustomPaint &&
                             std::strcmp(decCustom.customPaint.chapter_key, "IG_Cadian") == 0);
    });

    allure::step("Roundtrip LSSFS 2-human AI_RANDOM + 8 paints + calderis and 3-human quickplay_07", [&]() {
        SyncSnapshotV3Payload v3Random = makeFsV3Base(102u, 1u);
        v3Random.session.slots[1].kind = LSS_SLOT_AI_RANDOM;
        v3Random.session.slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        v3Random.session.slots[1].level = 16u;
        v3Random.hasArenaKey = true;
        std::strcpy(v3Random.arenaKey, "survive_lssfs_calderis");
        v3Random.hasRandomPaint = true;
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
            LssFrozenRandomPaintV1& rp = v3Random.randomPaints[h];
            rp.abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
            rp.struct_size = sizeof(rp);
            rp.generation = 102u;
            rp.freeze_generation = 102u;
            rp.world_slot = 3u;
            rp.hero_index = h;
            rp.valid = 1u;
            std::strcpy(rp.chapter_key, "Eldar_Ulthwe");
        }
        const size_t lenRandom = EncodeSnapshotV3Packet(
            v3Random, 0x12345678u, 0u, v3Random.hostSlot.uidLo, 0u, wire, sizeof(wire));
        SyncSnapshotV3Payload decRandom = {};
        lss::test::CheckTrue("AI_RANDOM + calderis roundtrips <= 1536B",
                             lenRandom > kSyncHeaderBytes && lenRandom <= kMaxCompactPacketBytes &&
                             DecodeSnapshotV3Packet(wire, lenRandom, &hdr, &decRandom) &&
                             decRandom.hasRandomPaint &&
                             std::strcmp(decRandom.randomPaints[7].chapter_key, "Eldar_Ulthwe") == 0 &&
                             std::strcmp(decRandom.arenaKey, "survive_lssfs_calderis") == 0);

        SyncSnapshotV3Payload v3Three = makeFsV3Base(103u, 2u);
        v3Three.session.slots[1].kind = LSS_SLOT_HUMAN;
        v3Three.session.slots[1].fields = LSS_SLOT_HAS_KIND;
        v3Three.guestSlots[0].heroIndex = 8u;
        v3Three.guestSlots[1].occupied = 1u;
        v3Three.guestSlots[1].worldSlot = 3u;
        v3Three.guestSlots[1].heroIndex = 11u;
        v3Three.guestSlots[1].level = 20u;
        v3Three.guestSlots[1].gearCount = 2u;
        v3Three.guestSlots[1].hasCells = 1u;
        v3Three.guestSlots[1].hasPaint = 1u;
        v3Three.guestSlots[1].uidLo = 0x9C4134u;
        v3Three.guestSlots[1].items[0] = {490u, 2u};
        v3Three.guestSlots[1].items[1] = {491u, 5u};
        std::strcpy(v3Three.guestSlots[1].chapterKey, "Chaos_Alpha_Legion");
        v3Three.hasArenaKey = true;
        std::strcpy(v3Three.arenaKey, "survive_lssfs_quickplay_07");

        const size_t lenThree = EncodeSnapshotV3Packet(
            v3Three, 0x12345678u, 0u, v3Three.hostSlot.uidLo, 0u, wire, sizeof(wire));
        SyncSnapshotV3Payload decThree = {};
        lss::test::CheckTrue("3-human OPEN+OPEN + quickplay_07 roundtrips <= 1536B",
                             lenThree > kSyncHeaderBytes && lenThree <= kMaxCompactPacketBytes &&
                             DecodeSnapshotV3Packet(wire, lenThree, &hdr, &decThree) &&
                             decThree.guestCount == 2u &&
                             decThree.guestSlots[0].heroIndex == 8u &&
                             decThree.guestSlots[1].heroIndex == 11u &&
                             std::strcmp(decThree.guestSlots[1].chapterKey, "Chaos_Alpha_Legion") == 0 &&
                             std::strcmp(decThree.arenaKey, "survive_lssfs_quickplay_07") == 0);
    });
}

// =============================================================================
// Parameterized Compact (v3) vs Verbose (v1) Toggle Suites
// =============================================================================

struct PresetPaintCase {
    const char* caseId;
    bool fs;
    unsigned mode;
    const char* paintModeLabel;
};

inline void PrintTo(const PresetPaintCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class PresetAndDefaultGuestStartSuite : public ::testing::TestWithParam<PresetPaintCase> {};

TEST_P(PresetAndDefaultGuestStartSuite, PreservesStockPresetDefaultOrOmittedPaint) {
    const PresetPaintCase& tc = GetParam();
    const std::string title = std::string("Guest start paint fallback (") +
                              (tc.fs ? "LSSFS v3" : "LSS v1") + "): " + tc.paintModeLabel;

    allure::test()
        .name(title)
        .description(
            "When an AI companion uses a stock chapter preset, an explicit native default, or a "
            "legacy omitted paint record, the guest must preserve the exact paint state and companion "
            "summon gear across both v1 and compact v3 snapshots.\n\n"
            "**Technical terms:**\n\n"
            "1. `has_paint` — `1` for stock chapter presets, `0` for explicit native defaults.\n"
            "2. `ReadActiveGuestAiPaint` / `ReadActiveV3Payload` — v1 and v3 guest AI paint accessors.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Preset, native default, and omitted paint guest start")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp")
        .parameter("variant", tc.fs ? "LSSFS_v3" : "LSS_v1")
        .parameter("paint_mode", tc.paintModeLabel)
        .hiddenParameter("value", tc.caseId);

    TestSink sink;
    RunPresetAndDefaultGuestStart(tc.fs, tc.mode, sink);
}

INSTANTIATE_TEST_SUITE_P(
    PresetPaintMatrix,
    PresetAndDefaultGuestStartSuite,
    ::testing::Values(
        PresetPaintCase{"LSS_v1_NamedPreset", false, 0u, "NamedPreset"},
        PresetPaintCase{"LSS_v1_ExplicitDefault", false, 1u, "ExplicitNativeDefault"},
        PresetPaintCase{"LSS_v1_OmittedPaint", false, 2u, "LegacyOmittedPaint"},
        PresetPaintCase{"LSSFS_v3_NamedPreset", true, 0u, "NamedPreset"},
        PresetPaintCase{"LSSFS_v3_ExplicitDefault", true, 1u, "ExplicitNativeDefault"},
        PresetPaintCase{"LSSFS_v3_OmittedPaint", true, 2u, "LegacyOmittedPaint"}
    ),
    CaseParamName());

struct ReadySelectionCase {
    const char* caseId;
    bool compact;
    bool editPaint;
};

inline void PrintTo(const ReadySelectionCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class GuestReadySelectionAtStartSuite : public ::testing::TestWithParam<ReadySelectionCase> {};

TEST_P(GuestReadySelectionAtStartSuite, GuardsEditedHeroAndPaintAgainstStaleStart) {
    const ReadySelectionCase& tc = GetParam();
    const std::string title = std::string("Guest selection guard at start (") +
                              (tc.compact ? "v3_compact" : "v1_verbose") + "): " +
                              (tc.editPaint ? "edited_paint" : "edited_hero");

    allure::test()
        .name(title)
        .description(
            "If a guest changes their selected hero or army painter palette colors at the same "
            "settings revision right as the host clicks Start, the guest must refuse the stale "
            "snapshot until the host sends a matching one.\n\n"
            "**Technical terms:**\n\n"
            "1. `MatchesLocalGuestSelection` — verifies frozen hero index and palette match local guest state.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Guest selection and palette race guard")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("protocol", tc.compact ? "v3_compact" : "v1_verbose")
        .parameter("edit_kind", tc.editPaint ? "paint_pattern" : "hero_selection")
        .hiddenParameter("value", tc.caseId);

    TestSink sink;
    RunGuestReadySelectionAtStart(tc.compact, tc.editPaint, sink);
}

INSTANTIATE_TEST_SUITE_P(
    SelectionGuards,
    GuestReadySelectionAtStartSuite,
    ::testing::Values(
        ReadySelectionCase{"V1_EditPaint", false, true},
        ReadySelectionCase{"V1_EditHero", false, false},
        ReadySelectionCase{"V3_EditPaint", true, true},
        ReadySelectionCase{"V3_EditHero", true, false}
    ),
    CaseParamName());

struct CompactToggleCase {
    const char* caseId;
    bool compact;
};

inline void PrintTo(const CompactToggleCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class ConsecutiveGuestCountdownsSuite : public ::testing::TestWithParam<CompactToggleCase> {};

TEST_P(ConsecutiveGuestCountdownsSuite, IsolatesCancelledAndFreshCountdowns) {
    const CompactToggleCase& tc = GetParam();
    const std::string title = std::string("Consecutive guest countdowns (") +
                              (tc.compact ? "v3_compact" : "v1_verbose") + ")";

    allure::test()
        .name(title)
        .description(
            "When a host cancels one match countdown and immediately starts another, delayed frames "
            "or cancel packets from the prior countdown must never interfere with the active match, "
            "and leaving/rejoining resets countdown history cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `freeze_generation` — monotonic countdown token preventing stale packet replay.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Consecutive countdown generation isolation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("protocol", tc.compact ? "v3_compact" : "v1_verbose")
        .hiddenParameter("value", tc.caseId);

    TestSink sink;
    RunConsecutiveGuestCountdowns(tc.compact, sink);
}

INSTANTIATE_TEST_SUITE_P(
    ProtocolToggles,
    ConsecutiveGuestCountdownsSuite,
    ::testing::Values(
        CompactToggleCase{"V1_Verbose", false},
        CompactToggleCase{"V3_Compact", true}
    ),
    CaseParamName());

struct CustomPaletteVariantCase {
    const char* caseId;
    bool fs;
};

inline void PrintTo(const CustomPaletteVariantCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class CustomPalettePartyStartSuite : public ::testing::TestWithParam<CustomPaletteVariantCase> {};

TEST_P(CustomPalettePartyStartSuite, ReplicatesAndValidatesCustomPalettes) {
    const CustomPaletteVariantCase& tc = GetParam();
    const std::string title = std::string("Custom AI palette party start (") +
                              (tc.fs ? "LSSFS v3" : "LSS v1") + ")";

    allure::test()
        .name(title)
        .description(
            "When a host configures a custom AI companion with custom army painter materials and "
            "badge, both host and guest must replicate the exact palette, preserve legacy preset "
            "compatibility, and reject incomplete materials or mismatched heroes.\n\n"
            "**Technical terms:**\n\n"
            "1. `LssArmyPainterPalette` — primary, secondary, tint, extra, badge, and pattern record.\n"
            "2. `kMaxCompactPacketBytes` — 1536-byte limit enforced when crowded palettes exceed compact capacity.")
        .epic("Multiplayer & Native Runtime")
        .feature("Open-Mode Party Sync & Paint Replication")
        .story("Custom AI palette start handshake and bounds")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("variant", tc.fs ? "LSSFS_v3" : "LSS_v1")
        .hiddenParameter("value", tc.caseId);

    TestSink sink;
    RunCustomPalettePartyStart(tc.fs, sink);
}

INSTANTIATE_TEST_SUITE_P(
    VariantPalettes,
    CustomPalettePartyStartSuite,
    ::testing::Values(
        CustomPaletteVariantCase{"LSS_v1", false},
        CustomPaletteVariantCase{"LSSFS_v3", true}
    ),
    CaseParamName());

// =============================================================================
// Preserved CLI Modes (--palette-host, --palette-guest, --test-*)
// =============================================================================

int PaletteFixtureCommand(const std::vector<std::string>& args) {
    const bool hostCommand = (args.size() == 3u && args[0] == "--palette-host");
    const bool guestCommand = (args.size() == 4u && args[0] == "--palette-guest");
    if (!hostCommand && !guestCommand) {
        return 1;
    }
    const bool fs = (args[1] == "lssfs");
    if (!fs && args[1] != "lss") {
        return 1;
    }
    WireLog log;
    if (hostCommand) {
        OpenPartySyncState host;
        if (!StartPaletteHost(fs, host, log) || log.sent.size() != 1u) {
            return 1;
        }
        const auto& bytes = log.sent.front().bytes;
        std::ofstream out(args[2], std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        out.close();
        return out ? 0 : 1;
    }
    std::ifstream in(args[2], std::ios::binary);
    if (!in) {
        return 1;
    }
    const std::vector<uint8_t> bytes{
        std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()
    };
    LssSessionStateV1 session = {};
    LssFrozenAiPaintV1 paint = {};
    if (!StartPaletteGuest(fs, bytes, log, session, paint) || !paint.palette.present) {
        return 1;
    }
    const auto& slot = session.slots[paint.world_slot - 2u];
    const auto& p = paint.palette;
    std::ofstream out(args[3], std::ios::binary);
    out << "{\n  \"chapter\": " << std::quoted(paint.chapter_key)
        << ",\n  \"hero\": " << std::quoted(slot.hero)
        << ",\n  \"world_slot\": " << paint.world_slot << ",\n  \"level\": " << slot.level
        << ",\n  \"gear\": [";
    for (unsigned i = 0u; i < slot.gear_count; ++i) {
        out << (i ? ", " : "") << slot.gear[i];
    }
    out << "],\n  \"pattern\": " << p.pattern << ",\n  \"primary\": " << std::quoted(p.primary)
        << ",\n  \"secondary\": " << std::quoted(p.secondary) << ",\n  \"tint\": " << std::quoted(p.tint)
        << ",\n  \"extra\": " << std::quoted(p.extra) << ",\n  \"badge\": " << std::quoted(p.badge)
        << "\n}\n";
    out.close();
    return out ? 0 : 1;
}

int HandleOpenPartySyncCli(const std::vector<std::string>& args) {
    if (args.empty()) {
        return -1;
    }
    if (args[0] == "--test-human-profiles") {
        unsigned checks = 0u, failures = 0u;
        const TestSink sink{false, &checks, &failures};
        for (bool compact : {false, true}) {
            RunConsecutiveGuestCountdowns(compact, sink);
            RunGuestReadySelectionAtStart(compact, true, sink);
            RunGuestReadySelectionAtStart(compact, false, sink);
        }
        RunThreeHumanOpenSyncLockstep(sink);
        RunTwoHumanPaintSnapshots(sink);
        RunCompactV3SnapshotPacket(sink);
        for (bool fs : {false, true}) {
            for (unsigned mode = 0u; mode < 3u; ++mode) {
                RunPresetAndDefaultGuestStart(fs, mode, sink);
            }
            RunCustomPalettePartyStart(fs, sink);
        }
        std::printf("human lobby profiles and frozen palettes: %u checks, %u failures\n",
                    checks, failures);
        return failures ? 1 : 0;
    }
    if (args[0] == "--test-custom-palette") {
        unsigned checks = 0u, failures = 0u;
        const TestSink sink{false, &checks, &failures};
        for (bool fs : {false, true}) {
            RunCustomPalettePartyStart(fs, sink);
            for (unsigned mode = 0u; mode < 3u; ++mode) {
                RunPresetAndDefaultGuestStart(fs, mode, sink);
            }
        }
        RunWireCodecAndCorruption(sink);
        RunCompactV3SnapshotPacket(sink);
        std::printf("custom palette and snapshot codecs: %u checks, %u failures\n",
                    checks, failures);
        return failures ? 1 : 0;
    }
    if (args[0] == "--palette-host" || args[0] == "--palette-guest") {
        return PaletteFixtureCommand(args);
    }
    return -1;
}

const bool g_cliRegistered = ([]() {
    lss::test::RegisterCliHandler(&HandleOpenPartySyncCli);
    return true;
})();

} // namespace
