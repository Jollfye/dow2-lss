#include "native_last_stand_preview_paint.h"
#include "../../../../../core/match/match_runtime.h"

#include "../../../runtime/game_image/native_memory_guard.h"
#include "../../../runtime/game_image/native_last_stand_manager.h"
#include "../../../runtime/game_image/verified_game_image.h"
#include "../../../../../bootstrap/verification/supported_game.h"
#include "../roster/native_hero_roster.h"
#include "last_stand_preview_windows.h"
#include "../../lobby/controls/native_last_stand_lobby.h"
#include "../../wargear/native_last_stand_loadout.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

#ifndef WC_ERR_INVALID_CHARS
#define WC_ERR_INVALID_CHARS 0x00000080u
#endif

namespace lss::dow2 {
namespace {

using native_memory::RangeReadable;
using native_memory::ReadU32;

constexpr unsigned kImageBase = 0x00400000u;
constexpr char kGameSha256[] = LSS_SUPPORTED_GAME_SHA256;
constexpr unsigned kInventoryProviderOffset = 0x10u;
constexpr unsigned kInventoryRowRaceRva = 0x003DDD10u;
constexpr unsigned kPaintRegistryRva = 0x00F35690u;
constexpr unsigned kRacePaintListsOffset = 0x40u;
constexpr unsigned kBasePaintListsOffset = 0x50u;
constexpr unsigned kSavedRacePaintListsOffset = 0x60u;
constexpr unsigned kSavedRacePaintEntryBytes = 8u;
constexpr unsigned kSavedRacePaintLimit = 128u;
constexpr unsigned kPaintListEntryBytes = 0x10u;
constexpr unsigned kPreviewRva = 0x0008A738u;
constexpr unsigned kPaintSelectionRva = 0x000941A2u;
constexpr unsigned kPaintDefinitionToOrdinalRva = 0x00094207u;
constexpr unsigned kDropdownDispatchRva = 0x00093B78u;
constexpr unsigned kDropdownSelectRowRva = 0x006E55D0u;
constexpr unsigned kDropdownReadRowRva = 0x006E56A0u;
constexpr unsigned kPaintFilterRva = 0x00412900u;
constexpr unsigned kChapterLookupRva = 0x00405980u;
constexpr unsigned kLocStringTextIatRva = 0x00B874C8u;
constexpr unsigned kRendererPaintAssignRva = 0x000A8FB2u;
constexpr unsigned kRendererPaintMaterialsRva = 0x000A83F3u;
constexpr unsigned kPanelPaintDropdownOffset = 0x88u;
constexpr unsigned kPanelPaintOffset = 0xB4u;
constexpr unsigned kDropdownRowsOffset = 0x0Cu;
constexpr unsigned kDropdownRowBytes = 0x14u;
constexpr unsigned kDropdownRowOrdinalOffset = 0x0Cu;
constexpr unsigned kRendererPartsOffset = 0x124u;
constexpr unsigned kRendererPaintOffset = 0x144u;
constexpr unsigned kPaintBytes = 0x130u;
constexpr unsigned kPaintNameOffset = 0x114u;
constexpr unsigned kMaterialIndicesOffset = 0x120u;
constexpr unsigned kLocStringAssignIatRva = 0x00B874C0u;
constexpr unsigned kLocStringVtableRva = 0x8350u;
constexpr unsigned kMaxPaints = 0x10000u;
constexpr unsigned kUnknownRace = 0xFFu;

struct NativeVector {
    unsigned begin;
    unsigned end;
    unsigned capacity;

