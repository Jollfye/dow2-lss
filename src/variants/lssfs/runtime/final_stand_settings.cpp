#include "final_stand_settings.h"
#include "../../../core/model/rules/session_rules.h"
#include "../../../storage/config/ini_reader.h"
#include "../../../storage/config/lobby_invite_base_url.h"
#include "../../../storage/config/paint_scheme_ini.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace lss::final_stand {
namespace {

using Status = FinalStandSettingsStatus;

// Bump the schema when adding persisted data so older writers preserve it.
constexpr unsigned kLobbyVersion = 1u;
constexpr unsigned kHostProfileVersion = 2u;
constexpr unsigned kCompanionLoadoutVersion = 3u;
constexpr unsigned kOpenSlotVersion = 4u;
constexpr unsigned kPaintSchemeVersion = 5u;
constexpr unsigned kLegacyReadMax = 64u * 1024u;
constexpr unsigned kNumericPaintReadMax = 128u * 1024u;
constexpr unsigned kSchemeLineCapacity = sizeof("paint_scheme=\r\n") + ini::kPaintSchemeTextCapacity;
constexpr unsigned kReadMax = kNumericPaintReadMax +
    kFinalStandCompanionCount * kFinalStandCompanionLoadoutCapacity * kSchemeLineCapacity;
constexpr unsigned kMinLevel = 1u;
constexpr unsigned kMaxLevel = 20u;
constexpr unsigned kMaxPaintRace = 255u;
constexpr unsigned kMaxPaintValue = 65536u;
constexpr const char* kCompanionSections[kFinalStandCompanionCount] = {"companion.1", "companion.2"};
constexpr const char* kGearKeys[] = {"gear.1", "gear.2", "gear.3", "gear.4", "gear.5", "gear.6", "gear.7"};
static_assert(ARRAYSIZE(kGearKeys) == kFinalStandHostGearCells);
using ProfileGear = char[ARRAYSIZE(kGearKeys)][kBlueprintPathCapacity];
constexpr unsigned kLobbyTextCapacity = 256u + kFinalStandCompanionCount * (kBlueprintPathCapacity + 8u);
constexpr unsigned kDiagnosticsTextCapacity = 48u + kLobbyInviteBaseUrlCapacity;
constexpr unsigned kHostTextCapacity = kBlueprintPathCapacity + sizeof(ProfileGear) + 128u;
constexpr unsigned kCompanionTextCapacity = kBlueprintPathCapacity + sizeof(ProfileGear) + 192u + kSchemeLineCapacity;
static_assert(kLobbyTextCapacity + kDiagnosticsTextCapacity +
    kFinalStandHostProfileCapacity * kHostTextCapacity <= kLegacyReadMax);
static_assert(kLobbyTextCapacity + kDiagnosticsTextCapacity +
    kFinalStandHostProfileCapacity * kHostTextCapacity +
    kFinalStandCompanionCount * kFinalStandCompanionLoadoutCapacity * kCompanionTextCapacity <= kReadMax);

template <typename T>
struct IniChoice {
    T value;
    const char* token;
};

constexpr IniChoice<LssGlobalModeV1> kModes[] = {
    {LSS_MODE_VANILLA, "FINAL_STAND"},
    {LSS_MODE_SOLO, "SOLO"},
    {LSS_MODE_AI, "AI"},
};
constexpr IniChoice<LssSlotKindV1> kKinds[] = {
    {LSS_SLOT_EMPTY, "EMPTY"},
    {LSS_SLOT_OPEN, "OPEN"},
    {LSS_SLOT_AI_RANDOM, "RANDOM"},
    {LSS_SLOT_AI_CUSTOM, "CUSTOM"},
};

template <typename T, size_t N>
void ReadChoice(const char* token, const IniChoice<T> (&choices)[N], T* out) {
    for (const auto& choice : choices) {
        if (ini::TokenEqual(token, choice.token)) {
            *out = choice.value;
            return;
        }
    }
}

template <typename T, size_t N>
const char* ChoiceToken(T value, const IniChoice<T> (&choices)[N]) {
    for (const auto& choice : choices) {
        if (value == choice.value) return choice.token;
    }
    return nullptr;
}

bool IsHostProfileMode(LssGlobalModeV1 mode) {
    return mode == LSS_MODE_SOLO || mode == LSS_MODE_AI;
}

bool ValidBlueprintValue(const char (&path)[kBlueprintPathCapacity], bool allowEmpty) {
    const auto* end = static_cast<const char*>(memchr(path, '\0', sizeof(path)));
    if (!end) return false;
    if (end == path) return allowEmpty;
    if (ini::Space(*path) || ini::Space(end[-1])) return false;
    for (const char* c = path; c != end; ++c) {
        const auto value = static_cast<unsigned char>(*c);
        if (value < 0x20u || value == 0x7Fu) return false;
    }
    return true;
}

bool ValidLoadout(unsigned level, const char (&hero)[kBlueprintPathCapacity], bool hasGear,
                  const ProfileGear& gear) {
    if (level < kMinLevel || level > kMaxLevel || !ValidBlueprintValue(hero, false)) return false;
    if (hasGear) {
        for (const auto& item : gear) {
            if (!ValidBlueprintValue(item, true)) return false;
        }
    }
    return true;
}

bool ValidHostProfile(const FinalStandHostProfile& profile) {
    return IsHostProfileMode(profile.mode) &&
        ValidLoadout(profile.level, profile.hero, profile.hasGear, profile.desiredGear);
}

bool ValidCompanionLoadout(const FinalStandCompanionLoadout& loadout) {
    const auto& paint = loadout.paint;
    return ValidLoadout(loadout.level, loadout.hero, loadout.hasGear, loadout.desiredGear) &&
        (!paint.present || (paint.race <= kMaxPaintRace && paint.ordinal <= kMaxPaintValue &&
            paint.definition <= kMaxPaintValue && ValidHeroPaintScheme(paint.scheme) &&
            (paint.validation == CONFIG_VALID || paint.validation == CONFIG_PENDING)));
}

} // namespace

