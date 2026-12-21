#ifndef LSS_LAST_STAND_PROFILE_SAVE_H
#define LSS_LAST_STAND_PROFILE_SAVE_H

#include <array>
#include <cstddef>
#include <string_view>

namespace lss {

inline constexpr std::size_t kLastStandSaveSizeLimit = 64u * 1024u;

enum class LastStandSaveMergeStatus {
    Ready,
    InvalidOriginal,
    InvalidUpdate,
    RosterMismatch,
    InsufficientCapacity
};

struct LastStandSaveMergeResult {
    LastStandSaveMergeStatus status;
    std::size_t bytes = 0u;
    std::size_t retainedHeroes = 0u;
};

bool LastStandSaveValid(std::string_view bytes);

enum class LastStandSaveRoster {
    Invalid,
    Available,
    MissingHeroes
};

LastStandSaveRoster ClassifyLastStandSave(std::string_view bytes, const std::string_view* roster,
                                         std::size_t heroCount);

// The active roster comes from the native profile. The update must cover that
// roster exactly. Retain unavailable hero records from the complete save in
// their original order, with the recognized records and common fields from
// the update. The result buffer is separate from both inputs.
LastStandSaveMergeResult MergeLastStandSave(std::string_view original, std::string_view update,
                                           const std::string_view* roster, std::size_t heroCount,
                                           char* result, std::size_t capacity);

struct LastStandSaveStorage {
    void* context;
    std::size_t (*read)(void* context, char* bytes, std::size_t capacity);
    bool (*write)(void* context, std::string_view bytes);
};

struct LastStandSaveWriteBuffer {
    std::array<char, kLastStandSaveSizeLimit> merged;
    std::array<char, kLastStandSaveSizeLimit> readback;
};

enum class LastStandSaveWriteStatus {
    Stored,
    InvalidProfile,
    SourceChanged,
    WriteRejected,
    Unconfirmed
};

struct LastStandSaveWriteResult {
    LastStandSaveWriteStatus status;
    std::size_t confirmedBytes = 0u;
    std::size_t retainedHeroes = 0u;
};

// Read and write the same storage location. The read callback returns zero
// when the file is unavailable or exceeds capacity. The inputs are separate
// from the buffers. Only Stored confirms the merged bytes as the next baseline.
LastStandSaveWriteResult WriteLastStandSave(std::string_view baseline, std::string_view update,
                                           const std::string_view* roster, std::size_t heroCount,
                                           const LastStandSaveStorage& storage,
                                           LastStandSaveWriteBuffer& buffer);

} // namespace lss

#endif
