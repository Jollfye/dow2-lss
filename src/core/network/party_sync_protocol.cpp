#include "party_sync_protocol.h"

#include <cstring>

#include "../model/rules/last_stand_settings.h"

namespace lss::open_sync {
namespace {

inline constexpr uint8_t kMagic[4] = {'L', 'S', 'S', 'O'};
inline constexpr size_t kHeaderHashBytes = 36u;
// The preset record on the wire predates the local palette field.
inline constexpr size_t kSerializedAiPaintBytes = offsetof(LssFrozenAiPaintV1, palette);

static_assert(sizeof(LssSessionStateV1) == 188u, "session state ABI must stay 188 bytes");
static_assert(sizeof(LssFrozenRandomPaintV1) == 296u, "random paint ABI must match");

void WriteU16Le(uint8_t* dst, size_t* offset, uint16_t value) {
    dst[*offset + 0u] = static_cast<uint8_t>(value & 0xFFu);
    dst[*offset + 1u] = static_cast<uint8_t>((value >> 8u) & 0xFFu);
    *offset += 2u;
}

uint16_t ReadU16Le(const uint8_t* src, size_t* offset) {
    const uint16_t value = static_cast<uint16_t>(src[*offset + 0u]) |
        (static_cast<uint16_t>(src[*offset + 1u]) << 8u);
    *offset += 2u;
    return value;
}

void WriteU32Le(uint8_t* dst, size_t* offset, uint32_t value) {
    dst[*offset + 0u] = static_cast<uint8_t>(value & 0xFFu);
    dst[*offset + 1u] = static_cast<uint8_t>((value >> 8u) & 0xFFu);
    dst[*offset + 2u] = static_cast<uint8_t>((value >> 16u) & 0xFFu);
    dst[*offset + 3u] = static_cast<uint8_t>((value >> 24u) & 0xFFu);
    *offset += 4u;
}

uint32_t ReadU32Le(const uint8_t* src, size_t* offset) {
    const uint32_t value = static_cast<uint32_t>(src[*offset + 0u]) |
        (static_cast<uint32_t>(src[*offset + 1u]) << 8u) |
        (static_cast<uint32_t>(src[*offset + 2u]) << 16u) |
        (static_cast<uint32_t>(src[*offset + 3u]) << 24u);
    *offset += 4u;
    return value;
}

void WriteBytes(uint8_t* dst, size_t* offset, const void* src, size_t size) {
    if (size > 0u) std::memcpy(dst + *offset, src, size);
    *offset += size;
}

bool BoundedNulString(const char* text, size_t capacity) {
    if (!text || capacity == 0u) return false;
    for (size_t i = 0u; i < capacity; ++i)
        if (text[i] == '\0') return true;
    return false;
}

bool SafeAsciiToken(const char* text, size_t capacity) {
    if (!BoundedNulString(text, capacity)) return false;
    for (size_t i = 0u; text[i] != '\0'; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

size_t CompactStringEncodedLen(const char* text, size_t capacity) {
    if (!BoundedNulString(text, capacity)) return 1u;
    return 1u + std::strlen(text);
}

bool WriteCompactString(uint8_t* dst, size_t dstCap, size_t* offset,
                        const char* text, size_t capacity) {
    if (!BoundedNulString(text, capacity)) return false;
    const size_t len = std::strlen(text);
    if (len >= capacity || len > 255u || *offset + 1u + len > dstCap) return false;
    dst[(*offset)++] = static_cast<uint8_t>(len);
    WriteBytes(dst, offset, text, len);
    return true;
}

bool ReadCompactString(const uint8_t* src, size_t srcSize, size_t* offset,
                       char* dst, size_t capacity) {
    if (*offset >= srcSize || capacity == 0u) return false;
    const size_t len = src[(*offset)++];
    if (len >= capacity || *offset + len > srcSize) return false;
    std::memset(dst, 0, capacity);
    if (len > 0u) {
        std::memcpy(dst, src + *offset, len);
        *offset += len;
    }
    dst[len] = '\0';
    return true;
}

size_t CustomPaletteBytes(const LssArmyPainterPalette& p) {
    return 1u + CompactStringEncodedLen(p.primary, sizeof(p.primary)) +
        CompactStringEncodedLen(p.secondary, sizeof(p.secondary)) +
        CompactStringEncodedLen(p.tint, sizeof(p.tint)) +
        CompactStringEncodedLen(p.extra, sizeof(p.extra)) +
        CompactStringEncodedLen(p.badge, sizeof(p.badge));
}

bool WriteCustomPalette(uint8_t* dst, size_t cap, size_t* off, const LssArmyPainterPalette& p) {
    if (*off >= cap) return false;
    dst[(*off)++] = static_cast<uint8_t>(p.pattern);
    return WriteCompactString(dst, cap, off, p.primary, sizeof(p.primary)) &&
        WriteCompactString(dst, cap, off, p.secondary, sizeof(p.secondary)) &&
        WriteCompactString(dst, cap, off, p.tint, sizeof(p.tint)) &&
        WriteCompactString(dst, cap, off, p.extra, sizeof(p.extra)) &&
        WriteCompactString(dst, cap, off, p.badge, sizeof(p.badge));
}

bool ReadCustomPalette(const uint8_t* src, size_t size, size_t* off, LssArmyPainterPalette* p) {
    if (*off >= size) return false;
    const size_t start = *off;
    p->present = 1u;
    p->pattern = src[(*off)++];
    return ReadCompactString(src, size, off, p->primary, sizeof(p->primary)) &&
        ReadCompactString(src, size, off, p->secondary, sizeof(p->secondary)) &&
        ReadCompactString(src, size, off, p->tint, sizeof(p->tint)) &&
        ReadCompactString(src, size, off, p->extra, sizeof(p->extra)) &&
        ReadCompactString(src, size, off, p->badge, sizeof(p->badge)) &&
        CustomPaletteBytes(*p) == *off - start; // Reject embedded NULs.
}

bool CustomPaletteMatchesSlot(bool hasPaint, const LssFrozenAiPaintV1& p,
                              const LssSessionStateV1& s) {
    if (!LssArmyPainterPaletteValid(p.palette)) return false;
    if (!p.palette.present) return true;
    if (!hasPaint || !p.has_paint || p.world_slot < 2u || p.world_slot > 3u) return false;
    const auto& slot = s.slots[p.world_slot - 2u];
    return slot.kind == LSS_SLOT_AI_CUSTOM && (slot.fields & LSS_SLOT_HAS_HERO) &&
        BoundedNulString(p.hero, sizeof(p.hero)) && BoundedNulString(slot.hero, sizeof(slot.hero)) &&
        std::strcmp(p.hero, slot.hero) == 0;
}

bool ValidateFrozenCustomPaint(const LssFrozenAiPaintV1& p, const LssSessionStateV1& s) {
    if (s.slots[1].kind != LSS_SLOT_AI_CUSTOM && s.slots[0].kind != LSS_SLOT_AI_CUSTOM) {
        return false;
    }
    if (p.abi_version != LSS_FROZEN_AI_PAINT_ABI_V1 || p.struct_size != sizeof(p) ||
        p.generation != s.generation || p.freeze_generation != s.freeze_generation ||
        (p.world_slot != 2u && p.world_slot != 3u) || p.kind != LSS_SLOT_AI_CUSTOM ||
        p.has_paint > 1u || !BoundedNulString(p.hero, sizeof(p.hero))) {
        return false;
    }
    if (p.has_paint && !(p.palette.present && !p.chapter_key[0]) &&
        !LssFrozenAiPaintKeySafeV1(p.chapter_key)) return false;
    return true;
}

bool ValidateFrozenCustomPaintV1Legacy(const LssFrozenAiPaintV1& p, const LssSessionStateV1& s) {
    if (s.slots[1].kind != LSS_SLOT_AI_CUSTOM) return false;
    if (p.abi_version != LSS_FROZEN_AI_PAINT_ABI_V1 || p.struct_size != sizeof(p) ||
        p.generation != s.generation || p.freeze_generation != s.freeze_generation ||
        p.world_slot != 3u || p.kind != LSS_SLOT_AI_CUSTOM || p.has_paint > 1u ||
        !BoundedNulString(p.hero, sizeof(p.hero))) {
        return false;
    }
    if (p.has_paint && !(p.palette.present && !p.chapter_key[0]) &&
        !LssFrozenAiPaintKeySafeV1(p.chapter_key)) return false;
    return true;
}

bool ValidateFrozenRandomPaint(const LssFrozenRandomPaintV1& p, unsigned expectedHeroIndex,
                               const LssSessionStateV1& s, bool allowSlot2) {
    const bool hasRandomSlot = s.slots[1].kind == LSS_SLOT_AI_RANDOM ||
        (allowSlot2 && s.slots[0].kind == LSS_SLOT_AI_RANDOM);
    if (!hasRandomSlot) return false;
    if (p.abi_version != LSS_FROZEN_RANDOM_PAINT_ABI_V1 || p.struct_size != sizeof(p) ||
        p.generation != s.generation || p.freeze_generation != s.freeze_generation ||
        (p.world_slot != 3u && (!allowSlot2 || p.world_slot != 2u)) ||
        p.hero_index != expectedHeroIndex || p.valid > 1u) {
        return false;
    }
    if (p.valid != 0u && !LssFrozenAiPaintKeySafeV1(p.chapter_key)) return false;
    return true;
}

bool ValidateHostProfileEntry(const LssFrozenHostProfileEntryV1& entry, unsigned mode,
                              unsigned heroId, unsigned generation, unsigned freezeGeneration,
                              unsigned configRevision) {
    const LssFrozenHostProfileV1& p = entry.profile;
    if (entry.state > LSS_FROZEN_HOST_ENTRY_REFUSED ||
        p.abi_version != LSS_FROZEN_HOST_PROFILE_ABI_V1 || p.struct_size != sizeof(p) ||
        p.generation != generation || p.freeze_generation != freezeGeneration ||
        p.global_mode != mode || p.target != LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1 ||
        p.hero_id != heroId || p.configuration_revision != configRevision) {
        return false;
    }
    if (entry.state == LSS_FROZEN_HOST_ENTRY_VALID) {
        return entry.origin == lss::CONFIG_ORIGIN_VALID && p.profile_present == 1u &&
            p.level >= 1u && p.level <= 20u &&
            p.gear_count <= LSS_FROZEN_HOST_GEAR_MAX && p.has_cells <= 1u;
    }
    return true;
}

void FillAbsentSoloEntries(LssFrozenHostProfileBankV1* bank) {
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        LssFrozenHostProfileEntryV1& e = bank->profiles[0][h];
        std::memset(&e, 0, sizeof(e));
        e.state = LSS_FROZEN_HOST_ENTRY_ABSENT;
        e.origin = lss::CONFIG_ORIGIN_ABSENT;
        e.profile.abi_version = LSS_FROZEN_HOST_PROFILE_ABI_V1;
        e.profile.struct_size = sizeof(e.profile);
        e.profile.generation = bank->generation;
        e.profile.freeze_generation = bank->freeze_generation;
        e.profile.global_mode = LSS_MODE_SOLO;
        e.profile.target = LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1;
        e.profile.hero_id = h;
        e.profile.configuration_revision = bank->configuration_revision;
    }
}

void WriteSlot(uint8_t* dst, size_t* offset, const LssSessionSlotV1& slot) {
    WriteU32Le(dst, offset, slot.kind);
    WriteU32Le(dst, offset, slot.fields);
    WriteU32Le(dst, offset, slot.level);
    WriteU32Le(dst, offset, slot.gear_count);
    WriteBytes(dst, offset, slot.hero, sizeof(slot.hero));
    for (unsigned i = 0u; i < 7u; ++i) WriteU32Le(dst, offset, slot.gear[i]);
}

void ReadSlot(const uint8_t* src, size_t* offset, LssSessionSlotV1* slot) {
    slot->kind = ReadU32Le(src, offset);
    slot->fields = ReadU32Le(src, offset);
    slot->level = ReadU32Le(src, offset);
    slot->gear_count = ReadU32Le(src, offset);
    std::memcpy(slot->hero, src + *offset, sizeof(slot->hero));
    *offset += sizeof(slot->hero);
    for (unsigned i = 0u; i < 7u; ++i) slot->gear[i] = ReadU32Le(src, offset);
}

void WriteSession(uint8_t* dst, size_t* offset, const LssSessionStateV1& s) {
    WriteU32Le(dst, offset, s.abi_version);
    WriteU32Le(dst, offset, s.struct_size);
    WriteU32Le(dst, offset, s.phase);
    WriteU32Le(dst, offset, s.start_kind);
    WriteU32Le(dst, offset, s.global_mode);
    WriteU32Le(dst, offset, s.legacy_mode);
    WriteU32Le(dst, offset, s.generation);
    WriteU32Le(dst, offset, s.freeze_generation);
    WriteU32Le(dst, offset, s.validity);
    for (unsigned i = 0u; i < 2u; ++i) WriteSlot(dst, offset, s.slots[i]);
}

void ReadSession(const uint8_t* src, size_t* offset, LssSessionStateV1* s) {
    s->abi_version = ReadU32Le(src, offset);
    s->struct_size = ReadU32Le(src, offset);
    s->phase = ReadU32Le(src, offset);
    s->start_kind = ReadU32Le(src, offset);
    s->global_mode = ReadU32Le(src, offset);
    s->legacy_mode = ReadU32Le(src, offset);
    s->generation = ReadU32Le(src, offset);
    s->freeze_generation = ReadU32Le(src, offset);
    s->validity = ReadU32Le(src, offset);
    for (unsigned i = 0u; i < 2u; ++i) ReadSlot(src, offset, &s->slots[i]);
}

void WriteAiPaint(uint8_t* dst, size_t* offset, const LssFrozenAiPaintV1& p) {
    WriteU32Le(dst, offset, p.abi_version);
    WriteU32Le(dst, offset, kSerializedAiPaintBytes);
    WriteU32Le(dst, offset, p.generation);
    WriteU32Le(dst, offset, p.freeze_generation);
    WriteU32Le(dst, offset, p.world_slot);
    WriteU32Le(dst, offset, p.kind);
    WriteU32Le(dst, offset, p.has_paint);
    WriteU32Le(dst, offset, p.race);
    WriteU32Le(dst, offset, p.ordinal);
    WriteU32Le(dst, offset, p.definition);
    WriteBytes(dst, offset, p.hero, sizeof(p.hero));
    WriteBytes(dst, offset, p.chapter_key, sizeof(p.chapter_key));
}

bool ReadAiPaint(const uint8_t* src, size_t* offset, LssFrozenAiPaintV1* p) {
    p->abi_version = ReadU32Le(src, offset);
    if (ReadU32Le(src, offset) != kSerializedAiPaintBytes) return false;
    p->struct_size = sizeof(*p);
    p->generation = ReadU32Le(src, offset);
    p->freeze_generation = ReadU32Le(src, offset);
    p->world_slot = ReadU32Le(src, offset);
    p->kind = ReadU32Le(src, offset);
    p->has_paint = ReadU32Le(src, offset);
    p->race = ReadU32Le(src, offset);
    p->ordinal = ReadU32Le(src, offset);
    p->definition = ReadU32Le(src, offset);
    std::memcpy(p->hero, src + *offset, sizeof(p->hero));
    *offset += sizeof(p->hero);
    std::memcpy(p->chapter_key, src + *offset, sizeof(p->chapter_key));
    *offset += sizeof(p->chapter_key);
    return true;
}

void WriteRandomPaint(uint8_t* dst, size_t* offset, const LssFrozenRandomPaintV1& p) {
    WriteU32Le(dst, offset, p.abi_version);
    WriteU32Le(dst, offset, p.struct_size);
    WriteU32Le(dst, offset, p.generation);
    WriteU32Le(dst, offset, p.freeze_generation);
    WriteU32Le(dst, offset, p.world_slot);
    WriteU32Le(dst, offset, p.hero_index);
    WriteU32Le(dst, offset, p.valid);
    WriteU32Le(dst, offset, p.race);
    WriteU32Le(dst, offset, p.ordinal);
    WriteU32Le(dst, offset, p.definition);
    WriteBytes(dst, offset, p.chapter_key, sizeof(p.chapter_key));
}

void ReadRandomPaint(const uint8_t* src, size_t* offset, LssFrozenRandomPaintV1* p) {
    p->abi_version = ReadU32Le(src, offset);
    p->struct_size = ReadU32Le(src, offset);
    p->generation = ReadU32Le(src, offset);
    p->freeze_generation = ReadU32Le(src, offset);
    p->world_slot = ReadU32Le(src, offset);
    p->hero_index = ReadU32Le(src, offset);
    p->valid = ReadU32Le(src, offset);
    p->race = ReadU32Le(src, offset);
    p->ordinal = ReadU32Le(src, offset);
    p->definition = ReadU32Le(src, offset);
    std::memcpy(p->chapter_key, src + *offset, sizeof(p->chapter_key));
    *offset += sizeof(p->chapter_key);
}

void WriteHostProfileEntry(uint8_t* dst, size_t* offset, const LssFrozenHostProfileEntryV1& e) {
    WriteU32Le(dst, offset, e.state);
    WriteU32Le(dst, offset, e.origin);
    WriteU32Le(dst, offset, e.profile.abi_version);
    WriteU32Le(dst, offset, e.profile.struct_size);
    WriteU32Le(dst, offset, e.profile.generation);
    WriteU32Le(dst, offset, e.profile.freeze_generation);
    WriteU32Le(dst, offset, e.profile.global_mode);
    WriteU32Le(dst, offset, e.profile.target);
    WriteU32Le(dst, offset, e.profile.hero_id);
    WriteU32Le(dst, offset, e.profile.profile_present);
    WriteU32Le(dst, offset, e.profile.level);
    WriteU32Le(dst, offset, e.profile.gear_count);
    WriteU32Le(dst, offset, e.profile.has_cells);
    for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
        WriteU32Le(dst, offset, e.profile.gear[i]);
    for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
        WriteU32Le(dst, offset, e.profile.cells[i]);
    WriteU32Le(dst, offset, e.profile.configuration_revision);
}

void ReadHostProfileEntry(const uint8_t* src, size_t* offset, LssFrozenHostProfileEntryV1* e) {
    e->state = ReadU32Le(src, offset);
    e->origin = ReadU32Le(src, offset);
    e->profile.abi_version = ReadU32Le(src, offset);
    e->profile.struct_size = ReadU32Le(src, offset);
    e->profile.generation = ReadU32Le(src, offset);
    e->profile.freeze_generation = ReadU32Le(src, offset);
    e->profile.global_mode = ReadU32Le(src, offset);
    e->profile.target = ReadU32Le(src, offset);
    e->profile.hero_id = ReadU32Le(src, offset);
    e->profile.profile_present = ReadU32Le(src, offset);
    e->profile.level = ReadU32Le(src, offset);
    e->profile.gear_count = ReadU32Le(src, offset);
    e->profile.has_cells = ReadU32Le(src, offset);
    for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
        e->profile.gear[i] = ReadU32Le(src, offset);
    for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
        e->profile.cells[i] = ReadU32Le(src, offset);
    e->profile.configuration_revision = ReadU32Le(src, offset);
}

inline constexpr size_t kSerializedSessionBytes = 188u;
inline constexpr size_t kSerializedRandomPaintBytes = 296u;
inline constexpr size_t kSerializedHostEntryBytes = 28u * 4u;
inline constexpr size_t kSerializedHostBankBytes =
    6u * 4u + lss::kHeroCount * kSerializedHostEntryBytes;
inline constexpr size_t kSerializedHostPaintBytes = 4u + LSS_FROZEN_AI_PAINT_KEY_CAP;
inline constexpr size_t kSerializedPeerHeroEntryBytes = 18u * 4u;
size_t SerializedPeerProfileBankBytes(uint8_t productId) {
    return 4u + static_cast<size_t>(PeerProfileHeroCountForProduct(productId)) * kSerializedPeerHeroEntryBytes;
}
inline constexpr size_t kSerializedHostSlotEntryBytes = 6u + 7u * 2u + 7u;
inline constexpr size_t kSerializedHostSlotsBytes = 2u * kSerializedHostSlotEntryBytes;

void WriteHostProfileBank(uint8_t* dst, size_t* offset, const LssFrozenHostProfileBankV1& b) {
    WriteU32Le(dst, offset, b.abi_version);
    WriteU32Le(dst, offset, b.struct_size);
    WriteU32Le(dst, offset, b.generation);
    WriteU32Le(dst, offset, b.freeze_generation);
    WriteU32Le(dst, offset, b.global_mode);
    WriteU32Le(dst, offset, b.configuration_revision);
    for (unsigned h = 0u; h < lss::kHeroCount; ++h)
        WriteHostProfileEntry(dst, offset, b.profiles[1][h]);
}

void ReadHostProfileBank(const uint8_t* src, size_t* offset, LssFrozenHostProfileBankV1* b) {
    b->abi_version = ReadU32Le(src, offset);
    b->struct_size = ReadU32Le(src, offset);
    b->generation = ReadU32Le(src, offset);
    b->freeze_generation = ReadU32Le(src, offset);
    b->global_mode = ReadU32Le(src, offset);
    b->configuration_revision = ReadU32Le(src, offset);
    FillAbsentSoloEntries(b);
    for (unsigned h = 0u; h < lss::kHeroCount; ++h)
        ReadHostProfileEntry(src, offset, &b->profiles[1][h]);
}

void WriteHostPaint(uint8_t* dst, size_t* offset, const lss::LocalHostPaint& paint) {
    WriteU32Le(dst, offset, paint.hero_id);
    WriteBytes(dst, offset, paint.chapter_key, sizeof(paint.chapter_key));
}

void ReadHostPaint(const uint8_t* src, size_t* offset, lss::LocalHostPaint* paint) {
    paint->hero_id = ReadU32Le(src, offset);
    std::memcpy(paint->chapter_key, src + *offset, sizeof(paint->chapter_key));
    *offset += sizeof(paint->chapter_key);
}

bool ValidateFrozenHostBankPayload(const LssFrozenHostProfileBankV1& b,
                                   const LssSessionStateV1& s) {
    if (b.abi_version != LSS_FROZEN_HOST_BANK_ABI_V1 || b.struct_size != sizeof(b) ||
        b.generation != s.generation || b.freeze_generation != s.freeze_generation ||
        b.global_mode != LSS_MODE_AI) {
        return false;
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        if (!ValidateHostProfileEntry(
                b.profiles[1][h], LSS_MODE_AI, h,
                b.generation, b.freeze_generation, b.configuration_revision)) {
            return false;
        }
    }
    return true;
}

uint32_t ComputeWireCrc(const uint8_t* packet, size_t payloadLen) {
    uint32_t crc = ComputeCrc32(packet, kHeaderHashBytes, 0u);
    if (payloadLen > 0u) crc = ComputeCrc32(packet + kSyncHeaderBytes, payloadLen, crc);
    return crc;
}

void FinalizePacketHeader(uint8_t* out, uint8_t opcode, uint8_t flags, uint8_t origAiSlot,
                          unsigned partyUidLo, unsigned partyUidHi,
                          unsigned senderUidLo, unsigned senderUidHi,
                          unsigned generation, unsigned freezeGeneration,
                          size_t payloadLen, uint8_t version = kSyncVersion) {
    out[0] = opcode;
    std::memcpy(out + 1u, kMagic, sizeof(kMagic));
    out[5] = version;
    out[6] = flags;
    out[7] = origAiSlot;
    size_t off = 8u;
    WriteU32Le(out, &off, partyUidLo);
    WriteU32Le(out, &off, partyUidHi);
    WriteU32Le(out, &off, senderUidLo);
    WriteU32Le(out, &off, senderUidHi);
    WriteU32Le(out, &off, generation);
    WriteU32Le(out, &off, freezeGeneration);
    WriteU32Le(out, &off, static_cast<uint32_t>(payloadLen));
    const uint32_t crc = ComputeWireCrc(out, payloadLen);
    WriteU32Le(out, &off, crc);
}

void WriteHostLobbySlots(uint8_t* dst, size_t* offset, const HostLobbySlotsSnapshot& slots) {
    for (unsigned s = 0u; s < 2u; ++s) {
        const HostLobbySlotEntry& e = slots.slots[s];
        dst[(*offset)++] = e.kind;
        dst[(*offset)++] = e.level;
        dst[(*offset)++] = e.heroIndex;
        dst[(*offset)++] = e.gearCount;
        dst[(*offset)++] = e.hasCells;
        dst[(*offset)++] = e.customReady;
        for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
            WriteU16Le(dst, offset, i < e.gearCount ? e.gear[i] : 0u);
        for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
            dst[(*offset)++] = (e.hasCells && i < e.gearCount) ? e.cells[i] : 0u;
    }
}

void ReadHostLobbySlots(const uint8_t* src, size_t* offset, HostLobbySlotsSnapshot* slots) {
    slots->valid = true;
    for (unsigned s = 0u; s < 2u; ++s) {
        HostLobbySlotEntry& e = slots->slots[s];
        e.kind = src[(*offset)++];
        e.level = src[(*offset)++];
        e.heroIndex = src[(*offset)++];
        e.gearCount = src[(*offset)++];
        e.hasCells = src[(*offset)++];
        e.customReady = src[(*offset)++];
        for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
            e.gear[i] = ReadU16Le(src, offset);
        for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
            e.cells[i] = src[(*offset)++];
    }
}

bool ValidateCompactPeerSlot(const CompactPeerSlot& slot, uint8_t expectedWorldSlot) {
    if (!LssArmyPainterPaletteValid(slot.palette) || (slot.palette.present && (!slot.occupied || !slot.hasPaint)) ||
        slot.occupied > 1u || slot.hasCells > 1u || slot.hasPaint > 1u ||
        slot.gearCount > LSS_FROZEN_HOST_GEAR_MAX) {
        return false;
    }
    if (!slot.occupied) return slot.worldSlot == 0u || slot.worldSlot == expectedWorldSlot;
    if (slot.worldSlot != expectedWorldSlot) return false;
    if (!IsValidAccountUid(slot.uidLo, slot.uidHi) ||
        slot.heroIndex >= kMaxSyncedHeroCount ||
        slot.level < 1u || slot.level > 20u) {
        return false;
    }
    if (slot.hasCells != 0u) {
        unsigned usedMask = 0u;
        for (unsigned i = 0u; i < slot.gearCount; ++i) {
            if (slot.items[i].cellIndex >= 7u ||
                (usedMask & (1u << slot.items[i].cellIndex)) != 0u) {
                return false;
            }
            usedMask |= (1u << slot.items[i].cellIndex);
        }
    }
    if (slot.hasPaint != 0u &&
        (!BoundedNulString(slot.chapterKey, sizeof(slot.chapterKey)) ||
         !LssFrozenAiPaintKeySafeV1(slot.chapterKey))) {
        return false;
    }
    return true;
}

size_t CompactPeerSlotEncodedLen(const CompactPeerSlot& slot) {
    size_t len = 19u;
    if (slot.occupied) {
        len += static_cast<size_t>(slot.gearCount) * 5u;
        if (slot.hasPaint) len += CompactStringEncodedLen(slot.chapterKey, sizeof(slot.chapterKey));
        if (slot.palette.present) len += CustomPaletteBytes(slot.palette);
    }
    return len;
}

bool WriteCompactPeerSlot(uint8_t* dst, size_t cap, size_t* offset, const CompactPeerSlot& slot) {
    if (*offset + 19u > cap) return false;
    dst[(*offset)++] = slot.occupied;
    dst[(*offset)++] = slot.worldSlot;
    dst[(*offset)++] = slot.heroIndex;
    dst[(*offset)++] = slot.level;
    dst[(*offset)++] = slot.gearCount;
    dst[(*offset)++] = slot.hasCells;
    dst[(*offset)++] = static_cast<uint8_t>(slot.hasPaint | (slot.palette.present << 1));
    WriteU32Le(dst, offset, slot.uidLo);
    WriteU32Le(dst, offset, slot.uidHi);
    WriteU32Le(dst, offset, slot.revision);
    if (!slot.occupied) return true;
    if (*offset + static_cast<size_t>(slot.gearCount) * 5u > cap) return false;
    for (unsigned i = 0u; i < slot.gearCount; ++i) {
        WriteU32Le(dst, offset, slot.items[i].itemId);
        dst[(*offset)++] = slot.hasCells ? slot.items[i].cellIndex : 0u;
    }
    if (slot.hasPaint &&
        !WriteCompactString(dst, cap, offset, slot.chapterKey, sizeof(slot.chapterKey))) {
        return false;
    }
    return !slot.palette.present || WriteCustomPalette(dst, cap, offset, slot.palette);
}

bool WriteFrozenPeerSlot(uint8_t* dst, size_t cap, size_t* offset, const CompactPeerSlot& slot,
                         uint32_t lobbyPaletteUpdate) {
    if (!lobbyPaletteUpdate) return WriteCompactPeerSlot(dst, cap, offset, slot);
    CompactPeerSlot deferred = slot;
    deferred.palette = {};
    return WriteCompactPeerSlot(dst, cap, offset, deferred);
}

bool ReadCompactPeerSlot(const uint8_t* src, size_t size, size_t* offset,
                         uint8_t expectedWorldSlot, CompactPeerSlot* slot) {
    if (*offset + 19u > size) return false;
    std::memset(slot, 0, sizeof(*slot));
    slot->occupied = src[(*offset)++];
    slot->worldSlot = src[(*offset)++];
    slot->heroIndex = src[(*offset)++];
    slot->level = src[(*offset)++];
    slot->gearCount = src[(*offset)++];
    slot->hasCells = src[(*offset)++];
    const uint8_t paintFlags = src[(*offset)++];
    if (paintFlags != 0u && paintFlags != 1u && paintFlags != 3u) return false;
    slot->hasPaint = paintFlags & 1u;
    slot->uidLo = ReadU32Le(src, offset);
    slot->uidHi = ReadU32Le(src, offset);
    slot->revision = ReadU32Le(src, offset);
    if (slot->occupied > 1u || slot->gearCount > LSS_FROZEN_HOST_GEAR_MAX) return false;
    if (slot->occupied) {
        if (*offset + static_cast<size_t>(slot->gearCount) * 5u > size) return false;
        for (unsigned i = 0u; i < slot->gearCount; ++i) {
            slot->items[i].itemId = ReadU32Le(src, offset);
            slot->items[i].cellIndex = src[(*offset)++];
        }
        if (slot->hasPaint &&
            !ReadCompactString(src, size, offset, slot->chapterKey, sizeof(slot->chapterKey))) {
            return false;
        }
    }
    if (paintFlags == 3u && (!slot->occupied || !ReadCustomPalette(src, size, offset, &slot->palette))) return false;
    return ValidateCompactPeerSlot(*slot, expectedWorldSlot);
}

bool GuestLobbySlotValid(const PartyGuestLobbyProfiles& guests, unsigned index, unsigned heroCount) {
    const CompactPeerSlot& slot = guests.slots[index];
    if (!slot.occupied || slot.worldSlot < 2u || slot.worldSlot > 3u || slot.heroIndex >= heroCount ||
        !ValidateCompactPeerSlot(slot, slot.worldSlot)) return false;
    for (unsigned i = 0; i < index; ++i) {
        const auto& other = guests.slots[i];
        if (other.worldSlot == slot.worldSlot || (other.uidLo == slot.uidLo && other.uidHi == slot.uidHi))
            return false;
    }
    return true;
}

bool WriteCompactCustomPaint(uint8_t* dst, size_t cap, size_t* offset, const LssFrozenAiPaintV1& p) {
    if (*offset + 15u > cap) return false;
    dst[(*offset)++] = static_cast<uint8_t>(p.world_slot);
    dst[(*offset)++] = static_cast<uint8_t>(p.kind);
    dst[(*offset)++] = static_cast<uint8_t>(p.has_paint);
    WriteU32Le(dst, offset, p.race);
    WriteU32Le(dst, offset, p.ordinal);
    WriteU32Le(dst, offset, p.definition);
    return WriteCompactString(dst, cap, offset, p.hero, sizeof(p.hero)) &&
        WriteCompactString(dst, cap, offset, p.chapter_key, sizeof(p.chapter_key));
}

bool ReadCompactCustomPaint(const uint8_t* src, size_t size, size_t* offset,
                            const LssSessionStateV1& s, LssFrozenAiPaintV1* p) {
    if (*offset + 15u > size) return false;
    std::memset(p, 0, sizeof(*p));
    p->abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
    p->struct_size = sizeof(*p);
    p->generation = s.generation;
    p->freeze_generation = s.freeze_generation;
    p->world_slot = src[(*offset)++];
    p->kind = src[(*offset)++];
    p->has_paint = src[(*offset)++];
    p->race = ReadU32Le(src, offset);
    p->ordinal = ReadU32Le(src, offset);
    p->definition = ReadU32Le(src, offset);
    return ReadCompactString(src, size, offset, p->hero, sizeof(p->hero)) &&
        ReadCompactString(src, size, offset, p->chapter_key, sizeof(p->chapter_key));
}

bool WriteCompactRandomPaint(uint8_t* dst, size_t cap, size_t* offset,
                             const LssFrozenRandomPaintV1& p) {
    if (*offset + 14u > cap) return false;
    dst[(*offset)++] = static_cast<uint8_t>(p.hero_index);
    dst[(*offset)++] = static_cast<uint8_t>(p.valid);
    WriteU32Le(dst, offset, p.race);
    WriteU32Le(dst, offset, p.ordinal);
    WriteU32Le(dst, offset, p.definition);
    return WriteCompactString(dst, cap, offset, p.chapter_key, sizeof(p.chapter_key));
}

bool ReadCompactRandomPaint(const uint8_t* src, size_t size, size_t* offset,
                            const LssSessionStateV1& s, unsigned worldSlot,
                            LssFrozenRandomPaintV1* p) {
    if (*offset + 14u > size) return false;
    std::memset(p, 0, sizeof(*p));
    p->abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
    p->struct_size = sizeof(*p);
    p->generation = s.generation;
    p->freeze_generation = s.freeze_generation;
    p->world_slot = worldSlot;
    p->hero_index = src[(*offset)++];
    p->valid = src[(*offset)++];
    p->race = ReadU32Le(src, offset);
    p->ordinal = ReadU32Le(src, offset);
    p->definition = ReadU32Le(src, offset);
    return ReadCompactString(src, size, offset, p->chapter_key, sizeof(p->chapter_key));
}

} // namespace

unsigned PeerProfileHeroCountForProduct(uint8_t productId) {
    return productId == lss::version::kProductLssFs
        ? static_cast<unsigned>(kMaxSyncedHeroCount)
        : static_cast<unsigned>(lss::kHeroCount);
}

bool IsValidAccountUid(unsigned lo, unsigned hi) {
    return (lo != 0u || hi != 0u) && !(lo == 0xFFFFFFFFu && hi == 0xFFFFFFFFu);
}

bool HostLobbySlotsValid(const HostLobbySlotsSnapshot& slots) {
    if (!slots.valid) return false;
    for (unsigned s = 0u; s < 2u; ++s) {
        const HostLobbySlotEntry& e = slots.slots[s];
        if (e.kind != LSS_SLOT_EMPTY && e.kind != LSS_SLOT_AI_RANDOM &&
            e.kind != LSS_SLOT_AI_CUSTOM && e.kind != LSS_SLOT_OPEN) {
            return false;
        }
        if (e.level > 20u) return false;
        if (e.heroIndex != 0xFFu && e.heroIndex >= kMaxSyncedHeroCount) return false;
        if (e.gearCount > LSS_FROZEN_HOST_GEAR_MAX || e.hasCells > 1u || e.customReady > 1u) {
            return false;
        }
        if (e.hasCells != 0u) {
            unsigned usedMask = 0u;
            for (unsigned i = 0u; i < e.gearCount; ++i) {
                if (e.cells[i] >= 7u || (usedMask & (1u << e.cells[i])) != 0u) return false;
                usedMask |= (1u << e.cells[i]);
            }
        }
    }
    return true;
}

HostLobbySlotsSnapshot NormalizeHostLobbySlots(const HostLobbySlotsSnapshot& in) {
    HostLobbySlotsSnapshot out = {};
    if (!HostLobbySlotsValid(in)) return out;
    out.valid = true;
    for (unsigned s = 0u; s < 2u; ++s) {
        const HostLobbySlotEntry& src = in.slots[s];
        HostLobbySlotEntry& dst = out.slots[s];
        dst.kind = src.kind;
        dst.level = src.level;
        dst.heroIndex = src.heroIndex;
        dst.gearCount = src.gearCount;
        dst.hasCells = src.hasCells;
        dst.customReady = src.customReady;
        for (unsigned i = 0u; i < dst.gearCount; ++i) {
            dst.gear[i] = src.gear[i];
            dst.cells[i] = dst.hasCells ? src.cells[i] : 0u;
        }
    }
    return out;
}

bool HostLobbySlotsEqual(const HostLobbySlotsSnapshot& a, const HostLobbySlotsSnapshot& b) {
    if (a.valid != b.valid) return false;
    if (!a.valid) return true;
    for (unsigned s = 0u; s < 2u; ++s) {
        const HostLobbySlotEntry& sa = a.slots[s];
        const HostLobbySlotEntry& sb = b.slots[s];
        if (sa.kind != sb.kind || sa.level != sb.level || sa.heroIndex != sb.heroIndex ||
            sa.gearCount != sb.gearCount || sa.hasCells != sb.hasCells ||
            sa.customReady != sb.customReady) {
            return false;
        }
        for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i) {
            if (sa.gear[i] != sb.gear[i] || sa.cells[i] != sb.cells[i]) return false;
        }
    }
    return true;
}

bool ValidateFrozenHostPaintPayload(const lss::LocalHostPaint& paint) {
    return LssArmyPainterPaletteValid(paint.palette) && paint.hero_id < kMaxSyncedHeroCount &&
        BoundedNulString(paint.chapter_key, sizeof(paint.chapter_key)) &&
        LssFrozenAiPaintKeySafeV1(paint.chapter_key);
}

PeerAiProfileSnapshot NormalizePeerAiProfile(const PeerAiProfileSnapshot& in) {
    PeerAiProfileSnapshot out = {};
    if (in.valid) {
        out.valid = true;
        out.revision = in.revision;
        for (unsigned h = 0u; h < kMaxSyncedHeroCount; ++h) {
            const PeerAiProfileEntry& src = in.heroes[h];
            if (!src.valid || src.level < 1u || src.level > 20u ||
                src.gearCount > LSS_FROZEN_HOST_GEAR_MAX) {
                continue;
            }
            PeerAiProfileEntry& dst = out.heroes[h];
            dst.valid = true;
            dst.level = src.level;
            dst.gearCount = src.gearCount;
            dst.hasCells = src.hasCells;
            for (unsigned i = 0u; i < src.gearCount; ++i) {
                dst.gear[i] = src.gear[i];
                dst.cells[i] = src.hasCells ? src.cells[i] : 0u;
            }
        }
    }
    if (in.hasPaint && ValidateFrozenHostPaintPayload(in.paint)) {
        out.hasPaint = true;
        out.paint.hero_id = in.paint.hero_id;
        out.paint.palette = in.paint.palette;
        const size_t keyLen = std::strlen(in.paint.chapter_key);
        const size_t copyLen = keyLen < (sizeof(out.paint.chapter_key) - 1u)
            ? keyLen : (sizeof(out.paint.chapter_key) - 1u);
        if (copyLen > 0u) std::memcpy(out.paint.chapter_key, in.paint.chapter_key, copyLen);
        out.paint.chapter_key[copyLen] = '\0';
    }
    if (in.hasSelectedHero && in.selectedHeroIndex < kMaxSyncedHeroCount) {
        out.hasSelectedHero = true;
        out.selectedHeroIndex = in.selectedHeroIndex;
    }
    return out;
}

bool PeerPaintsEqual(const lss::LocalHostPaint& a, const lss::LocalHostPaint& b) {
    const auto& p = a.palette;
    const auto& q = b.palette;
    return a.hero_id == b.hero_id && std::strncmp(a.chapter_key, b.chapter_key, sizeof(a.chapter_key)) == 0 &&
        p.present == q.present && p.pattern == q.pattern &&
        std::strncmp(p.primary, q.primary, sizeof(p.primary)) == 0 &&
        std::strncmp(p.secondary, q.secondary, sizeof(p.secondary)) == 0 &&
        std::strncmp(p.tint, q.tint, sizeof(p.tint)) == 0 &&
        std::strncmp(p.extra, q.extra, sizeof(p.extra)) == 0 &&
        std::strncmp(p.badge, q.badge, sizeof(p.badge)) == 0;
}

bool PeerAiProfilesEqual(const PeerAiProfileSnapshot& a, const PeerAiProfileSnapshot& b) {
    if (a.valid != b.valid || a.revision != b.revision || a.hasPaint != b.hasPaint ||
        a.hasSelectedHero != b.hasSelectedHero) {
        return false;
    }
    if (a.valid) {
        for (unsigned h = 0u; h < kMaxSyncedHeroCount; ++h) {
            const PeerAiProfileEntry& ea = a.heroes[h];
            const PeerAiProfileEntry& eb = b.heroes[h];
            if (ea.valid != eb.valid || ea.level != eb.level ||
                ea.gearCount != eb.gearCount || ea.hasCells != eb.hasCells) {
                return false;
            }
            for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i) {
                if (ea.gear[i] != eb.gear[i] || ea.cells[i] != eb.cells[i]) return false;
            }
        }
    }
    if (a.hasPaint && !PeerPaintsEqual(a.paint, b.paint)) return false;
    if (a.hasSelectedHero && a.selectedHeroIndex != b.selectedHeroIndex) {
        return false;
    }
    return true;
}