const FinalStandCompanionLoadout* FindCompanionLoadout(const FinalStandCompanionSettings& companion, const char* hero) {
    if (!hero) {
        if (!ValidBlueprintValue(companion.selectedHero, false)) return nullptr;
        hero = companion.selectedHero;
    }
    if (!*hero || companion.loadoutCount > kFinalStandCompanionLoadoutCapacity) return nullptr;
    for (unsigned index = 0; index < companion.loadoutCount; ++index) {
        const auto& loadout = companion.loadouts[index];
        if (ValidBlueprintValue(loadout.hero, false) && SameBlueprint(loadout.hero, hero)) return &loadout;
    }
    return nullptr;
}

const FinalStandCompanionLoadout* StoreCompanionLoadout(FinalStandCompanionSettings& companion,
                                                      const FinalStandCompanionLoadout& loadout) {
    if (!ValidCompanionLoadout(loadout) || companion.loadoutCount > kFinalStandCompanionLoadoutCapacity)
        return nullptr;
    const auto* existing = FindCompanionLoadout(companion, loadout.hero);
    if (!existing && companion.loadoutCount == kFinalStandCompanionLoadoutCapacity) return nullptr;

    const unsigned index = existing ? static_cast<unsigned>(existing - companion.loadouts) :
                                      companion.loadoutCount++;
    auto& stored = companion.loadouts[index];
    stored = loadout;
    if (!stored.hasGear) memset(stored.desiredGear, 0, sizeof(stored.desiredGear));
    if (!stored.paint.present) stored.paint = {};
    return &stored;
}