    unsigned Bytes() const { return end - begin; }
};

bool VerifiedUiThread(DWORD uiThread) {
    return uiThread && GetCurrentThreadId() == uiThread;
}

template <size_t N>
bool CodeMatches(unsigned image, unsigned address, const unsigned char (&bytes)[N]) {
    return native_memory::PageExecutableInImage(address, image) &&
        RangeReadable(address, N) && memcmp(reinterpret_cast<const void*>(address), bytes, N) == 0;
}

bool VerifiedPaintReadLayout(unsigned image) {
    runtime::VerifiedGameImage proof = {};
    if (image != kImageBase || !runtime::GetVerifiedGameImage(&proof) ||
        proof.module != GetModuleHandleW(nullptr) || proof.image_base != image ||
        lstrcmpiA(proof.sha256, kGameSha256) != 0) return false;

    // Stock 48B02E indexes the native inventory via 489B49 and writes the race
    // into the dropdown. 4941E9 records the raw definition and calls the preview.
    constexpr unsigned char selector[] = LSS_PREVIEW_PAINT_HERO_SELECTION_BYTES;
    constexpr unsigned char race[] = LSS_PREVIEW_PAINT_INVENTORY_RACE_BYTES;
    constexpr unsigned char history[] = LSS_PREVIEW_PAINT_SELECTION_HISTORY_BYTES;
    constexpr unsigned char definition[] = LSS_PREVIEW_PAINT_DEFINITION_LOOKUP_BYTES;
    return CodeMatches(image, image + 0x0008B02Eu, selector) &&
        CodeMatches(image, image + kInventoryRowRaceRva, race) &&
        CodeMatches(image, image + 0x000941E9u, history) &&
        CodeMatches(image, image + 0x00405BD0u, definition);
}

bool VerifiedPaintLayout(unsigned image) {
    constexpr unsigned char preview[] = LSS_PREVIEW_PAINT_PREVIEW_ENTRY_BYTES;
    return VerifiedPaintReadLayout(image) && CodeMatches(image, image + kPreviewRva, preview);
}

bool ReadVector(unsigned address, unsigned stride, unsigned limit, NativeVector* result) {
    if (!RangeReadable(address, sizeof(*result))) return false;
    const auto& rows = *reinterpret_cast<const NativeVector*>(address);
    if (((rows.begin | rows.end | rows.capacity) & 3u) || rows.end < rows.begin ||
        rows.capacity < rows.end || (!rows.begin && rows.capacity) ||
        rows.Bytes() % stride || rows.Bytes() / stride > limit ||
        (rows.Bytes() && !RangeReadable(rows.begin, rows.Bytes()))) return false;
    *result = rows;
    return true;
}

bool HeroMovieMatches(unsigned image, const NativeHeroMovieView& view) {
    NativeHeroMovieView current;
    return ReadCurrentNativeHeroSelection(image, &current) && current == view;
}

struct PaintDropdown {
    unsigned address;
    unsigned rowsOwner;
    unsigned control;
    unsigned race;
    NativeVector rows;
};

struct CompanionPaintBinding {
    unsigned image;
    NativeCompanionHeroOwner owner;
    void* panel;
    unsigned dropdown;
    unsigned rowsOwner;
    void* context;
    NativeCompanionPaintSelection select;
};

CompanionPaintBinding binding = {};

struct HostPaintSelection {
    NativeLastStandLobbyMovie lobby;
    unsigned heroPbg;
    char chapter[LSS_FROZEN_AI_PAINT_KEY_CAP];
    LssArmyPainterPalette palette;
};

HostPaintSelection hostPaint = {};

bool SameOwner(const NativeCompanionHeroOwner& lhs, const NativeCompanionHeroOwner& rhs) {
    return lhs.lobby == rhs.lobby && lhs.uiThread == rhs.uiThread &&
        lhs.generation == rhs.generation && lhs.token == rhs.token;
}

bool ReadPaintDropdown(unsigned image, const NativeHeroMovieView& view, PaintDropdown* result) {
    const unsigned panel = reinterpret_cast<unsigned>(view.panel);
    if (!RangeReadable(panel, kPanelPaintOffset + kPaintBytes)) return false;
    const auto* dropdown = reinterpret_cast<const unsigned*>(panel + kPanelPaintDropdownOffset);
    const unsigned rowsOwner = dropdown[0];
    PaintDropdown current = {panel + kPanelPaintDropdownOffset, rowsOwner, 0u, dropdown[4], {}};
    if (dropdown[5] != view.memberRow || dropdown[6] != panel ||
        dropdown[7] != image + kPreviewRva || !RangeReadable(rowsOwner, kDropdownRowsOffset + sizeof(NativeVector)) ||
        !ReadU32(rowsOwner, &current.control) || !RangeReadable(current.control, 0x24u)) return false;
    *result = current;
    return true;
}

bool PaintDropdownAbiMatches(unsigned image) {
    constexpr unsigned char dispatch[] = LSS_PREVIEW_PAINT_DROPDOWN_DISPATCH_BYTES;
    constexpr unsigned char selectRow[] = LSS_PREVIEW_PAINT_DROPDOWN_SELECT_ROW_BYTES;
    constexpr unsigned char readRow[] = LSS_PREVIEW_PAINT_DROPDOWN_READ_ROW_BYTES;
    constexpr unsigned char selection[] = LSS_PREVIEW_PAINT_SELECTION_ENTRY_BYTES;
    return CodeMatches(image, image + kDropdownDispatchRva, dispatch) &&
        CodeMatches(image, image + kDropdownSelectRowRva, selectRow) &&
        CodeMatches(image, image + kDropdownReadRowRva, readRow) &&
        CodeMatches(image, image + kPaintSelectionRva, selection);
}

bool ReadPaintDropdownRows(PaintDropdown* dropdown) {
    return ReadVector(dropdown->rowsOwner + kDropdownRowsOffset, kDropdownRowBytes, kMaxPaints, &dropdown->rows);
}

bool FindPaintDropdownRow(PaintDropdown& dropdown, unsigned ordinal, unsigned* index) {
    if (!ReadPaintDropdownRows(&dropdown)) return false;
    const auto& rows = dropdown.rows;
    bool found = false;
    for (unsigned row = rows.begin; row < rows.end; row += kDropdownRowBytes) {
        if (*reinterpret_cast<const unsigned*>(row + kDropdownRowOrdinalOffset) != ordinal) continue;
        if (found) return false;
        *index = (row - rows.begin) / kDropdownRowBytes;
        found = true;
    }
    return found;
}

void __fastcall SelectCompanionPaint(void* dropdown, void*, unsigned ordinal) {
    const auto current = binding;
    if (!current.select || reinterpret_cast<unsigned>(dropdown) != current.dropdown ||
        !VerifiedUiThread(current.owner.uiThread)) return;
    NativeHeroMovieView view;
    PaintDropdown paint;
    unsigned index = 0u;
    if (!ReadCurrentNativeHeroSelection(current.image, &view) || view.panel != current.panel ||
        view.lobby != current.owner.lobby.form || !ReadPaintDropdown(current.image, view, &paint) ||
        paint.rowsOwner != current.rowsOwner || !FindPaintDropdownRow(paint, ordinal, &index)) return;
    current.select(current.context, ordinal);
}

bool TryReplacePaintCallback(unsigned slot, unsigned expected, unsigned replacement) {
    if (!native_memory::PageWritable(slot, sizeof(unsigned))) return false;
    return static_cast<unsigned>(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(slot),
        static_cast<LONG>(replacement), static_cast<LONG>(expected))) == expected;
}

bool SetPaintDropdownRow(unsigned image, const NativeHeroMovieView& view,
                         const PaintDropdown& dropdown, unsigned row) {
    using SelectRow = void (__stdcall *)(unsigned, unsigned);
    using ReadRow = unsigned (__stdcall *)(unsigned);
    const auto get = reinterpret_cast<ReadRow>(image + kDropdownReadRowRva);
    if (get(dropdown.control) != row)
        reinterpret_cast<SelectRow>(image + kDropdownSelectRowRva)(dropdown.control, row);
    PaintDropdown after;
    return HeroMovieMatches(image, view) && ReadPaintDropdown(image, view, &after) && ReadPaintDropdownRows(&after) &&
        after.rowsOwner == dropdown.rowsOwner && after.control == dropdown.control &&
        after.race == dropdown.race && after.rows.begin == dropdown.rows.begin &&
        after.rows.end == dropdown.rows.end && get(after.control) == row;
}

bool ReadHeroInventoryRow(unsigned image, unsigned choice, unsigned* row) {
    unsigned manager = 0u, provider = 0u, blueprint = 0u;
    NativeVector rows;
    return ReadU32(image + kLastStandManagerRva, &manager) &&
        RangeReadable(manager, kInventoryProviderOffset + sizeof(unsigned)) &&
        ReadU32(manager + kInventoryProviderOffset, &provider) &&
        ReadVector(provider, sizeof(unsigned), kNativeHeroSelectorCapacity, &rows) &&
        choice < rows.Bytes() / sizeof(unsigned) &&
        ReadU32(rows.begin + choice * sizeof(unsigned), row) &&
        ReadU32(*row, &blueprint) && RangeReadable(blueprint, sizeof(unsigned));
}

bool ReadPaintChoice(unsigned image, const NativeHeroMovieView& view,
                     unsigned* race, unsigned* definition) {
    const unsigned panel = reinterpret_cast<unsigned>(view.panel);
    if (!RangeReadable(panel, kPanelPaintOffset + kPaintBytes)) return false;
    const auto* dropdown = reinterpret_cast<const unsigned*>(panel + kPanelPaintDropdownOffset);
    const unsigned head = dropdown[1];
    *race = dropdown[4];
    if (*race >= kUnknownRace || dropdown[5] != view.memberRow || dropdown[6] != panel ||
        dropdown[7] != image + kPreviewRva || !RangeReadable(head, 8u)) return false;

    // 498099 would insert on a missing member/race pair. Follow its existing
    // tree using 498244's key order, then read the exact stored definition.
    unsigned node = *reinterpret_cast<const unsigned*>(head + 4u);
    for (unsigned depth = 0u; node && node != head && depth < 64u; ++depth) {
        if (!RangeReadable(node, 0x1Cu)) return false;
        const unsigned member = *reinterpret_cast<const unsigned*>(node + 0x10u);
        const unsigned char nodeRace = *reinterpret_cast<const unsigned char*>(node + 0x14u);
        if (member == view.memberRow && nodeRace == *race)
            return ReadU32(node + 0x18u, definition);
        const bool goRight = static_cast<int>(member) < static_cast<int>(view.memberRow) ||
            (member == view.memberRow && nodeRace < *race);
        node = *reinterpret_cast<const unsigned*>(node + (goRight ? 0x0Cu : 0x08u));
    }
    return false;
}

unsigned ReadPaintRace(unsigned image, const void* row) {
    using RaceFromRow = unsigned (__stdcall *)(const void*);
    return reinterpret_cast<RaceFromRow>(image + kInventoryRowRaceRva)(row);
}

bool ReadRacePaintList(unsigned map, unsigned race, NativeVector* paints, bool allowMissing = false) {
    NativeVector entries;
    unsigned char dirty = 0u;
    // 8057B0 and 805750 can sort their registry maps, and 8057B0 inserts
    // a missing base list. The previous stock selection already prepared them.
    if (!native_memory::ReadU8(map + 0x0Du, &dirty) || dirty ||
        !ReadVector(map, kPaintListEntryBytes, kUnknownRace + 1u, &entries)) return false;
    unsigned list = 0u;
    for (unsigned entry = entries.begin; entry < entries.end; entry += kPaintListEntryBytes) {
        if (*reinterpret_cast<const unsigned*>(entry) != race) continue;
        if (list) return false;
        list = entry + sizeof(unsigned);
    }
    if (!list) {
        *paints = {};
        return allowMissing;
    }
    return ReadVector(list, kPaintBytes, kMaxPaints, paints);
}

unsigned ReadPaintDefinition(unsigned image, unsigned race, unsigned definition) {
    unsigned registry = 0u;
    NativeVector base;
    if (!ReadU32(image + kPaintRegistryRva, &registry) ||
        !RangeReadable(registry, kBasePaintListsOffset + 0x10u) ||
        !ReadRacePaintList(registry + kBasePaintListsOffset, race, &base, true)) return 0u;

    // 805BD0 joins the base and raw race lists in that order. An out-of-range
    // index would silently return the first race definition.
    const unsigned baseCount = base.Bytes() / kPaintBytes;
    if (definition < baseCount) return base.begin + definition * kPaintBytes;
    const unsigned raceIndex = definition - baseCount;
    NativeVector extra;
    return ReadRacePaintList(registry + kRacePaintListsOffset, race, &extra) &&
        raceIndex < extra.Bytes() / kPaintBytes ? extra.begin + raceIndex * kPaintBytes : 0u;
}

bool ReadNativeSavedRacePaintDefinition(unsigned image, unsigned race, unsigned* definitionOut) {
    if (!definitionOut || race >= kUnknownRace) return false;
    *definitionOut = 0u;
    unsigned registry = 0u;
    NativeVector saved = {};
    if (!ReadU32(image + kPaintRegistryRva, &registry) ||
        !RangeReadable(registry, kSavedRacePaintListsOffset + sizeof(NativeVector)) ||
        !ReadVector(registry + kSavedRacePaintListsOffset, kSavedRacePaintEntryBytes,
                    kSavedRacePaintLimit, &saved)) {
        return false;
    }
    bool found = false;
    unsigned matched = 0u;
    for (unsigned entry = saved.begin; entry < saved.end; entry += kSavedRacePaintEntryBytes) {
        unsigned entryRace = 0u, definition = 0u;
        if (!ReadU32(entry, &entryRace) || !ReadU32(entry + sizeof(unsigned), &definition)) return false;
        if (entryRace == race) {
            found = true;
            matched = definition;
        }
    }
    if (!found || matched == 0xFFFFFFFFu) return false;
    *definitionOut = matched;
    return true;
}

using NativePaintFilter = unsigned char (__stdcall *)(const void*);

NativePaintFilter ReadRacePaintDefaults(unsigned image, unsigned registry, unsigned race,
                                        NativeVector* paints) {
    constexpr unsigned char filterEntry[] = LSS_PREVIEW_PAINT_FILTER_ENTRY_BYTES;
    if (!CodeMatches(image, image + kPaintFilterRva, filterEntry) ||
        !ReadRacePaintList(registry + kRacePaintListsOffset, race, paints)) return nullptr;
    return reinterpret_cast<NativePaintFilter>(image + kPaintFilterRva);
}

struct PaintChoices {
    NativeVector rows;
    unsigned first;
    NativePaintFilter accepts;
};

bool ReadPaintChoices(unsigned image, unsigned race, HeroPaintKind kind, unsigned ordinal, PaintChoices* choices) {
    unsigned registry = 0u;
    NativeVector base;
    if (!ReadU32(image + kPaintRegistryRva, &registry) ||
        !RangeReadable(registry, kBasePaintListsOffset + 0x10u) ||
        !ReadRacePaintList(registry + kBasePaintListsOffset, race, &base, true)) return false;
    const unsigned baseCount = base.Bytes() / kPaintBytes;
    if (kind == HeroPaintKind::Authored || (kind == HeroPaintKind::Legacy && ordinal < baseCount)) {
        *choices = {base, 0u, nullptr};
        return true;
    }
    // The native dropdown lists base definitions followed by the accepted race
    // entries. Its sorted display rows carry these unsorted ordinals.
    NativeVector extra;
    const auto accepts = ReadRacePaintDefaults(image, registry, race, &extra);
    if (!accepts) return false;
    *choices = {extra, baseCount, accepts};
    return true;
}

unsigned PaintAtOrdinal(const PaintChoices& choices, unsigned ordinal) {
    if (ordinal < choices.first || ordinal > kMaxPaints) return 0u;
    if (!choices.accepts)
        return ordinal < choices.rows.Bytes() / kPaintBytes ? choices.rows.begin + ordinal * kPaintBytes : 0u;
    unsigned accepted = choices.first;
    for (unsigned row = choices.rows.begin; row < choices.rows.end; row += kPaintBytes)
        if (choices.accepts(reinterpret_cast<const void*>(row)) && accepted++ == ordinal) return row;
    return 0u;
}

unsigned RawDefinition(const PaintChoices& choices, unsigned object) {
    return choices.first + (object - choices.rows.begin) / kPaintBytes;
}

bool ResolvePaintDefinitionOrdinal(unsigned image, unsigned race, unsigned definition,
                                   unsigned* ordinal, unsigned* object) {
    constexpr unsigned char ordinalEntry[] = LSS_PREVIEW_PAINT_DEFINITION_ORDINAL_ENTRY_BYTES;
    const unsigned readOrdinal = image + kPaintDefinitionToOrdinalRva;
    if (definition > kMaxPaints || !CodeMatches(image, readOrdinal, ordinalEntry) ||
        !ReadPaintDefinition(image, race, definition))
        return false;
    using ReadOrdinal = unsigned (__stdcall *)(unsigned, unsigned);
    const unsigned candidate = reinterpret_cast<ReadOrdinal>(readOrdinal)(race, definition);
    PaintChoices choices = {};
    if (!ReadPaintChoices(image, race, HeroPaintKind::Legacy, candidate, &choices)) return false;
    const unsigned resolved = PaintAtOrdinal(choices, candidate);
    if (!resolved || RawDefinition(choices, resolved) != definition) return false;
    *ordinal = candidate;
    *object = resolved;
    return true;
}

bool ReadCompanionRace(unsigned image, DWORD uiThread, unsigned nativeItem, unsigned heroPbg,
                      unsigned* row, unsigned* race) {
    unsigned pbg = 0u;
    if (!heroPbg || !VerifiedUiThread(uiThread) || !VerifiedPaintLayout(image) ||
        !ReadHeroInventoryRow(image, nativeItem, row) || !ReadU32(*row, &pbg) || pbg != heroPbg)
        return false;
    *race = ReadPaintRace(image, reinterpret_cast<const void*>(*row));
    return *race < kUnknownRace;
}

bool HeroInventoryRowMatches(unsigned image, unsigned nativeItem, unsigned heroPbg, unsigned row) {
    unsigned current = 0u, pbg = 0u;
    return ReadHeroInventoryRow(image, nativeItem, &current) && current == row &&
        ReadU32(row, &pbg) && pbg == heroPbg;
}

bool CopyNativePaintName(unsigned image, unsigned paint, char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP]) {
    HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    const auto cstr = localizer ? GetProcAddress(localizer, "?c_str@LocString@@QBEPB_WXZ") : nullptr;
    unsigned imported = 0u;
    if (!cstr || !ReadU32(image + kLocStringTextIatRva, &imported) ||
        imported != reinterpret_cast<unsigned>(cstr) ||
        !native_memory::PageExecutableInImage(imported, reinterpret_cast<unsigned>(localizer)) ||
        !RangeReadable(paint, kPaintBytes)) return false;

    using PaintNameText = const wchar_t* (__thiscall *)(const void*);
    const auto* wide = reinterpret_cast<PaintNameText>(imported)(
        reinterpret_cast<const void*>(paint + kPaintNameOffset));
    const unsigned text = reinterpret_cast<unsigned>(wide);
    wchar_t copied[LSS_FROZEN_AI_PAINT_KEY_CAP];
    if (!native_memory::CopyWideString(text, copied, ARRAYSIZE(copied), false)) return false;
    const unsigned units = static_cast<unsigned>(wcslen(copied));
    if (!units || units >= ARRAYSIZE(copied)) return false;
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, copied, static_cast<int>(units),
                                          key, ARRAYSIZE(key) - 1u, nullptr, nullptr);
    if (!bytes) return false;
    key[bytes] = '\0';
    return true;
}