bool ValidatePayloadForHost(const SyncSnapshotPayload& p) {
    if (p.origAiSlot >= 2u || !LssProductSessionSnapshotShapeValidV1(&p.session) ||
        p.session.global_mode != LSS_MODE_AI || p.session.start_kind != LSS_START_LOCAL ||
        p.session.phase != LSS_SESSION_FROZEN || p.session.slots[0].kind != LSS_SLOT_HUMAN) {
        return false;
    }
    if (!CustomPaletteMatchesSlot(p.hasCustomPaint, p.customPaint, p.session)) return false;
    if (p.hasCustomPaint && !ValidateFrozenCustomPaintV1Legacy(p.customPaint, p.session)) return false;
    if (p.hasRandomPaint) {
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h)
            if (!ValidateFrozenRandomPaint(p.randomPaints[h], h, p.session, false)) return false;
    }
    if (p.hasHostBank && !ValidateFrozenHostBankPayload(p.hostBank, p.session)) return false;
    if (p.hasHostPaint && !ValidateFrozenHostPaintPayload(p.hostPaint)) return false;
    if ((!p.hasHostPaint && p.hostPaint.palette.present) || (!p.hasGuestPaint && p.guestPaint.palette.present)) return false;
    if (p.hasGuestBank && !ValidateFrozenHostBankPayload(p.guestBank, p.session)) return false;
    if (p.hasGuestPaint && !ValidateFrozenHostPaintPayload(p.guestPaint)) return false;
    if (p.hasHumanHeroes &&
        (p.hostHeroIndex >= lss::kHeroCount || p.guestHeroIndex >= lss::kHeroCount)) {
        return false;
    }
    return true;
}

