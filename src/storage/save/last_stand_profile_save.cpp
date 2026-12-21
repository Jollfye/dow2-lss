#include "last_stand_profile_save.h"

#include "../../core/model/heroes/blueprint_identity.h"
#include <array>
#include <cstdint>
#include <cstring>

namespace lss {
namespace {

constexpr std::size_t kWordBytes = 4u;
constexpr std::size_t kProfileVersion = 2u;
constexpr std::size_t kProgressionBytes = 2u * kWordBytes;
constexpr std::size_t kCommonFieldBytes = 16u;
constexpr std::size_t kWargearCells = 7u;
constexpr std::size_t kWargearFlagsBytes = 2u;
constexpr std::size_t kEnvelopeBytes = 3u * kWordBytes;
constexpr std::size_t kProfileHeaderBytes = 2u * kWordBytes;
constexpr std::size_t kMinimumHeroRecordBytes = 2u * kWordBytes + 1u + kProgressionBytes +
    kWargearCells * (2u * kWordBytes + kWargearFlagsBytes);
constexpr std::size_t kMaximumHeroes = kLastStandSaveSizeLimit / kMinimumHeroRecordBytes;

std::uint32_t DecodeWord(const char* bytes) {
    const auto* data = reinterpret_cast<const unsigned char*>(bytes);
    return std::uint32_t(data[0]) | (std::uint32_t(data[1]) << 8u) |
        (std::uint32_t(data[2]) << 16u) | (std::uint32_t(data[3]) << 24u);
}

void EncodeWord(char* bytes, std::uint32_t value) {
    auto* data = reinterpret_cast<unsigned char*>(bytes);
    for (std::size_t i = 0; i < kWordBytes; ++i)
        data[i] = static_cast<unsigned char>(value >> (i * 8u));
}

std::uint32_t SaveChecksum(std::string_view bytes) {
    constexpr std::uint32_t polynomial = 0xEDB88320u;
    std::uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char value : bytes) {
        crc ^= value;
        for (unsigned bit = 0; bit < 8u; ++bit)
            crc = (crc & 1u) ? (crc >> 1u) ^ polynomial : crc >> 1u;
    }
    return crc ^ 0xFFFFFFFFu;
}

class PayloadReader {
public:
    explicit PayloadReader(std::string_view bytes) : bytes_(bytes) {}

    bool Word(std::uint32_t& word) {
        if (bytes_.size() < kWordBytes) return false;
        word = DecodeWord(bytes_.data());
        bytes_.remove_prefix(kWordBytes);
        return true;
    }

    bool Take(std::size_t size, std::string_view* result = nullptr) {
        if (size > bytes_.size()) return false;
        if (result) *result = bytes_.substr(0u, size);
        bytes_.remove_prefix(size);
        return true;
    }

    std::string_view Remaining() const { return bytes_; }

private:
    std::string_view bytes_;
};

struct HeroSaveRecord {
    std::string_view blueprint;
    std::string_view bytes;
};

struct ProfileSave {
    std::array<HeroSaveRecord, kMaximumHeroes> heroes;
    std::size_t heroCount = 0u;
    std::string_view commonFields;
};

const HeroSaveRecord* FindHero(const ProfileSave& save, std::string_view blueprint) {
    for (std::size_t index = 0; index < save.heroCount; ++index)
        if (SameBlueprint(save.heroes[index].blueprint, blueprint)) return &save.heroes[index];
    return nullptr;
}

bool ReadHero(PayloadReader& reader, HeroSaveRecord& hero) {
    const auto record = reader.Remaining();
    std::uint32_t size = 0u, version = 0u;
    if (!reader.Word(size) || !size || !reader.Take(size, &hero.blueprint) ||
        hero.blueprint.find('\0') != std::string_view::npos ||
        !reader.Word(version) || version != kProfileVersion || !reader.Take(kProgressionBytes))
        return false;

    for (std::size_t cell = 0; cell < kWargearCells; ++cell)
        if (!reader.Word(version) || version != kProfileVersion || !reader.Word(size) ||
            !reader.Take(size) || !reader.Take(kWargearFlagsBytes)) return false;

    hero.bytes = record.substr(0u, record.size() - reader.Remaining().size());
    return true;
}

bool ReadSave(std::string_view bytes, ProfileSave& save) {
    if (bytes.size() < kEnvelopeBytes + kProfileHeaderBytes + kCommonFieldBytes ||
        bytes.size() > kLastStandSaveSizeLimit) return false;
    const std::size_t payloadSize = bytes.size() - kEnvelopeBytes;
    if (DecodeWord(bytes.data()) != payloadSize) return false;
    const auto payload = bytes.substr(kWordBytes, payloadSize);
    const char* trailer = bytes.data() + kWordBytes + payloadSize;
    if (DecodeWord(trailer) != kWordBytes || DecodeWord(trailer + kWordBytes) != SaveChecksum(payload))
        return false;

    PayloadReader reader(payload);
    std::uint32_t version = 0u, count = 0u;
    if (!reader.Word(version) || version != kProfileVersion || !reader.Word(count) ||
        !count || count > save.heroes.size() || count > reader.Remaining().size() / kMinimumHeroRecordBytes)
        return false;
    for (std::uint32_t index = 0; index < count; ++index) {
        HeroSaveRecord hero;
        if (!ReadHero(reader, hero) || FindHero(save, hero.blueprint)) return false;
        save.heroes[save.heroCount++] = hero;
    }
    return reader.Take(kCommonFieldBytes, &save.commonFields) && reader.Remaining().empty();
}

bool HasOnlyAvailableHeroes(const ProfileSave& save, const std::string_view* roster, std::size_t count) {
    for (std::size_t index = 0; index < save.heroCount; ++index) {
        std::size_t hero = 0u;
        while (hero < count && !SameBlueprint(save.heroes[index].blueprint, roster[hero])) ++hero;
        if (hero == count) return false;
    }
    return true;
}

} // namespace