bool ReadPaintChapterKey(unsigned image, unsigned paint, char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP]) {
    unsigned registry = 0u;
    constexpr unsigned char lookupEntry[] = LSS_PREVIEW_PAINT_CHAPTER_LOOKUP_ENTRY_BYTES;
    const unsigned lookup = image + kChapterLookupRva;
    if (!CopyNativePaintName(image, paint, key) || !CodeMatches(image, lookup, lookupEntry) ||
        !ReadU32(image + kPaintRegistryRva, &registry) ||
        !RangeReadable(registry, kBasePaintListsOffset + 0x10u)) return false;
    const char* name = key;
    unsigned result = 0u;
    // Native chapter lookup takes EAX=name and one stack registry argument.
    __asm__ __volatile__(
        "movl %[fn], %%esi\n\t"
        "movl %[registry], %%ecx\n\t"
        "movl %[name], %%eax\n\t"
        "pushl %%ecx\n\t"
        "call *%%esi\n\t"
        "movl %%eax, %[result]\n\t"
        : [result] "=m" (result)
        : [fn] "m" (lookup), [registry] "m" (registry), [name] "m" (name)
        : "eax", "ecx", "edx", "esi", "memory", "cc");
    return result == paint;
}

// An ordinal is a fast hint. A named scheme can move when an authored paint
// is inserted, removed or renamed. Walk only the matching list on a miss.
template <typename ReadName>
NativePaintResolution FindSavedPaint(const PaintChoices& choices, const HeroPaint& saved, ReadName readName,
                                     unsigned* ordinal, unsigned* object) {
    *ordinal = saved.present ? saved.ordinal : 0u;
    *object = PaintAtOrdinal(choices, *ordinal);
    if (!saved.present || saved.scheme.kind == HeroPaintKind::Legacy) {
        if (!*object || (saved.present && RawDefinition(choices, *object) != saved.definition))
            return NativePaintResolution::Missing;
        return NativePaintResolution::Resolved;
    }
    char key[LSS_FROZEN_AI_PAINT_KEY_CAP] = {};
    if (*object && readName(*object, key) && strcmp(key, saved.scheme.key) == 0)
        return NativePaintResolution::Resolved;
    unsigned accepted = choices.first;
    bool complete = true;
    for (unsigned row = choices.rows.begin; row < choices.rows.end; row += kPaintBytes) {
        if (choices.accepts && !choices.accepts(reinterpret_cast<const void*>(row))) continue;
        if (!readName(row, key)) complete = false;
        else if (strcmp(key, saved.scheme.key) == 0) {
            *ordinal = accepted;
            *object = row;
            return NativePaintResolution::Resolved;
        }
        ++accepted;
    }
    return complete ? NativePaintResolution::Missing : NativePaintResolution::Unavailable;
}