bool ValidateSnapshotV3Payload(const SyncSnapshotV3Payload& p) {
    if (p.origAiSlot >= 2u || p.guestCount == 0u || p.guestCount > kMaxSyncedGuests ||
        !LssProductSessionSnapshotShapeValidV1(&p.session) ||
        p.session.global_mode != LSS_MODE_AI || p.session.start_kind != LSS_START_LOCAL ||
        p.session.phase != LSS_SESSION_FROZEN || p.session.slots[0].kind != LSS_SLOT_HUMAN) {
        return false;
    }
    if (!p.hostSlot.occupied || !ValidateCompactPeerSlot(p.hostSlot, 1u)) return false;
    for (unsigned g = 0u; g < kMaxSyncedGuests; ++g) {
        if (!ValidateCompactPeerSlot(p.guestSlots[g], static_cast<uint8_t>(2u + g))) return false;
        if (g < p.guestCount && !p.guestSlots[g].occupied) return false;
        if (g >= p.guestCount && p.guestSlots[g].occupied) return false;
        if (g < p.guestCount &&
            ((p.hostSlot.uidLo == p.guestSlots[g].uidLo && p.hostSlot.uidHi == p.guestSlots[g].uidHi) ||
             (g && p.guestSlots[0].uidLo == p.guestSlots[g].uidLo &&
                   p.guestSlots[0].uidHi == p.guestSlots[g].uidHi))) return false;
    }
    if (p.guestCount == 2u && p.session.slots[1].kind != LSS_SLOT_HUMAN) return false;
    if (p.hasArenaKey && (!p.arenaKey[0] || !SafeAsciiToken(p.arenaKey, sizeof(p.arenaKey)))) {
        return false;
    }
    if (!CustomPaletteMatchesSlot(p.hasCustomPaint, p.customPaint, p.session)) return false;
    if (p.hasCustomPaint && !ValidateFrozenCustomPaint(p.customPaint, p.session)) return false;
    if (p.hasRandomPaint) {
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h)
            if (!ValidateFrozenRandomPaint(p.randomPaints[h], h, p.session, true)) return false;
    }
    return true;
}