namespace {

bool ReadGear(const unsigned char* text, unsigned size, const char* section, ProfileGear& gear) {
    for (unsigned cell = 0; cell < ARRAYSIZE(kGearKeys); ++cell) {
        auto& item = gear[cell];
        if (ini::Lookup(text, size, section, kGearKeys[cell], item, sizeof(item), true) != ini::VALUE_UNIQUE ||
            !ValidBlueprintValue(item, true)) return false;
    }
    return true;
}

bool ReadPaintValue(const unsigned char* text, unsigned size, const char* section, const char* key,
                    unsigned maximum, unsigned* value) {
    char token[32];
    return ini::Lookup(text, size, section, key, token, sizeof(token), true) == ini::VALUE_UNIQUE &&
        ini::Unsigned(token, 0u, maximum, value);
}

HeroPaint ReadPaint(const unsigned char* text, unsigned size, const char* section, unsigned version) {
    HeroPaint paint = {};
    if (!ReadPaintValue(text, size, section, "paint_race", kMaxPaintRace, &paint.race) ||
        !ReadPaintValue(text, size, section, "paint_ordinal", kMaxPaintValue, &paint.ordinal) ||
        !ReadPaintValue(text, size, section, "paint_def", kMaxPaintValue, &paint.definition) ||
        (version >= kPaintSchemeVersion && !ini::ReadPaintScheme(text, size, section, "paint_scheme", &paint.scheme))) return {};
    paint.present = true;
    paint.validation = CONFIG_PENDING;
    return paint;
}

void ReadHostProfiles(const unsigned char* text, unsigned size, FinalStandSettings& settings) {
    for (unsigned index = 0; index < kFinalStandHostProfileCapacity; ++index) {
        char section[16];
        snprintf(section, sizeof(section), "host.%u", index + 1u);
        FinalStandHostProfile profile = {};
        if (ini::Lookup(text, size, section, "hero", profile.hero, sizeof(profile.hero), true) != ini::VALUE_UNIQUE ||
            !ValidBlueprintValue(profile.hero, false)) continue;
        char value[32];
        if (ini::Lookup(text, size, section, "mode", value, sizeof(value), true) != ini::VALUE_UNIQUE) continue;
        ReadChoice(value, kModes, &profile.mode);
        if (!IsHostProfileMode(profile.mode) ||
            ini::Lookup(text, size, section, "level", value, sizeof(value), true) != ini::VALUE_UNIQUE ||
            !ini::Unsigned(value, kMinLevel, kMaxLevel, &profile.level)) continue;

        profile.hasGear = ReadGear(text, size, section, profile.desiredGear);
        StoreFinalStandHostProfile(settings, profile);
    }
}

void ReadCompanionLoadouts(const unsigned char* text, unsigned size, unsigned slot, unsigned version,
                           FinalStandCompanionSettings& companion) {
    for (unsigned index = 0; index < kFinalStandCompanionLoadoutCapacity; ++index) {
        char section[32];
        snprintf(section, sizeof(section), "%s.loadout.%u", kCompanionSections[slot], index + 1u);
        FinalStandCompanionLoadout loadout = {};
        char value[32];
        if (ini::Lookup(text, size, section, "hero", loadout.hero, sizeof(loadout.hero), true) != ini::VALUE_UNIQUE ||
            !ValidBlueprintValue(loadout.hero, false) ||
            ini::Lookup(text, size, section, "level", value, sizeof(value), true) != ini::VALUE_UNIQUE ||
            !ini::Unsigned(value, kMinLevel, kMaxLevel, &loadout.level)) continue;

        loadout.hasGear = ReadGear(text, size, section, loadout.desiredGear);
        loadout.paint = ReadPaint(text, size, section, version);
        StoreCompanionLoadout(companion, loadout);
    }

    char hero[kBlueprintPathCapacity];
    if (ini::Lookup(text, size, kCompanionSections[slot], "hero", hero, sizeof(hero), true) != ini::VALUE_UNIQUE ||
        !ValidBlueprintValue(hero, false)) return;
    if (const auto* selected = FindCompanionLoadout(companion, hero))
        memcpy(companion.selectedHero, selected->hero, sizeof(companion.selectedHero));
}

Status ParseSettings(const unsigned char* text, unsigned size, FinalStandSettings* out, unsigned* version) {
    if (size > kReadMax || memchr(text, 0, size)) return Status::Malformed;
    const unsigned fileSize = size;
    if (size >= 3u && text[0] == 0xEFu && text[1] == 0xBBu && text[2] == 0xBFu) {
        text += 3;
        size -= 3;
    }
    char value[32];
    if (ini::Lookup(text, size, "lssfs", "version", value, sizeof(value), true, true) != ini::VALUE_UNIQUE ||
        !ini::Unsigned(value, kLobbyVersion, 0xFFFFFFFFu, version)) return Status::Malformed;
    if (*version > kPaintSchemeVersion) return Status::FutureVersion;
    if ((*version < kCompanionLoadoutVersion && fileSize > kLegacyReadMax) ||
        (*version < kPaintSchemeVersion && fileSize > kNumericPaintReadMax)) return Status::Malformed;
    if (!out) return Status::Ok;

    if (ini::Lookup(text, size, "lobby", "mode", value, sizeof(value), true) == ini::VALUE_UNIQUE)
        ReadChoice(value, kModes, &out->mode);
    for (unsigned index = 0; index < kFinalStandCompanionCount; ++index) {
        const char* section = kCompanionSections[index];
        auto& companion = out->companions[index];
        if (ini::Lookup(text, size, section, "kind", value, sizeof(value), true) == ini::VALUE_UNIQUE) {
            auto kind = companion.kind;
            ReadChoice(value, kKinds, &kind);
            if ((kind != LSS_SLOT_AI_CUSTOM || *version >= kCompanionLoadoutVersion) &&
                (kind != LSS_SLOT_OPEN || *version >= kOpenSlotVersion)) companion.kind = kind;
        }
        if (ini::Lookup(text, size, section, "level", value, sizeof(value), true) == ini::VALUE_UNIQUE)
            ini::Unsigned(value, kMinLevel, kMaxLevel, &companion.level);
        if (*version >= kCompanionLoadoutVersion) ReadCompanionLoadouts(text, size, index, *version, companion);
    }
    if (!AiLobbyCompositionValid(out->companions[0].kind, out->companions[1].kind))
        out->companions[1].kind = LSS_SLOT_AI_RANDOM;
    if (*version >= kHostProfileVersion) ReadHostProfiles(text, size, *out);
    char inviteUrl[kLobbyInviteBaseUrlCapacity] = {};
    if (ini::Lookup(text, size, "diagnostics", "LobbyInviteBaseUrl", inviteUrl, sizeof(inviteUrl), true) ==
            ini::VALUE_UNIQUE &&
        inviteUrl[0] != '\0' && IsValidLobbyInviteBaseUrlOverride(inviteUrl)) {
        memcpy(out->lobbyInviteBaseUrl, inviteUrl, sizeof(out->lobbyInviteBaseUrl));
    }
    return Status::Ok;
}

Status ReadSettings(const wchar_t* path, FinalStandSettings* out, unsigned* version, DWORD access = GENERIC_READ) {
    if (!path || !*path) return Status::InvalidArgument;
    const HANDLE file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Status::Missing : Status::IoFailed;
    }
    const HANDLE heap = GetProcessHeap();
    auto* bytes = static_cast<unsigned char*>(HeapAlloc(heap, 0, kReadMax + 1u));
    DWORD read = 0;
    const bool loaded = bytes && ReadFile(file, bytes, kReadMax + 1u, &read, nullptr);
    CloseHandle(file);
    const Status result = loaded ? ParseSettings(bytes, read, out, version) : Status::IoFailed;
    if (bytes) HeapFree(heap, 0, bytes);
    return result;
}