bool ReadSelectedPaintScheme(unsigned image, const PaintChoices& choices, unsigned paint, HeroPaintScheme* scheme) {
    scheme->kind = choices.accepts ? HeroPaintKind::Stock : HeroPaintKind::Authored;
    const auto readKey = choices.accepts ? ReadPaintChapterKey : CopyNativePaintName;
    return readKey(image, paint, scheme->key);
}

template <size_t N>
bool CopyNativePaintField(unsigned address, char (&field)[N]) {
    if (!RangeReadable(address, N)) return false;
    const char* text = reinterpret_cast<const char*>(address);
    const char* end = static_cast<const char*>(memchr(text, '\0', N));
    if (!end) return false;
    memcpy(field, text, static_cast<size_t>(end - text) + 1u);
    return true;
}

bool ReadPaintAppearance(unsigned image, const HeroPaint& identity, unsigned paint,
                                  char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                  LssArmyPainterPalette* palette) {
    unsigned registry = 0u;
    NativeVector authored;
    if (!ReadU32(image + kPaintRegistryRva, &registry) ||
        !RangeReadable(registry, kBasePaintListsOffset + 0x10u) ||
        !ReadRacePaintList(registry + kBasePaintListsOffset, identity.race, &authored, true))
        return false;
    if (identity.definition >= authored.Bytes() / kPaintBytes)
        return ReadPaintChapterKey(image, paint, key);
    if (!palette || paint != authored.begin + identity.definition * kPaintBytes ||
        !CopyNativePaintName(image, paint, key)) return false;

    // Same layout the stock Player_GetTeamColourName uses to build the SCAR table.
    constexpr unsigned materialStride = 0x84u;
    NativeVector materials;
    if (!ReadVector(registry + 0x1Cu, materialStride, kMaxPaints, &materials)) return false;
    LssArmyPainterPalette selected = {};
    selected.present = 1u;
    char (*channels[])[64] = { &selected.primary, &selected.secondary, &selected.tint, &selected.extra };
    for (unsigned i = 0; i < ARRAYSIZE(channels); ++i) {
        unsigned material = 0u;
        if (!ReadU32(paint + i * sizeof(unsigned), &material) || material >= materials.Bytes() / materialStride ||
            !CopyNativePaintField(materials.begin + material * materialStride + 0x40u, *channels[i]))
            return false;
    }
    if (!ReadU32(paint + 0x10u, &selected.pattern) ||
        !CopyNativePaintField(paint + 0x14u, selected.badge) ||
        !LssArmyPainterPaletteValid(selected)) return false;
    *palette = selected;
    return true;
}