lss::GuestModCompatStatus ComparePeerHelloCompat(const HelloPayload& remote,
                                                 unsigned localProductId,
                                                 unsigned expectedProtoVersion) {
    if (remote.productId != localProductId) {
        return lss::GuestModCompatStatus::DifferentMod;
    }
    if (remote.major < lss::version::kMajor) return lss::GuestModCompatStatus::VersionOlder;
    if (remote.major > lss::version::kMajor) return lss::GuestModCompatStatus::VersionNewer;
    if (remote.minor < lss::version::kMinor) return lss::GuestModCompatStatus::VersionOlder;
    if (remote.minor > lss::version::kMinor) return lss::GuestModCompatStatus::VersionNewer;
    if (remote.patch < lss::version::kPatch) return lss::GuestModCompatStatus::VersionOlder;
    if (remote.patch > lss::version::kPatch) return lss::GuestModCompatStatus::VersionNewer;
    if (remote.protoVersion < expectedProtoVersion) return lss::GuestModCompatStatus::VersionOlder;
    if (remote.protoVersion > expectedProtoVersion) return lss::GuestModCompatStatus::VersionNewer;
    return lss::GuestModCompatStatus::Compatible;
}

uint32_t ComputeCrc32(const uint8_t* data, size_t size, uint32_t seed) {
    uint32_t crc = ~seed;
    for (size_t i = 0u; i < size; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0u; bit < 8u; ++bit)
            crc = (crc & 1u) ? ((crc >> 1u) ^ 0xEDB88320u) : (crc >> 1u);
    }
    return ~crc;
}