bool WriteText(HANDLE file, const char* text, DWORD length) {
    DWORD written = 0;
    return WriteFile(file, text, length, &written, nullptr) && written == length;
}

bool AppendGear(char* text, unsigned capacity, unsigned& length, const ProfileGear& gear) {
    for (unsigned cell = 0; cell < ARRAYSIZE(kGearKeys); ++cell) {
        const unsigned available = capacity - length;
        const int row = snprintf(text + length, available, "%s=%s\r\n", kGearKeys[cell], gear[cell]);
        if (row <= 0 || static_cast<unsigned>(row) >= available) return false;
        length += static_cast<unsigned>(row);
    }
    return true;
}

bool WriteHostProfiles(HANDLE file, const FinalStandSettings& settings) {
    for (unsigned index = 0; index < settings.hostProfileCount; ++index) {
        const auto& profile = settings.hostProfiles[index];
        char text[kHostTextCapacity];
        const int header = snprintf(text, sizeof(text), "\r\n[host.%u]\r\nmode=%s\r\nhero=%s\r\nlevel=%u\r\n",
                                    index + 1u, ChoiceToken(profile.mode, kModes), profile.hero, profile.level);
        if (header <= 0 || static_cast<unsigned>(header) >= sizeof(text)) return false;
        unsigned length = static_cast<unsigned>(header);
        if (profile.hasGear && !AppendGear(text, sizeof(text), length, profile.desiredGear)) return false;
        if (!WriteText(file, text, length)) return false;
    }
    return true;
}