bool SameNativePaintName(unsigned image, unsigned panelName, unsigned registryName) {
    HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    const unsigned module = reinterpret_cast<unsigned>(localizer);
    const auto assign = localizer ? GetProcAddress(localizer, "??4LocString@@QAEAAV0@ABV0@@Z") : nullptr;
    const unsigned address = reinterpret_cast<unsigned>(assign);
    unsigned imported = 0u;
    constexpr unsigned char loadSource[] = {0x8B, 0x44, 0x24, 0x04, 0x53, 0x8B, 0x58, 0x04};
    constexpr unsigned char shareSource[] = {0x8B, 0x7E, 0x04, 0x85, 0xFF, 0x89, 0x5E, 0x04};
    if (!address || address > UINT_MAX - 0x16u - sizeof(shareSource) ||
        module > UINT_MAX - kLocStringVtableRva ||
        !ReadU32(image + kLocStringAssignIatRva, &imported) || imported != address ||
        !CodeMatches(module, address, loadSource) || !CodeMatches(module, address + 0x16u, shareSource))
        return false;

    // Native paint assignment shares the ref-counted string backing object.
    // Compare that identity directly without constructing or copying a LocString.
    const auto* panel = reinterpret_cast<const unsigned*>(panelName);
    const auto* registry = reinterpret_cast<const unsigned*>(registryName);
    const unsigned impl = registry[1];
    unsigned text = 0u, references = 0u;
    return panel[0] == module + kLocStringVtableRva && registry[0] == panel[0] &&
        panel[1] == impl && RangeReadable(impl, 12u) &&
        ReadU32(impl, &text) && RangeReadable(text, sizeof(wchar_t)) &&
        ReadU32(impl + 4u, &references) && references && references < 0x7FFFFFFFu;
}

bool SameNativePaint(unsigned image, unsigned current, unsigned definition) {
    if (!RangeReadable(current, kPaintBytes) || !RangeReadable(definition, kPaintBytes) ||
        (current >= definition ? current - definition : definition - current) < kPaintBytes) return false;

    const auto* panel = reinterpret_cast<const unsigned char*>(current);
    const auto* registry = reinterpret_cast<const unsigned char*>(definition);
    NativeVector panelMaterials, registryMaterials;
    // Compare the fields copied by 4893FB, including the deep-copied indices.
    return memcmp(panel, registry, kPaintNameOffset) == 0 &&
        *reinterpret_cast<const unsigned*>(panel + 0x11Cu) == *reinterpret_cast<const unsigned*>(registry + 0x11Cu) &&
        panel[0x12Cu] == registry[0x12Cu] &&
        ReadVector(current + kMaterialIndicesOffset, sizeof(unsigned), kMaxPaints, &panelMaterials) &&
        ReadVector(definition + kMaterialIndicesOffset, sizeof(unsigned), kMaxPaints, &registryMaterials) &&
        panelMaterials.Bytes() == registryMaterials.Bytes() &&
        (!panelMaterials.Bytes() || memcmp(reinterpret_cast<const void*>(panelMaterials.begin),
                                          reinterpret_cast<const void*>(registryMaterials.begin),
                                          panelMaterials.Bytes()) == 0) &&
        SameNativePaintName(image, current + kPaintNameOffset, definition + kPaintNameOffset);
}

} // namespace

bool ReadNativeLastStandHeroPreviewPaint(unsigned image, DWORD uiThread,
                                         const NativeHeroMovieView& view, const void** paint) {
    return ReadNativeLastStandHeroPreviewPaintIdentity(image, uiThread, view, nullptr, paint);
}