size_t EncodeHelloPacket(uint8_t opcode, const HelloPayload& payload,
                         uint32_t partyUidLo, uint32_t partyUidHi,
                         uint32_t senderUidLo, uint32_t senderUidHi,
                         uint8_t* out, size_t outCap) {
    if ((opcode != kOpHello && opcode != kOpHelloAck) || !out ||
        outCap < kSyncHeaderBytes + kHelloBodyBytes) {
        return 0u;
    }
    std::memset(out, 0, kSyncHeaderBytes + kHelloBodyBytes);
    size_t off = kSyncHeaderBytes;
    out[off++] = payload.protoVersion;
    out[off++] = payload.productId;
    WriteU16Le(out, &off, payload.major);
    WriteU16Le(out, &off, payload.minor);
    WriteU16Le(out, &off, payload.patch);
    out[off++] = payload.globalMode;
    out[off++] = payload.peerEditing;
    WriteU16Le(out, &off, payload.flags);
    FinalizePacketHeader(out, opcode, 0u, 0u, partyUidLo, partyUidHi, senderUidLo, senderUidHi,
                         0u, 0u, kHelloBodyBytes, payload.protoVersion);
    return kSyncHeaderBytes + kHelloBodyBytes;
}

bool DecodeHelloPacket(const uint8_t* data, size_t size, WirePacketHeader* hdrOut,
                       HelloPayload* out) {
    WirePacketHeader hdr = {};
    if (!out || !DecodePacketHeader(data, size, &hdr)) return false;
    if ((hdr.opcode != kOpHello && hdr.opcode != kOpHelloAck) || hdr.payloadLen < kHelloBodyBytes)
        return false;
    size_t off = kSyncHeaderBytes;
    HelloPayload decoded = {};
    decoded.protoVersion = data[off++];
    decoded.productId = data[off++];
    decoded.major = ReadU16Le(data, &off);
    decoded.minor = ReadU16Le(data, &off);
    decoded.patch = ReadU16Le(data, &off);
    decoded.globalMode = data[off++];
    decoded.peerEditing = data[off++];
    decoded.flags = ReadU16Le(data, &off);
    if (hdrOut) *hdrOut = hdr;
    *out = decoded;
    return true;
}

size_t EncodeHelloWithProfilePacket(uint8_t opcode, const HelloPayload& payload,
                                    const PeerAiProfileSnapshot* profile,
                                    uint32_t partyUidLo, uint32_t partyUidHi,
                                    uint32_t senderUidLo, uint32_t senderUidHi,
                                    uint8_t* out, size_t outCap,
                                    const HostLobbySlotsSnapshot* hostSlots,
                                    const PartyGuestLobbyProfiles* guests, uint32_t updateNumber, uint32_t freezeGeneration,
                                    uint32_t hostInviteLobbyId) {
    if ((opcode != kOpHello && opcode != kOpHelloAck) || !out ||
        (profile && !profile->hasPaint && profile->paint.palette.present)) return 0u;
    const unsigned heroCount = PeerProfileHeroCountForProduct(payload.productId);
    uint8_t wireFlags = 0u;
    size_t payloadBytes = kHelloBodyBytes;
    if (profile && profile->valid) {
        for (unsigned h = 0u; h < heroCount; ++h) {
            const PeerAiProfileEntry& e = profile->heroes[h];
            if (e.valid && (e.level < 1u || e.level > 20u || e.gearCount > LSS_FROZEN_HOST_GEAR_MAX))
                return 0u;
        }
        wireFlags |= static_cast<uint8_t>(kHelloFlagHasProfileBank);
        payloadBytes += SerializedPeerProfileBankBytes(payload.productId);
    }
    if (profile && profile->hasPaint) {
        if (!ValidateFrozenHostPaintPayload(profile->paint)) return 0u;
        wireFlags |= static_cast<uint8_t>(kHelloFlagHasPaint);
        payloadBytes += kSerializedHostPaintBytes;
        if (profile->paint.palette.present) {
            wireFlags |= kHelloFlagHasPalette;
            payloadBytes += CustomPaletteBytes(profile->paint.palette);
        }
    }
    if (hostSlots && hostSlots->valid) {
        if (!HostLobbySlotsValid(*hostSlots)) return 0u;
        wireFlags |= static_cast<uint8_t>(kHelloFlagHasHostSlots);
        payloadBytes += kSerializedHostSlotsBytes;
    }
    if (profile && profile->hasSelectedHero) {
        if (profile->selectedHeroIndex >= heroCount) return 0u;
        wireFlags |= static_cast<uint8_t>(kHelloFlagHasSelectedHero);
        payloadBytes += 1u;
    }
    if (guests) {
        if (opcode != kOpHello || guests->count > kMaxSyncedGuests) return 0u;
        wireFlags |= kHelloFlagHasGuestProfiles;
        ++payloadBytes;
        for (unsigned i = 0; i < guests->count; ++i) {
            if (!GuestLobbySlotValid(*guests, i, heroCount)) return 0u;
            payloadBytes += 1u + CompactPeerSlotEncodedLen(guests->slots[i]);
        }
    }
    if (opcode == kOpHello && hostInviteLobbyId != 0u) {
        wireFlags |= kHelloFlagHasInviteLobbyId;
        payloadBytes += 4u;
    }
    const size_t total = kSyncHeaderBytes + payloadBytes;
    if (total > outCap || total > kMaxWirePacketBytes) return 0u;

    std::memset(out, 0, total);
    size_t off = kSyncHeaderBytes;
    out[off++] = payload.protoVersion;
    out[off++] = payload.productId;
    WriteU16Le(out, &off, payload.major);
    WriteU16Le(out, &off, payload.minor);
    WriteU16Le(out, &off, payload.patch);
    out[off++] = payload.globalMode;
    out[off++] = payload.peerEditing;
    WriteU16Le(out, &off, static_cast<uint16_t>(payload.flags | wireFlags));
    if (wireFlags & kHelloFlagHasProfileBank) {
        WriteU32Le(out, &off, profile->revision);
        for (unsigned h = 0u; h < heroCount; ++h) {
            const PeerAiProfileEntry& e = profile->heroes[h];
            WriteU32Le(out, &off, e.valid ? 1u : 0u);
            WriteU32Le(out, &off, e.valid ? e.level : 0u);
            WriteU32Le(out, &off, e.valid ? e.gearCount : 0u);
            WriteU32Le(out, &off, (e.valid && e.hasCells) ? 1u : 0u);
            for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
                WriteU32Le(out, &off, (e.valid && i < e.gearCount) ? e.gear[i] : 0u);
            for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i)
                WriteU32Le(out, &off, (e.valid && e.hasCells && i < e.gearCount) ? e.cells[i] : 0u);
        }
    }
    if (wireFlags & kHelloFlagHasPaint) WriteHostPaint(out, &off, profile->paint);
    if (wireFlags & kHelloFlagHasHostSlots) WriteHostLobbySlots(out, &off, *hostSlots);
    if (wireFlags & kHelloFlagHasSelectedHero) out[off++] = profile->selectedHeroIndex;
    if ((wireFlags & kHelloFlagHasPalette) && !WriteCustomPalette(out, total, &off, profile->paint.palette)) return 0u;
    if (guests) {
        out[off++] = static_cast<uint8_t>(guests->count);
        for (unsigned i = 0; i < guests->count; ++i) {
            out[off++] = guests->editing[i] ? 1u : 0u;
            if (!WriteCompactPeerSlot(out, total, &off, guests->slots[i])) return 0u;
        }
    }
    if (wireFlags & kHelloFlagHasInviteLobbyId) {
        WriteU32Le(out, &off, hostInviteLobbyId);
    }
    if (off != total) return 0u;
    FinalizePacketHeader(out, opcode, wireFlags, 0u, partyUidLo, partyUidHi,
                         senderUidLo, senderUidHi, updateNumber, freezeGeneration, payloadBytes, payload.protoVersion);
    return total;
}