bool WriteCompanionLoadouts(HANDLE file, const FinalStandSettings& settings) {
    for (unsigned slot = 0; slot < kFinalStandCompanionCount; ++slot) {
        const auto& companion = settings.companions[slot];
        for (unsigned index = 0; index < companion.loadoutCount; ++index) {
            const auto& loadout = companion.loadouts[index];
            char text[kCompanionTextCapacity];
            const int header = snprintf(text, sizeof(text), "\r\n[%s.loadout.%u]\r\nhero=%s\r\nlevel=%u\r\n",
                                        kCompanionSections[slot], index + 1u, loadout.hero, loadout.level);
            if (header <= 0 || static_cast<unsigned>(header) >= sizeof(text)) return false;
            unsigned length = static_cast<unsigned>(header);
            if (loadout.hasGear && !AppendGear(text, sizeof(text), length, loadout.desiredGear)) return false;
            if (loadout.paint.present) {
                const auto& paint = loadout.paint;
                char scheme[ini::kPaintSchemeTextCapacity];
                if (!ini::FormatPaintScheme(paint.scheme, scheme)) return false;
                const unsigned available = sizeof(text) - length;
                const int row = snprintf(text + length, available,
                    "paint_race=%u\r\npaint_ordinal=%u\r\npaint_def=%u\r\n%s%s%s",
                    paint.race, paint.ordinal, paint.definition, *scheme ? "paint_scheme=" : "", scheme,
                    *scheme ? "\r\n" : "");
                if (row <= 0 || static_cast<unsigned>(row) >= available) return false;
                length += static_cast<unsigned>(row);
            }
            if (!WriteText(file, text, length)) return false;
        }
    }
    return true;
}

bool WriteDiagnostics(HANDLE file, const FinalStandSettings& settings) {
    if (settings.lobbyInviteBaseUrl[0] == '\0') return true;
    char text[kDiagnosticsTextCapacity];
    const int row = snprintf(text, sizeof(text), "\r\n[diagnostics]\r\nLobbyInviteBaseUrl=%s\r\n",
                             settings.lobbyInviteBaseUrl);
    if (row <= 0 || static_cast<unsigned>(row) >= sizeof(text)) return false;
    return WriteText(file, text, static_cast<DWORD>(row));
}

} // namespace

FinalStandSettings DefaultFinalStandSettings() {
    FinalStandSettings settings = {};
    settings.mode = LSS_MODE_VANILLA;
    for (auto& companion : settings.companions) {
        companion.kind = LSS_SLOT_AI_RANDOM;
        companion.level = kMaxLevel;
    }
    return settings;
}

const FinalStandHostProfile* FindFinalStandHostProfile(const FinalStandSettings& settings,
                                                       LssGlobalModeV1 mode, const char* hero) {
    if (!IsHostProfileMode(mode) || !hero || !*hero || settings.hostProfileCount > kFinalStandHostProfileCapacity)
        return nullptr;
    for (unsigned index = 0; index < settings.hostProfileCount; ++index) {
        const auto& profile = settings.hostProfiles[index];
        if (profile.mode == mode && SameBlueprint(profile.hero, hero)) return &profile;
    }
    return nullptr;
}