bool ReadNativeLastStandHeroPreviewPaintIdentity(unsigned image, DWORD uiThread,
                                                 const NativeHeroMovieView& view,
                                                 HeroPaint* identity, const void** paint) {
    if (identity) *identity = {};
    if (!paint) return false;
    *paint = nullptr;
    if (!uiThread || GetCurrentThreadId() != uiThread ||
        !VerifiedPaintReadLayout(image) || !HeroMovieMatches(image, view)) return false;

    unsigned row = 0u, race = 0u, definition = 0u;
    if (!ReadHeroInventoryRow(image, view.nativeItem, &row) ||
        !ReadPaintChoice(image, view, &race, &definition)) return false;

    // Same native lookup as 489B49, with its indexed row checked above.
    if (ReadPaintRace(image, reinterpret_cast<const void*>(row)) != race ||
        !HeroMovieMatches(image, view)) return false;

    unsigned currentRow = 0u, currentRace = 0u, currentDefinition = 0u;
    if (!ReadHeroInventoryRow(image, view.nativeItem, &currentRow) || currentRow != row ||
        !ReadPaintChoice(image, view, &currentRace, &currentDefinition) ||
        currentRace != race || currentDefinition != definition) return false;

    const unsigned object = ReadPaintDefinition(image, race, definition);
    const unsigned panel = reinterpret_cast<unsigned>(view.panel);
    if (!object || !SameNativePaint(image, panel + kPanelPaintOffset, object)) return false;

    if (identity) {
        unsigned ordinal = 0u, target = 0u;
        if (!ResolvePaintDefinitionOrdinal(image, race, definition, &ordinal, &target) || target != object)
            return false;
        *identity = {true, race, ordinal, definition, CONFIG_VALID, {}};
    }
    *paint = reinterpret_cast<const void*>(object);
    return true;
}

bool CaptureNativeLastStandHostPaint(unsigned image, DWORD uiThread, const void* panel) {
    NativeHeroMovieView view = {};
    if (!VerifiedUiThread(uiThread) || !ReadCurrentNativeHeroSelection(image, &view) ||
        view.panel != panel || !IsLocalNativeHeroMemberRow(image, view.memberRow)) return false;
    hostPaint = {};
    HostPaintSelection selected = {};
    HeroPaint identity = {};
    const void* paint = nullptr;
    unsigned row = 0u;
    if (!ReadCurrentNativeLastStandLobbyMovie(image, &selected.lobby) || selected.lobby.form != view.lobby ||
        !ReadNativeLastStandHeroPreviewPaintIdentity(image, uiThread, view, &identity, &paint) ||
        !ReadHeroInventoryRow(image, view.nativeItem, &row) || !ReadU32(row, &selected.heroPbg) ||
        !ReadPaintAppearance(image, identity, reinterpret_cast<unsigned>(paint), selected.chapter, &selected.palette) ||
        !HeroMovieMatches(image, view) || !HeroInventoryRowMatches(image, view.nativeItem, selected.heroPbg, row))
        return false;
    hostPaint = selected;
    return true;
}

bool ReadNativeLastStandHostPaintChapter(unsigned image, DWORD uiThread,
                                        const NativeLastStandLobbyMovie& lobby,
                                        const NativeLastStandHostLoadout& host,
                                        char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                        LssArmyPainterPalette* palette) {
    key[0] = '\0';
    if (palette) *palette = {};
    NativeLastStandLobbyMovie currentLobby = {};
    NativeLastStandHostLoadout currentHost = {};
    if (!VerifiedUiThread(uiThread) || !host.heroPbg ||
        !ReadCurrentNativeLastStandLobbyMovie(image, &currentLobby) || currentLobby != lobby ||
        !ReadNativeLastStandHostLoadout(image, &currentHost) || !(currentHost == host)) {
        return false;
    }
    if (hostPaint.chapter[0] && hostPaint.lobby == lobby && hostPaint.heroPbg == host.heroPbg) {
        if (hostPaint.palette.present && !palette) return false;
        memcpy(key, hostPaint.chapter, sizeof(key));
        if (palette) *palette = hostPaint.palette;
        return true;
    }
    if (!VerifiedPaintLayout(image)) return false;
    unsigned row = 0u;
    for (unsigned choice = 0u; choice < kNativeHeroSelectorCapacity; ++choice) {
        unsigned candidate = 0u, pbg = 0u;
        if (!ReadHeroInventoryRow(image, choice, &candidate)) break;
        if (ReadU32(candidate, &pbg) && pbg == host.heroPbg) {
            row = candidate;
            break;
        }
    }
    if (!row) return false;
    const unsigned race = ReadPaintRace(image, reinterpret_cast<const void*>(row));
    unsigned definition = 0u;
    if (!ReadNativeSavedRacePaintDefinition(image, race, &definition)) return false;
    const unsigned object = ReadPaintDefinition(image, race, definition);
    return object != 0u && ReadPaintAppearance(image, {true, race, 0u, definition, CONFIG_VALID, {}},
                                               object, key, palette);
}

bool ReadNativeCompanionPaint(unsigned image, DWORD uiThread, unsigned nativeItem, unsigned heroPbg,
                              unsigned ordinal, HeroPaint* identity, const void** definition) {
    if (!identity || !definition) return false;
    *identity = {};
    *definition = nullptr;
    if (ordinal > kMaxPaints) return false;
    unsigned row = 0u, race = 0u;
    PaintChoices choices = {};
    if (!ReadCompanionRace(image, uiThread, nativeItem, heroPbg, &row, &race) ||
        !ReadPaintChoices(image, race, HeroPaintKind::Legacy, ordinal, &choices)) return false;
    const unsigned paint = PaintAtOrdinal(choices, ordinal);
    if (!paint || RawDefinition(choices, paint) > kMaxPaints) return false;
    HeroPaint selected = {true, race, ordinal, RawDefinition(choices, paint), CONFIG_VALID, {}};
    if (!ReadSelectedPaintScheme(image, choices, paint, &selected.scheme) ||
        !HeroInventoryRowMatches(image, nativeItem, heroPbg, row)) return false;
    *identity = selected;
    *definition = reinterpret_cast<const void*>(paint);
    return true;
}