bool DecodeHelloWithProfilePacket(const uint8_t* data, size_t size, WirePacketHeader* hdrOut,
                                  HelloPayload* out, PeerAiProfileSnapshot* profileOut,
                                  HostLobbySlotsSnapshot* hostSlotsOut, PartyGuestLobbyProfiles* guestsOut,
                                  uint32_t* hostInviteLobbyIdOut) {
    WirePacketHeader hdr = {};
    HelloPayload decoded = {};
    if (!DecodeHelloPacket(data, size, &hdr, &decoded)) return false;
    const unsigned heroCount = PeerProfileHeroCountForProduct(decoded.productId);
    const size_t bankBytes = SerializedPeerProfileBankBytes(decoded.productId);
    PeerAiProfileSnapshot prof = {};
    HostLobbySlotsSnapshot hostSlots = {};
    size_t off = kSyncHeaderBytes + kHelloBodyBytes;
    if (hdr.flags & kHelloFlagHasProfileBank) {
        if (off + bankBytes > size) return false;
        prof.valid = true;
        prof.revision = ReadU32Le(data, &off);
        for (unsigned h = 0u; h < heroCount; ++h) {
            PeerAiProfileEntry& e = prof.heroes[h];
            const uint32_t validRaw = ReadU32Le(data, &off);
            const uint32_t level = ReadU32Le(data, &off);
            const uint32_t gearCount = ReadU32Le(data, &off);
            const uint32_t hasCellsRaw = ReadU32Le(data, &off);
            uint32_t gear[LSS_FROZEN_HOST_GEAR_MAX] = {};
            uint32_t cells[LSS_FROZEN_HOST_GEAR_MAX] = {};
            for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i) gear[i] = ReadU32Le(data, &off);
            for (unsigned i = 0u; i < LSS_FROZEN_HOST_GEAR_MAX; ++i) cells[i] = ReadU32Le(data, &off);
            if (validRaw > 1u || hasCellsRaw > 1u) return false;
            if (validRaw != 0u) {
                if (level < 1u || level > 20u || gearCount > LSS_FROZEN_HOST_GEAR_MAX) return false;
                e.valid = true;
                e.level = level;
                e.gearCount = gearCount;
                e.hasCells = (hasCellsRaw != 0u);
                for (unsigned i = 0u; i < gearCount; ++i) {
                    e.gear[i] = gear[i];
                    e.cells[i] = e.hasCells ? cells[i] : 0u;
                }
            }
        }
    }
    if (hdr.flags & kHelloFlagHasPaint) {
        if (off + kSerializedHostPaintBytes > size) return false;
        prof.hasPaint = true;
        ReadHostPaint(data, &off, &prof.paint);
        if (!ValidateFrozenHostPaintPayload(prof.paint)) return false;
    }
    if (hdr.flags & kHelloFlagHasHostSlots) {
        if (off + kSerializedHostSlotsBytes > size) return false;
        ReadHostLobbySlots(data, &off, &hostSlots);
        if (!HostLobbySlotsValid(hostSlots)) return false;
        hostSlots = NormalizeHostLobbySlots(hostSlots);
    }
    if (hdr.flags & kHelloFlagHasSelectedHero) {
        if (off + 1u > size) return false;
        const uint8_t hero = data[off++];
        if (hero >= heroCount) return false;
        prof.hasSelectedHero = true;
        prof.selectedHeroIndex = hero;
    }
    if ((hdr.flags & kHelloFlagHasPalette) && (!ReadCustomPalette(data, size, &off, &prof.paint.palette) ||
        !ValidateFrozenHostPaintPayload(prof.paint))) return false;
    PartyGuestLobbyProfiles guests = {};
    if (hdr.flags & kHelloFlagHasGuestProfiles) {
        if (off >= size) return false;
        guests.count = data[off++];
        if (guests.count > kMaxSyncedGuests) return false;
        for (unsigned i = 0; i < guests.count; ++i) {
            if (off + 3u > size || data[off] > 1u) return false;
            guests.editing[i] = data[off++] != 0u;
            const uint8_t worldSlot = data[off + 1u];
            if (!ReadCompactPeerSlot(data, size, &off, worldSlot, &guests.slots[i]) ||
                !GuestLobbySlotValid(guests, i, heroCount)) return false;
        }
    }
    uint32_t hostInviteLobbyId = 0u;
    if (hdr.flags & kHelloFlagHasInviteLobbyId) {
        if (hdr.opcode != kOpHello || off + 4u > size) return false;
        hostInviteLobbyId = ReadU32Le(data, &off);
        if (hostInviteLobbyId == 0u) return false;
    }
    if (hdr.flags != 0u && off != size) return false;
    if (hdrOut) *hdrOut = hdr;
    if (out) *out = decoded;
    if (profileOut) *profileOut = prof;
    if (hostSlotsOut) *hostSlotsOut = hostSlots;
    if (guestsOut) *guestsOut = guests;
    if (hostInviteLobbyIdOut) *hostInviteLobbyIdOut = hostInviteLobbyId;
    return true;
}

bool BuildFrozenGuestBankFromLobbyProfile(const LssSessionStateV1& session,
                                          const PeerAiProfileSnapshot& src,
                                          LssFrozenHostProfileBankV1* out) {
    if (!out || !src.valid || !LssProductSessionSnapshotShapeValidV1(&session) ||
        session.phase != LSS_SESSION_FROZEN || session.global_mode != LSS_MODE_AI) {
        return false;
    }
    std::memset(out, 0, sizeof(*out));
    out->abi_version = LSS_FROZEN_HOST_BANK_ABI_V1;
    out->struct_size = sizeof(*out);
    out->generation = session.generation;
    out->freeze_generation = session.freeze_generation;
    out->global_mode = LSS_MODE_AI;
    out->configuration_revision = src.revision;
    FillAbsentSoloEntries(out);
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        const PeerAiProfileEntry& s = src.heroes[h];
        LssFrozenHostProfileEntryV1& dst = out->profiles[1][h];
        dst.profile.abi_version = LSS_FROZEN_HOST_PROFILE_ABI_V1;
        dst.profile.struct_size = sizeof(dst.profile);
        dst.profile.generation = session.generation;
        dst.profile.freeze_generation = session.freeze_generation;
        dst.profile.global_mode = LSS_MODE_AI;
        dst.profile.target = LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1;
        dst.profile.hero_id = h;
        dst.profile.configuration_revision = src.revision;
        if (!s.valid) {
            dst.state = LSS_FROZEN_HOST_ENTRY_ABSENT;
            dst.origin = lss::CONFIG_ORIGIN_ABSENT;
            continue;
        }
        if (s.level < 1u || s.level > 20u || s.gearCount > LSS_FROZEN_HOST_GEAR_MAX) {
            std::memset(out, 0, sizeof(*out));
            return false;
        }
        dst.state = LSS_FROZEN_HOST_ENTRY_VALID;
        dst.origin = lss::CONFIG_ORIGIN_VALID;
        dst.profile.profile_present = 1u;
        dst.profile.level = s.level;
        dst.profile.gear_count = s.gearCount;
        dst.profile.has_cells = s.hasCells ? 1u : 0u;
        for (unsigned i = 0u; i < s.gearCount; ++i) {
            dst.profile.gear[i] = s.gear[i];
            dst.profile.cells[i] = s.hasCells ? s.cells[i] : 0u;
        }
    }
    return true;
}

bool FillCompactPeerSlotFromLobbyProfile(uint8_t worldSlot,
                                         uint32_t uidLo,
                                         uint32_t uidHi,
                                         const PeerAiProfileSnapshot& src,
                                         CompactPeerSlot* out) {
    if (!out || worldSlot < 1u || worldSlot > 3u || !IsValidAccountUid(uidLo, uidHi) ||
        !src.valid || !src.hasSelectedHero || src.selectedHeroIndex >= kMaxSyncedHeroCount) {
        return false;
    }
    const PeerAiProfileEntry& entry = src.heroes[src.selectedHeroIndex];
    if (!entry.valid || entry.level < 1u || entry.level > 20u ||
        entry.gearCount > LSS_FROZEN_HOST_GEAR_MAX) {
        return false;
    }
    std::memset(out, 0, sizeof(*out));
    out->occupied = 1u;
    out->worldSlot = worldSlot;
    out->heroIndex = src.selectedHeroIndex;
    out->level = static_cast<uint8_t>(entry.level);
    out->gearCount = static_cast<uint8_t>(entry.gearCount);
    out->hasCells = entry.hasCells ? 1u : 0u;
    out->uidLo = uidLo;
    out->uidHi = uidHi;
    out->revision = src.revision;
    for (unsigned i = 0u; i < entry.gearCount; ++i) {
        out->items[i].itemId = entry.gear[i];
        out->items[i].cellIndex = static_cast<uint8_t>(entry.hasCells ? entry.cells[i] : 0u);
    }
    if ((!src.hasPaint && src.paint.palette.present) ||
        (src.hasPaint && (!ValidateFrozenHostPaintPayload(src.paint) || src.paint.hero_id != src.selectedHeroIndex)))
        return false;
    if (src.hasPaint) {
        out->hasPaint = 1u;
        out->palette = src.paint.palette;
        const size_t keyLen = std::strlen(src.paint.chapter_key);
        const size_t copyLen = keyLen < (sizeof(out->chapterKey) - 1u)
            ? keyLen : (sizeof(out->chapterKey) - 1u);
        if (copyLen > 0u) std::memcpy(out->chapterKey, src.paint.chapter_key, copyLen);
        out->chapterKey[copyLen] = '\0';
    }
    return ValidateCompactPeerSlot(*out, worldSlot);
}