bool StoreFinalStandHostProfile(FinalStandSettings& settings, const FinalStandHostProfile& profile) {
    if (!ValidHostProfile(profile) || settings.hostProfileCount > kFinalStandHostProfileCapacity) return false;
    const auto* existing = FindFinalStandHostProfile(settings, profile.mode, profile.hero);
    if (!existing && settings.hostProfileCount == kFinalStandHostProfileCapacity) return false;

    const unsigned index = existing ? static_cast<unsigned>(existing - settings.hostProfiles) :
                                      settings.hostProfileCount++;
    auto& stored = settings.hostProfiles[index];
    stored = profile;
    if (!stored.hasGear) memset(stored.desiredGear, 0, sizeof(stored.desiredGear));
    return true;
}

const FinalStandCompanionLoadout* FindFinalStandCompanionLoadout(const FinalStandSettings& settings,
                                                               unsigned slot, const char* hero) {
    return slot < kFinalStandCompanionCount ? FindCompanionLoadout(settings.companions[slot], hero) : nullptr;
}

bool StoreFinalStandCompanionLoadout(FinalStandSettings& settings, unsigned slot,
                                    const FinalStandCompanionLoadout& loadout) {
    if (slot >= kFinalStandCompanionCount) return false;
    auto& companion = settings.companions[slot];
    const auto* stored = StoreCompanionLoadout(companion, loadout);
    if (!stored) return false;
    memcpy(companion.selectedHero, stored->hero, sizeof(companion.selectedHero));
    return true;
}

FinalStandSettingsStatus LoadFinalStandSettings(const wchar_t* path, FinalStandSettings* out) {
    if (!out) return Status::InvalidArgument;
    *out = DefaultFinalStandSettings();
    unsigned version = 0u;
    out->loadStatus = ReadSettings(path, out, &version);
    return out->loadStatus;
}

bool CanSaveFinalStandSettings(const wchar_t* path) {
    // Request the access needed to replace an existing file without changing it.
    unsigned version = 0u;
    const auto status = ReadSettings(path, nullptr, &version, GENERIC_READ | DELETE);
    return status == Status::Missing || status == Status::Ok;
}