NativePaintResolution ResolveNativeCompanionPaint(unsigned image, DWORD uiThread, unsigned nativeItem,
                                                  unsigned heroPbg, const HeroPaint& saved,
                                                  HeroPaint* current, const void** definition) {
    if (!current || !definition) return NativePaintResolution::Unavailable;
    *definition = nullptr;
    unsigned row = 0u, race = 0u;
    if (!ReadCompanionRace(image, uiThread, nativeItem, heroPbg, &row, &race))
        return NativePaintResolution::Unavailable;
    if (saved.present && !ValidHeroPaintScheme(saved.scheme)) return NativePaintResolution::Unavailable;
    if (saved.present && saved.race != race) return NativePaintResolution::Missing;
    PaintChoices choices = {};
    const HeroPaintKind kind = saved.present ? saved.scheme.kind : HeroPaintKind::Legacy;
    if (!ReadPaintChoices(image, race, kind, saved.present ? saved.ordinal : 0u, &choices))
        return NativePaintResolution::Unavailable;
    unsigned ordinal = 0u, paint = 0u;
    const auto result = FindSavedPaint(choices, saved,
        [image](unsigned object, char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP]) {
            return CopyNativePaintName(image, object, key);
        }, &ordinal, &paint);
    if (result != NativePaintResolution::Resolved) {
        return HeroInventoryRowMatches(image, nativeItem, heroPbg, row) ? result : NativePaintResolution::Unavailable;
    }
    const unsigned raw = RawDefinition(choices, paint);
    if (ordinal > kMaxPaints || raw > kMaxPaints) return NativePaintResolution::Unavailable;
    HeroPaint selected = {true, race, ordinal, raw, CONFIG_VALID, {}};
    if (kind != HeroPaintKind::Legacy) selected.scheme = saved.scheme;
    else if (!ReadSelectedPaintScheme(image, choices, paint, &selected.scheme)) return NativePaintResolution::Unavailable;
    if (!HeroInventoryRowMatches(image, nativeItem, heroPbg, row)) return NativePaintResolution::Unavailable;
    *current = selected;
    *definition = reinterpret_cast<const void*>(paint);
    return NativePaintResolution::Resolved;
}

bool ResolveFinalStandCompanionPaintChapter(unsigned image, DWORD uiThread, unsigned nativeItem,
                                            unsigned heroPbg, const HeroPaint& saved,
                                            char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                            LssArmyPainterPalette* palette, HeroPaint* resolved,
                                            NativePaintResolution* status) {
    HeroPaint current = {};
    const void* paint = nullptr;
    auto result = ResolveNativeCompanionPaint(image, uiThread, nativeItem, heroPbg, saved, &current, &paint);
    if (palette) *palette = {};
    if (result == NativePaintResolution::Resolved &&
        !ReadPaintAppearance(image, current, reinterpret_cast<unsigned>(paint), key, palette))
        result = NativePaintResolution::Unavailable;
    if (status) *status = result;
    if (result != NativePaintResolution::Resolved) {
        key[0] = '\0';
        if (resolved) *resolved = {};
        return false;
    }
    if (resolved) *resolved = current;
    return true;
}

bool ResolveNativeRandomCompanionPaintChapter(unsigned image, DWORD uiThread, unsigned nativeItem,
                                              unsigned heroPbg, unsigned seed, unsigned paintDraw,
                                              char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                              HeroPaint* identity) {
    key[0] = '\0';
    if (identity) *identity = {};
    unsigned heroRow = 0u, race = 0u, registry = 0u;
    if (!ReadCompanionRace(image, uiThread, nativeItem, heroPbg, &heroRow, &race) ||
        !ReadU32(image + kPaintRegistryRva, &registry) ||
        !RangeReadable(registry, kBasePaintListsOffset + 0x10u)) return false;

    // Race defaults exclude the base list, which can contain player-authored paints.
    NativeVector base, defaults;
    const auto accepts = ReadRacePaintDefaults(image, registry, race, &defaults);
    if (!accepts) return false;
    if (identity && !ReadRacePaintList(registry + kBasePaintListsOffset, race, &base, true)) return false;
    unsigned count = 0u;
    for (unsigned row = defaults.begin; row < defaults.end; row += kPaintBytes)
        if (accepts(reinterpret_cast<const void*>(row))) ++count;
    if (!count) return false;

    const unsigned baseCount = identity ? base.Bytes() / kPaintBytes : 0u;
    if (identity && (baseCount > kMaxPaints || count - 1u > kMaxPaints - baseCount)) return false;

    unsigned choice = MatchRuntime::Draw(seed, paintDraw, count);
    unsigned accepted = 0u;
    for (unsigned row = defaults.begin; row < defaults.end; row += kPaintBytes) {
        if (!accepts(reinterpret_cast<const void*>(row))) continue;
        if (accepted != choice) {
            ++accepted;
            continue;
        }
        const unsigned rawIndex = (row - defaults.begin) / kPaintBytes;
        if (identity && rawIndex > kMaxPaints - baseCount) return false;
        if (ReadPaintChapterKey(image, row, key) &&
            HeroInventoryRowMatches(image, nativeItem, heroPbg, heroRow) &&
            LssFrozenAiPaintKeySafeV1(key)) {
            if (identity) *identity = {true, race, baseCount + accepted, baseCount + rawIndex, CONFIG_VALID, {}};
            return true;
        }
        key[0] = '\0';
        return false;
    }
    return false;
}

bool BindNativeCompanionPaintDropdown(unsigned image, const NativeCompanionHeroOwner& owner,
                                      const NativeHeroMovieView& view, void* context,
                                      NativeCompanionPaintSelection select) {
    PaintDropdown dropdown;
    NativeHeroMovieView current;
    if (!owner.token || !context || !select || !VerifiedUiThread(owner.uiThread) ||
        view.lobby != owner.lobby.form || !VerifiedPaintLayout(image) || !PaintDropdownAbiMatches(image) ||
        !ReadCurrentNativeHeroMovie(image, &current) || !(current == view) ||
        !ReadPaintDropdown(image, view, &dropdown)) return false;
    unsigned receiver = 0u, callback = 0u;
    const unsigned slot = dropdown.rowsOwner + 0x08u;
    const unsigned replacement = reinterpret_cast<unsigned>(&SelectCompanionPaint);
    if (!ReadU32(dropdown.rowsOwner + 0x04u, &receiver) || receiver != dropdown.address ||
        !ReadU32(slot, &callback)) return false;
    if (binding.select)
        return binding.image == image && SameOwner(binding.owner, owner) && binding.panel == view.panel &&
            binding.rowsOwner == dropdown.rowsOwner && binding.context == context &&
            binding.select == select && callback == replacement;
    if (callback != image + kPaintSelectionRva) return false;

    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&SelectCompanionPaint), &module)) return false;
    binding = {image, owner, view.panel, dropdown.address, dropdown.rowsOwner, context, select};
    if (TryReplacePaintCallback(slot, callback, replacement)) return true;
    binding = {};
    return false;
}