bool BuildFrozenBankFromCompactSlot(const LssSessionStateV1& session,
                                    const CompactPeerSlot& src,
                                    LssFrozenHostProfileBankV1* out) {
    if (!out || !src.occupied || src.worldSlot < 1u || src.worldSlot > 3u ||
        src.heroIndex >= lss::kHeroCount ||
        !ValidateCompactPeerSlot(src, src.worldSlot) ||
        !LssProductSessionSnapshotShapeValidV1(&session) ||
        session.phase != LSS_SESSION_FROZEN || session.global_mode != LSS_MODE_AI) {
        return false;
    }
    std::memset(out, 0, sizeof(*out));
    out->abi_version = LSS_FROZEN_HOST_BANK_ABI_V1;
    out->struct_size = sizeof(*out);
    out->generation = session.generation;
    out->freeze_generation = session.freeze_generation;
    out->global_mode = LSS_MODE_AI;
    out->configuration_revision = src.revision;
    FillAbsentSoloEntries(out);
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        LssFrozenHostProfileEntryV1& dst = out->profiles[1][h];
        dst.profile.abi_version = LSS_FROZEN_HOST_PROFILE_ABI_V1;
        dst.profile.struct_size = sizeof(dst.profile);
        dst.profile.generation = session.generation;
        dst.profile.freeze_generation = session.freeze_generation;
        dst.profile.global_mode = LSS_MODE_AI;
        dst.profile.target = LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1;
        dst.profile.hero_id = h;
        dst.profile.configuration_revision = src.revision;
        if (h != src.heroIndex) {
            dst.state = LSS_FROZEN_HOST_ENTRY_ABSENT;
            dst.origin = lss::CONFIG_ORIGIN_ABSENT;
            continue;
        }
        dst.state = LSS_FROZEN_HOST_ENTRY_VALID;
        dst.origin = lss::CONFIG_ORIGIN_VALID;
        dst.profile.profile_present = 1u;
        dst.profile.level = src.level;
        dst.profile.gear_count = src.gearCount;
        dst.profile.has_cells = src.hasCells ? 1u : 0u;
        for (unsigned i = 0u; i < src.gearCount; ++i) {
            dst.profile.gear[i] = src.items[i].itemId;
            dst.profile.cells[i] = src.hasCells ? src.items[i].cellIndex : 0u;
        }
    }
    return true;
}

size_t EncodeSnapshotPacket(const SyncSnapshotPayload& payload,
                            unsigned partyUidLo, unsigned partyUidHi,
                            unsigned senderUidLo, unsigned senderUidHi,
                            uint8_t* out, size_t capacity) {
    if (!out || capacity < kSyncHeaderBytes || !ValidatePayloadForHost(payload)) return 0u;
    uint8_t flags = 0u;
    size_t payloadBytes = kSerializedSessionBytes;
    if (payload.customPaint.palette.present) {
        flags |= kFlagHasCustomPalette;
        payloadBytes += CustomPaletteBytes(payload.customPaint.palette);
    }
    if (payload.hasCustomPaint) {
        flags |= kFlagHasCustomPaint;
        payloadBytes += kSerializedAiPaintBytes;
    }
    if (payload.hasRandomPaint) {
        flags |= kFlagHasRandomPaint;
        payloadBytes += LSS_FROZEN_RANDOM_HERO_COUNT * kSerializedRandomPaintBytes;
    }
    if (payload.hasHostBank) {
        flags |= kFlagHasHostBank;
        payloadBytes += kSerializedHostBankBytes;
    }
    if (payload.hasHostPaint) {
        flags |= kFlagHasHostPaint;
        payloadBytes += kSerializedHostPaintBytes;
    }
    if (payload.hasGuestBank) {
        flags |= kFlagHasGuestBank;
        payloadBytes += kSerializedHostBankBytes;
    }
    if (payload.hasGuestPaint) {
        flags |= kFlagHasGuestPaint;
        payloadBytes += kSerializedHostPaintBytes;
    }
    if (payload.hasHumanHeroes) {
        flags |= kFlagHasHumanHeroes;
        payloadBytes += 2u;
    }
    const uint8_t humanPalettes = (payload.hostPaint.palette.present ? 1u : 0u) |
                                  (payload.guestPaint.palette.present ? 2u : 0u);
    if (humanPalettes) {
        ++payloadBytes;
        if (humanPalettes & 1u) payloadBytes += CustomPaletteBytes(payload.hostPaint.palette);
        if (humanPalettes & 2u) payloadBytes += CustomPaletteBytes(payload.guestPaint.palette);
    }
    const size_t total = kSyncHeaderBytes + payloadBytes;
    if (total > kMaxWirePacketBytes || total > capacity) return 0u;

    size_t off = kSyncHeaderBytes;
    WriteSession(out, &off, payload.session);
    if (payload.hasCustomPaint) WriteAiPaint(out, &off, payload.customPaint);
    if (payload.hasRandomPaint) {
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h)
            WriteRandomPaint(out, &off, payload.randomPaints[h]);
    }
    if (payload.hasHostBank) WriteHostProfileBank(out, &off, payload.hostBank);
    if (payload.hasHostPaint) WriteHostPaint(out, &off, payload.hostPaint);
    if (payload.hasGuestBank) WriteHostProfileBank(out, &off, payload.guestBank);
    if (payload.hasGuestPaint) WriteHostPaint(out, &off, payload.guestPaint);
    if (payload.hasHumanHeroes) {
        out[off++] = payload.hostHeroIndex;
        out[off++] = payload.guestHeroIndex;
    }
    if ((flags & kFlagHasCustomPalette) &&
        !WriteCustomPalette(out, total, &off, payload.customPaint.palette)) return 0u;
    if (humanPalettes) {
        out[off++] = humanPalettes;
        if ((humanPalettes & 1u) && !WriteCustomPalette(out, total, &off, payload.hostPaint.palette)) return 0u;
        if ((humanPalettes & 2u) && !WriteCustomPalette(out, total, &off, payload.guestPaint.palette)) return 0u;
    }
    if (off != total) return 0u;
    FinalizePacketHeader(out, kOpSyncSnapshot, flags, static_cast<uint8_t>(payload.origAiSlot),
                         partyUidLo, partyUidHi, senderUidLo, senderUidHi,
                         payload.session.generation, payload.session.freeze_generation,
                         payloadBytes, kSyncVersion);
    return total;
}

size_t EncodeSnapshotV3Packet(const SyncSnapshotV3Payload& payload,
                              unsigned partyUidLo, unsigned partyUidHi,
                              unsigned senderUidLo, unsigned senderUidHi,
                              uint8_t* out, size_t capacity, uint32_t lobbyPaletteUpdate) {
    if (!out || capacity < kSyncHeaderBytes || !ValidateSnapshotV3Payload(payload)) return 0u;
    const size_t maxAllowed = capacity < kMaxCompactPacketBytes ? capacity : kMaxCompactPacketBytes;
    size_t off = kSyncHeaderBytes;
    if (off + kSerializedSessionBytes + 1u > maxAllowed) {
        return 0u;
    }
    WriteSession(out, &off, payload.session);
    out[off++] = payload.guestCount;
    if (!WriteFrozenPeerSlot(out, maxAllowed, &off, payload.hostSlot, lobbyPaletteUpdate)) return 0u;
    for (unsigned g = 0u; g < payload.guestCount; ++g) {
        if (!WriteFrozenPeerSlot(out, maxAllowed, &off, payload.guestSlots[g], lobbyPaletteUpdate)) return 0u;
    }
    uint8_t flags = 0u;
    if (payload.hasArenaKey) {
        flags |= kV3FlagHasArenaKey;
        if (!WriteCompactString(out, maxAllowed, &off, payload.arenaKey, sizeof(payload.arenaKey))) {
            return 0u;
        }
    }
    if (payload.hasCustomPaint) {
        flags |= kV3FlagHasCustomAiPaint;
        if (!WriteCompactCustomPaint(out, maxAllowed, &off, payload.customPaint)) return 0u;
    }
    if (payload.hasRandomPaint) {
        flags |= kV3FlagHasRandomAiPaint;
        if (off + 1u > maxAllowed) return 0u;
        out[off++] = static_cast<uint8_t>(payload.randomPaints[0].world_slot);
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
            if (!WriteCompactRandomPaint(out, maxAllowed, &off, payload.randomPaints[h])) return 0u;
        }
    }
    if (payload.customPaint.palette.present) {
        flags |= kV3FlagHasCustomPalette;
        if (!WriteCustomPalette(out, maxAllowed, &off, payload.customPaint.palette)) return 0u;
    }
    if (lobbyPaletteUpdate) {
        if (off + 4u > maxAllowed) return 0u;
        flags |= kV3FlagLobbyHumanPalettes;
        WriteU32Le(out, &off, lobbyPaletteUpdate);
    }
    if (off > maxAllowed) return 0u;
    const size_t payloadBytes = off - kSyncHeaderBytes;
    FinalizePacketHeader(out, kOpSyncSnapshot, flags, payload.origAiSlot,
                         partyUidLo, partyUidHi, senderUidLo, senderUidHi,
                         payload.session.generation, payload.session.freeze_generation,
                         payloadBytes, kSyncVersionV3);
    return off;
}

size_t EncodeControlPacket(uint8_t opcode, unsigned origAiSlot,
                           unsigned partyUidLo, unsigned partyUidHi,
                           unsigned senderUidLo, unsigned senderUidHi,
                           unsigned generation, unsigned freezeGeneration,
                           uint8_t* out, size_t capacity) {
    if (!out || capacity < kSyncHeaderBytes || origAiSlot >= 2u ||
        (opcode != kOpSyncAck && opcode != kOpSyncCancel)) {
        return 0u;
    }
    FinalizePacketHeader(out, opcode, 0u, static_cast<uint8_t>(origAiSlot),
                         partyUidLo, partyUidHi, senderUidLo, senderUidHi,
                         generation, freezeGeneration, 0u, kSyncVersion);
    return kSyncHeaderBytes;
}