FinalStandSettingsStatus SaveFinalStandSettings(const wchar_t* path, const FinalStandSettings& settings) {
    if (settings.loadStatus != Status::Ok && settings.loadStatus != Status::Missing) return settings.loadStatus;
    const char* mode = ChoiceToken(settings.mode, kModes);
    if (!mode || !AiLobbyCompositionValid(settings.companions[0].kind, settings.companions[1].kind) ||
        settings.hostProfileCount > kFinalStandHostProfileCapacity) return Status::InvalidArgument;
    {
        const auto* end = static_cast<const char*>(
            memchr(settings.lobbyInviteBaseUrl, '\0', sizeof(settings.lobbyInviteBaseUrl)));
        if (!end) return Status::InvalidArgument;
        if (end != settings.lobbyInviteBaseUrl &&
            !IsValidLobbyInviteBaseUrlOverride(
                std::string_view(settings.lobbyInviteBaseUrl,
                                 static_cast<size_t>(end - settings.lobbyInviteBaseUrl)))) {
            return Status::InvalidArgument;
        }
    }

    unsigned requiredVersion = settings.hostProfileCount ? kHostProfileVersion : kLobbyVersion;
    const char* kinds[kFinalStandCompanionCount];
    for (unsigned index = 0; index < kFinalStandCompanionCount; ++index) {
        const auto& companion = settings.companions[index];
        kinds[index] = ChoiceToken(companion.kind, kKinds);
        if (!kinds[index] || companion.level < kMinLevel || companion.level > kMaxLevel ||
            companion.loadoutCount > kFinalStandCompanionLoadoutCapacity ||
            !ValidBlueprintValue(companion.selectedHero, true) ||
            (*companion.selectedHero && !FindCompanionLoadout(companion, nullptr)))
            return Status::InvalidArgument;
        if (companion.kind == LSS_SLOT_OPEN && requiredVersion < kOpenSlotVersion)
            requiredVersion = kOpenSlotVersion;
        else if (requiredVersion < kCompanionLoadoutVersion &&
                 (companion.kind == LSS_SLOT_AI_CUSTOM || companion.loadoutCount))
            requiredVersion = kCompanionLoadoutVersion;
        for (unsigned loadoutIndex = 0; loadoutIndex < companion.loadoutCount; ++loadoutIndex) {
            const auto& loadout = companion.loadouts[loadoutIndex];
            if (loadout.paint.present && loadout.paint.scheme.kind != HeroPaintKind::Legacy)
                requiredVersion = kPaintSchemeVersion;
            if (!ValidCompanionLoadout(loadout) || FindCompanionLoadout(companion, loadout.hero) != &loadout)
                return Status::InvalidArgument;
        }
    }

    for (unsigned index = 0; index < settings.hostProfileCount; ++index) {
        const auto& profile = settings.hostProfiles[index];
        if (!ValidHostProfile(profile) || FindFinalStandHostProfile(settings, profile.mode, profile.hero) != &profile)
            return Status::InvalidArgument;
    }

    unsigned existingVersion = 0u;
    Status status = ReadSettings(path, nullptr, &existingVersion);
    if (status != Status::Ok && status != Status::Missing) return status;
    const unsigned version = existingVersion > requiredVersion ? existingVersion : requiredVersion;

    char text[kLobbyTextCapacity];
    const int header = snprintf(text, sizeof(text), "[lssfs]\r\nversion=%u\r\n\r\n[lobby]\r\nmode=%s\r\n", version, mode);
    if (header <= 0 || static_cast<unsigned>(header) >= sizeof(text)) return Status::IoFailed;
    unsigned length = static_cast<unsigned>(header);
    for (unsigned slot = 0; slot < kFinalStandCompanionCount; ++slot) {
        const auto& companion = settings.companions[slot];
        const bool hasSelection = *companion.selectedHero != '\0';
        const unsigned available = sizeof(text) - length;
        const int row = snprintf(text + length, available, "\r\n[%s]\r\nkind=%s\r\nlevel=%u\r\n%s%s%s",
                                 kCompanionSections[slot], kinds[slot], companion.level,
                                 hasSelection ? "hero=" : "", companion.selectedHero, hasSelection ? "\r\n" : "");
        if (row <= 0 || static_cast<unsigned>(row) >= available) return Status::IoFailed;
        length += static_cast<unsigned>(row);
    }

    wchar_t temporary[MAX_PATH + 64];
    const int temporaryLength = _snwprintf(temporary, ARRAYSIZE(temporary), L"%ls.%lu.%lu.%lu.tmp",
        path, GetCurrentProcessId(), GetCurrentThreadId(), GetTickCount());
    if (temporaryLength <= 0 || static_cast<unsigned>(temporaryLength) >= ARRAYSIZE(temporary))
        return Status::IoFailed;
    const HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Status::IoFailed;
    const bool staged = WriteText(file, text, length) && WriteHostProfiles(file, settings) &&
        WriteCompanionLoadouts(file, settings) && WriteDiagnostics(file, settings) && FlushFileBuffers(file);
    CloseHandle(file);

    if (staged) {
        // A format change while staging also prevents replacement.
        unsigned currentVersion = 0u;
        status = ReadSettings(path, nullptr, &currentVersion);
        if (status == Status::Ok || status == Status::Missing) {
            DWORD flags = MOVEFILE_WRITE_THROUGH;
            if (status == Status::Ok) flags |= MOVEFILE_REPLACE_EXISTING;
            if (currentVersion == existingVersion && MoveFileExW(temporary, path, flags)) return Status::Ok;
            status = Status::IoFailed;
        }
    } else {
        status = Status::IoFailed;
    }
    DeleteFileW(temporary);
    return status;
}

} // namespace lss::final_stand