bool UnbindNativeCompanionPaintDropdown(unsigned image, const NativeCompanionHeroOwner& owner) {
    if (!binding.select) return true;
    if (binding.image != image || !SameOwner(binding.owner, owner) || !VerifiedUiThread(owner.uiThread))
        return false;
    unsigned dropdownOwner = 0u, receiver = 0u, callback = 0u;
    const unsigned slot = binding.rowsOwner + 0x08u;
    if (IsInitializedNativeHeroMoviePanel(image, binding.panel) &&
        ReadU32(binding.dropdown, &dropdownOwner) && dropdownOwner == binding.rowsOwner) {
        if (!ReadU32(binding.rowsOwner + 0x04u, &receiver) || receiver != binding.dropdown ||
            !ReadU32(slot, &callback) ||
            (callback != image + kPaintSelectionRva &&
             !TryReplacePaintCallback(slot, reinterpret_cast<unsigned>(&SelectCompanionPaint),
                                      image + kPaintSelectionRva))) return false;
    }
    binding = {};
    return true;
}

bool ShowNativeCompanionPaintDropdown(unsigned image, const NativeCompanionHeroOwner& owner,
                                      const NativeHeroMovieView& view, const HeroPaint& paint) {
    PaintDropdown dropdown;
    unsigned row = 0u, callback = 0u;
    return paint.present && binding.image == image && SameOwner(binding.owner, owner) && binding.panel == view.panel &&
        VerifiedUiThread(owner.uiThread) && PaintDropdownAbiMatches(image) && HeroMovieMatches(image, view) &&
        ReadPaintDropdown(image, view, &dropdown) && dropdown.rowsOwner == binding.rowsOwner && dropdown.race == paint.race &&
        ReadU32(dropdown.rowsOwner + 8u, &callback) && callback == reinterpret_cast<unsigned>(&SelectCompanionPaint) &&
        FindPaintDropdownRow(dropdown, paint.ordinal, &row) && SetPaintDropdownRow(image, view, dropdown, row);
}

bool RestoreNativeCompanionPaintPreview(unsigned image, const NativeCompanionHeroOwner& owner,
                                        const NativeHeroMovieView& view) {
    if (binding.image != image || !SameOwner(binding.owner, owner) || binding.panel != view.panel ||
        !VerifiedUiThread(owner.uiThread) || !VerifiedPaintLayout(image) || !HeroMovieMatches(image, view))
        return false;
    unsigned race = 0u, definition = 0u, ordinal = 0u, target = 0u;
    if (!ReadPaintChoice(image, view, &race, &definition) ||
        !ResolvePaintDefinitionOrdinal(image, race, definition, &ordinal, &target)) return false;

    const unsigned panel = reinterpret_cast<unsigned>(view.panel);
    if (!SameNativePaint(image, panel + kPanelPaintOffset, target)) {
        using Draw = void (__thiscall *)(void*, const void*);
        reinterpret_cast<Draw>(image + kPreviewRva)(view.panel, reinterpret_cast<const void*>(target));
    }
    return HeroMovieMatches(image, view) && SameNativePaint(image, panel + kPanelPaintOffset, target) &&
        ShowNativeCompanionPaintDropdown(image, owner, view, {true, race, ordinal, definition, CONFIG_VALID, {}});
}

bool ApplyNativeLastStandRendererPreviewPaint(unsigned image, DWORD uiThread,
                                              unsigned renderer, const void* paint) {
    const unsigned source = reinterpret_cast<unsigned>(paint);
    if (!VerifiedUiThread(uiThread) || !VerifiedPaintLayout(image) ||
        !RangeReadable(renderer, kRendererPaintOffset + kPaintBytes) || !RangeReadable(source, kPaintBytes))
        return false;
    const unsigned destination = renderer + kRendererPaintOffset;
    if ((destination >= source ? destination - source : source - destination) < kPaintBytes) return false;
    constexpr unsigned char assignEntry[] = LSS_PREVIEW_RENDERER_PAINT_ASSIGNMENT_BYTES;
    constexpr unsigned char materialsEntry[] = LSS_PREVIEW_RENDERER_PAINT_MATERIAL_ENTRY_BYTES;
    const unsigned assign = image + kRendererPaintAssignRva;
    const unsigned materials = image + kRendererPaintMaterialsRva;
    NativeVector parts;
    if (!CodeMatches(image, assign, assignEntry) || !CodeMatches(image, materials, materialsEntry) ||
        !ReadVector(renderer + kRendererPartsOffset, sizeof(unsigned), 0x100u, &parts) || !parts.Bytes())
        return false;
    for (unsigned slot = parts.begin; slot < parts.end; slot += sizeof(unsigned)) {
        unsigned part = 0u, entity = 0u;
        if (!ReadU32(slot, &part) || !RangeReadable(part, 0x18u) ||
            !ReadU32(part, &entity) || !RangeReadable(entity, sizeof(unsigned))) return false;
    }

    // Both calls use the renderer's own scene. Native assignment deep-copies
    // the definition, and per-part material updates consume the resulting copy.
    __asm__ __volatile__(
        "movl %[fn], %%edx\n\t"
        "movl %[paint], %%ecx\n\t"
        "movl %[renderer], %%eax\n\t"
        "pushl %%ecx\n\t"
        "call *%%edx\n\t"
        :
        : [fn] "m" (assign), [paint] "m" (source), [renderer] "m" (renderer)
        : "eax", "ecx", "edx", "memory", "cc");
    const unsigned count = parts.Bytes() / sizeof(unsigned);
    for (unsigned index = 0u; index < count; ++index) {
        NativeVector after;
        if (!ReadVector(renderer + kRendererPartsOffset, sizeof(unsigned), 0x100u, &after) ||
            after.begin != parts.begin || after.end != parts.end) return false;
        __asm__ __volatile__(
            "movl %[fn], %%edx\n\t"
            "movl %[renderer], %%eax\n\t"
            "movl %[index], %%ecx\n\t"
            "pushl %%eax\n\t"
            "call *%%edx\n\t"
            :
            : [fn] "m" (materials), [renderer] "m" (renderer), [index] "m" (index)
            : "eax", "ecx", "edx", "memory", "cc");
    }
    return SameNativePaint(image, destination, source);
}

} // namespace lss::dow2