bool DecodePacketHeader(const uint8_t* data, size_t size, WirePacketHeader* out) {
    if (!data || !out || size < kSyncHeaderBytes || size > kMaxWirePacketBytes) return false;
    const uint8_t opcode = data[0];
    const bool isHello = (opcode == kOpHello || opcode == kOpHelloAck);
    if (!isHello && opcode != kOpSyncSnapshot && opcode != kOpSyncAck && opcode != kOpSyncCancel)
        return false;
    if (std::memcmp(data + 1u, kMagic, sizeof(kMagic)) != 0) return false;
    const uint8_t ver = data[5];
    if (data[7] >= 2u) return false;
    if (opcode == kOpSyncAck || opcode == kOpSyncCancel) {
        if (ver != kSyncVersion) return false;
    } else if (opcode == kOpSyncSnapshot) {
        if (ver != kSyncVersion && ver != kSyncVersionV3) return false;
    }
    WirePacketHeader hdr = {};
    hdr.opcode = opcode;
    hdr.version = ver;
    hdr.flags = data[6];
    hdr.origAiSlot = data[7];
    size_t off = 8u;
    hdr.partyUidLo = ReadU32Le(data, &off);
    hdr.partyUidHi = ReadU32Le(data, &off);
    hdr.senderUidLo = ReadU32Le(data, &off);
    hdr.senderUidHi = ReadU32Le(data, &off);
    hdr.generation = ReadU32Le(data, &off);
    hdr.freezeGeneration = ReadU32Le(data, &off);
    hdr.payloadLen = ReadU32Le(data, &off);
    hdr.crc32 = ReadU32Le(data, &off);
    if (hdr.payloadLen != size - kSyncHeaderBytes) return false;
    if (isHello) {
        if (hdr.payloadLen < kHelloBodyBytes) return false;
        const uint8_t kHelloFlagsMask = static_cast<uint8_t>(
            kHelloFlagHasProfileBank | kHelloFlagHasPaint | kHelloFlagHasHostSlots |
            kHelloFlagHasSelectedHero | kHelloFlagHasPalette | kHelloFlagHasGuestProfiles |
            kHelloFlagHasInviteLobbyId);
        if ((hdr.flags & ~kHelloFlagsMask) != 0u) return false;
        if (((hdr.flags & kHelloFlagHasPalette) && !(hdr.flags & kHelloFlagHasPaint)) ||
            (((hdr.flags & kHelloFlagHasGuestProfiles) ||
              (hdr.flags & kHelloFlagHasInviteLobbyId)) && opcode != kOpHello)) return false;
        size_t expectedHelloLen = kHelloBodyBytes;
        if (hdr.flags & kHelloFlagHasProfileBank) {
            expectedHelloLen += SerializedPeerProfileBankBytes(data[kSyncHeaderBytes + 1u]);
        }
        if (hdr.flags & kHelloFlagHasPaint) expectedHelloLen += kSerializedHostPaintBytes;
        if (hdr.flags & kHelloFlagHasHostSlots) expectedHelloLen += kSerializedHostSlotsBytes;
        if (hdr.flags & kHelloFlagHasSelectedHero) expectedHelloLen += 1u;
        if (hdr.flags & kHelloFlagHasInviteLobbyId) expectedHelloLen += 4u;
        const bool variableLength = !hdr.flags || (hdr.flags & (kHelloFlagHasPalette | kHelloFlagHasGuestProfiles));
        if (variableLength ? hdr.payloadLen < expectedHelloLen : hdr.payloadLen != expectedHelloLen) {
            return false;
        }
    }
    if ((opcode == kOpSyncAck || opcode == kOpSyncCancel) &&
        (hdr.payloadLen != 0u || hdr.flags != 0u)) {
        return false;
    }
    if (opcode == kOpSyncSnapshot && hdr.version == kSyncVersion &&
        (hdr.flags & kFlagHasCustomPalette) && !(hdr.flags & kFlagHasCustomPaint)) {
        return false;
    }
    if (opcode == kOpSyncSnapshot && hdr.version == kSyncVersionV3 &&
        (size > kMaxCompactPacketBytes ||
         (hdr.flags & ~(kV3FlagHasCustomAiPaint | kV3FlagHasRandomAiPaint |
                        kV3FlagHasArenaKey | kV3FlagHasCustomPalette | kV3FlagLobbyHumanPalettes)) != 0u ||
         ((hdr.flags & kV3FlagHasCustomPalette) && !(hdr.flags & kV3FlagHasCustomAiPaint)))) {
        return false;
    }
    if (ComputeWireCrc(data, hdr.payloadLen) != hdr.crc32) return false;
    *out = hdr;
    return true;
}

bool DecodeSnapshotPacket(const uint8_t* data, size_t size,
                          WirePacketHeader* headerOut, SyncSnapshotPayload* payloadOut) {
    WirePacketHeader hdr = {};
    if (!payloadOut || !DecodePacketHeader(data, size, &hdr) ||
        hdr.opcode != kOpSyncSnapshot || hdr.version != kSyncVersion) {
        return false;
    }
    size_t expectedLen = kSerializedSessionBytes;
    if (hdr.flags & kFlagHasCustomPaint) expectedLen += kSerializedAiPaintBytes;
    if (hdr.flags & kFlagHasRandomPaint) {
        expectedLen += LSS_FROZEN_RANDOM_HERO_COUNT * kSerializedRandomPaintBytes;
    }
    if (hdr.flags & kFlagHasHostBank) expectedLen += kSerializedHostBankBytes;
    if (hdr.flags & kFlagHasHostPaint) expectedLen += kSerializedHostPaintBytes;
    if (hdr.flags & kFlagHasGuestBank) expectedLen += kSerializedHostBankBytes;
    if (hdr.flags & kFlagHasGuestPaint) expectedLen += kSerializedHostPaintBytes;
    if (hdr.flags & kFlagHasHumanHeroes) expectedLen += 2u;
    if (hdr.payloadLen < expectedLen) return false;

    SyncSnapshotPayload p = {};
    p.origAiSlot = hdr.origAiSlot;
    size_t off = kSyncHeaderBytes;
    ReadSession(data, &off, &p.session);
    if (p.session.generation != hdr.generation ||
        p.session.freeze_generation != hdr.freezeGeneration) {
        return false;
    }
    if (hdr.flags & kFlagHasCustomPaint) {
        p.hasCustomPaint = true;
        if (!ReadAiPaint(data, &off, &p.customPaint)) return false;
    }
    if (hdr.flags & kFlagHasRandomPaint) {
        p.hasRandomPaint = true;
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h)
            ReadRandomPaint(data, &off, &p.randomPaints[h]);
    }
    if (hdr.flags & kFlagHasHostBank) {
        p.hasHostBank = true;
        ReadHostProfileBank(data, &off, &p.hostBank);
    }
    if (hdr.flags & kFlagHasHostPaint) {
        p.hasHostPaint = true;
        ReadHostPaint(data, &off, &p.hostPaint);
    }
    if (hdr.flags & kFlagHasGuestBank) {
        p.hasGuestBank = true;
        ReadHostProfileBank(data, &off, &p.guestBank);
    }
    if (hdr.flags & kFlagHasGuestPaint) {
        p.hasGuestPaint = true;
        ReadHostPaint(data, &off, &p.guestPaint);
    }
    if (hdr.flags & kFlagHasHumanHeroes) {
        p.hasHumanHeroes = true;
        p.hostHeroIndex = data[off++];
        p.guestHeroIndex = data[off++];
    }
    if ((hdr.flags & kFlagHasCustomPalette) &&
        !ReadCustomPalette(data, size, &off, &p.customPaint.palette)) return false;
    if (off < size) {
        const uint8_t humanPalettes = data[off++];
        if (!humanPalettes || humanPalettes > 3u) return false;
        if ((humanPalettes & 1u) && (!p.hasHostPaint ||
            !ReadCustomPalette(data, size, &off, &p.hostPaint.palette))) return false;
        if ((humanPalettes & 2u) && (!p.hasGuestPaint ||
            !ReadCustomPalette(data, size, &off, &p.guestPaint.palette))) return false;
    }
    if (off != size || !ValidatePayloadForHost(p)) return false;
    if (headerOut) *headerOut = hdr;
    *payloadOut = p;
    return true;
}

bool DecodeSnapshotV3Packet(const uint8_t* data, size_t size,
                            WirePacketHeader* headerOut, SyncSnapshotV3Payload* payloadOut, uint32_t* lobbyPaletteUpdate) {
    WirePacketHeader hdr = {};
    if (!payloadOut || size > kMaxCompactPacketBytes || !DecodePacketHeader(data, size, &hdr) ||
        hdr.opcode != kOpSyncSnapshot || hdr.version != kSyncVersionV3) {
        return false;
    }
    SyncSnapshotV3Payload p = {};
    p.origAiSlot = hdr.origAiSlot;
    size_t off = kSyncHeaderBytes;
    if (off + kSerializedSessionBytes + 1u > size) return false;
    ReadSession(data, &off, &p.session);
    if (p.session.generation != hdr.generation ||
        p.session.freeze_generation != hdr.freezeGeneration) {
        return false;
    }
    p.guestCount = data[off++];
    if (p.guestCount == 0u || p.guestCount > kMaxSyncedGuests) return false;
    if (!ReadCompactPeerSlot(data, size, &off, 1u, &p.hostSlot)) return false;
    for (unsigned g = 0u; g < p.guestCount; ++g) {
        if (!ReadCompactPeerSlot(data, size, &off, static_cast<uint8_t>(2u + g), &p.guestSlots[g])) {
            return false;
        }
    }
    if (hdr.flags & kV3FlagHasArenaKey) {
        p.hasArenaKey = true;
        if (!ReadCompactString(data, size, &off, p.arenaKey, sizeof(p.arenaKey))) return false;
    }
    if (hdr.flags & kV3FlagHasCustomAiPaint) {
        p.hasCustomPaint = true;
        if (!ReadCompactCustomPaint(data, size, &off, p.session, &p.customPaint)) return false;
    }
    if (hdr.flags & kV3FlagHasRandomAiPaint) {
        p.hasRandomPaint = true;
        if (off + 1u > size) return false;
        const unsigned worldSlot = data[off++];
        for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
            if (!ReadCompactRandomPaint(data, size, &off, p.session, worldSlot,
                                        &p.randomPaints[h])) {
                return false;
            }
        }
    }
    if ((hdr.flags & kV3FlagHasCustomPalette) &&
        !ReadCustomPalette(data, size, &off, &p.customPaint.palette)) return false;
    uint32_t update = 0;
    if (hdr.flags & kV3FlagLobbyHumanPalettes) {
        if (!lobbyPaletteUpdate || off + 4u > size || p.hostSlot.palette.present) return false;
        for (unsigned i = 0; i < p.guestCount; ++i)
            if (p.guestSlots[i].palette.present) return false;
        update = ReadU32Le(data, &off);
        if (!update) return false;
    }
    if (off != size || !ValidateSnapshotV3Payload(p)) return false;
    if (lobbyPaletteUpdate) *lobbyPaletteUpdate = update;
    if (headerOut) *headerOut = hdr;
    *payloadOut = p;
    return true;
}

} // namespace lss::open_sync