bool LastStandSaveValid(std::string_view bytes) {
    ProfileSave save;
    return ReadSave(bytes, save);
}

LastStandSaveRoster ClassifyLastStandSave(std::string_view bytes, const std::string_view* roster,
                                         std::size_t heroCount) {
    ProfileSave save;
    if (!roster || !heroCount || !ReadSave(bytes, save)) return LastStandSaveRoster::Invalid;
    return HasOnlyAvailableHeroes(save, roster, heroCount)
        ? LastStandSaveRoster::Available : LastStandSaveRoster::MissingHeroes;
}

LastStandSaveMergeResult MergeLastStandSave(std::string_view original, std::string_view update,
                                           const std::string_view* roster, std::size_t heroCount,
                                           char* result, std::size_t capacity) {
    using Status = LastStandSaveMergeStatus;
    ProfileSave complete, active;
    if (!ReadSave(original, complete)) return {Status::InvalidOriginal};
    if (!ReadSave(update, active)) return {Status::InvalidUpdate};
    if (!roster || heroCount != active.heroCount || !HasOnlyAvailableHeroes(active, roster, heroCount))
        return {Status::RosterMismatch};

    std::array<std::string_view, kMaximumHeroes> records;
    std::size_t count = 0u, retainedHeroes = 0u;
    std::size_t payloadSize = kProfileHeaderBytes + kCommonFieldBytes;
    const auto append = [&](std::string_view bytes) -> bool {
        if (count == records.size() || bytes.size() > kLastStandSaveSizeLimit - kEnvelopeBytes - payloadSize)
            return false;
        records[count++] = bytes;
        payloadSize += bytes.size();
        return true;
    };

    for (std::size_t index = 0; index < complete.heroCount; ++index) {
        const auto& prior = complete.heroes[index];
        const auto* fresh = FindHero(active, prior.blueprint);
        if (!append(fresh ? fresh->bytes : prior.bytes)) return {Status::InsufficientCapacity};
        if (!fresh) ++retainedHeroes;
    }
    for (std::size_t index = 0; index < active.heroCount; ++index) {
        const auto& fresh = active.heroes[index];
        if (!FindHero(complete, fresh.blueprint) && !append(fresh.bytes))
            return {Status::InsufficientCapacity};
    }

    const std::size_t totalBytes = payloadSize + kEnvelopeBytes;
    if (!result || capacity < totalBytes) return {Status::InsufficientCapacity};
    if (!retainedHeroes) {
        std::memcpy(result, update.data(), update.size());
        return {Status::Ready, update.size(), 0u};
    }

    EncodeWord(result, static_cast<std::uint32_t>(payloadSize));
    char* const payload = result + kWordBytes;
    EncodeWord(payload, kProfileVersion);
    EncodeWord(payload + kWordBytes, static_cast<std::uint32_t>(count));
    char* current = payload + kProfileHeaderBytes;
    for (std::size_t index = 0; index < count; ++index) {
        std::memcpy(current, records[index].data(), records[index].size());
        current += records[index].size();
    }
    std::memcpy(current, active.commonFields.data(), active.commonFields.size());
    char* const trailer = payload + payloadSize;
    EncodeWord(trailer, kWordBytes);
    EncodeWord(trailer + kWordBytes, SaveChecksum(std::string_view(payload, payloadSize)));
    return {Status::Ready, totalBytes, retainedHeroes};
}

LastStandSaveWriteResult WriteLastStandSave(std::string_view baseline, std::string_view update,
                                           const std::string_view* roster, std::size_t heroCount,
                                           const LastStandSaveStorage& storage,
                                           LastStandSaveWriteBuffer& buffer) {
    using Status = LastStandSaveWriteStatus;
    if (!storage.read || !storage.write) return {Status::WriteRejected};
    const auto merge = MergeLastStandSave(baseline, update, roster, heroCount,
                                         buffer.merged.data(), buffer.merged.size());
    if (merge.status != LastStandSaveMergeStatus::Ready) return {Status::InvalidProfile};

    const auto matchesStorage = [&](std::string_view expected) {
        const auto size = storage.read(storage.context, buffer.readback.data(), buffer.readback.size());
        return size == expected.size() &&
            std::memcmp(buffer.readback.data(), expected.data(), size) == 0;
    };
    if (!matchesStorage(baseline)) return {Status::SourceChanged};
    const std::string_view merged(buffer.merged.data(), merge.bytes);
    if (!storage.write(storage.context, merged)) return {Status::WriteRejected};
    if (!matchesStorage(merged)) return {Status::Unconfirmed};
    return {Status::Stored, merge.bytes, merge.retainedHeroes};
}

} // namespace lss
