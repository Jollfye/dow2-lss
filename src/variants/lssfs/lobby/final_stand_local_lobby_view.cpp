#include "final_stand_local_lobby_view.h"

#include "../wargear/final_stand_host_equipment.h"
#include "../wargear/final_stand_party_wargear.h"
#include "../hero_selection/roster/final_stand_roster.h"
#include "../../../core/model/heroes/hero_rank_art.h"
#include "../../../core/network/party_sync_protocol.h"
#include "../../../adapters/dow2/ui/lobby/party/lobby_party_resources.h"
#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../adapters/dow2/ui/lobby/controls/last_stand_lobby_view.h"
#include "../../../adapters/dow2/ui/localization/native_localizer_import.h"
#include "../../../ui/lobby/lobby_text_catalog.h"
#include <cstring>
#include <cstdio>
#include <cwchar>

namespace lss::final_stand {
namespace {

using MovieValue = dow2::NativeLastStandMovieValue;

constexpr unsigned kModeControl = 1u;
constexpr unsigned kKindControl[] = {2u, 3u};
constexpr unsigned kLevelControl[] = {4u, 5u};
constexpr unsigned kHostLevelFormatCapacity = 0x100u;
constexpr unsigned kLocalMapPromptId = 65002001u;
constexpr unsigned kLocalSlotKindIds[] = {65002002u, 65002003u, 65002004u, 65002005u};
constexpr unsigned kFirstLocalCompanionHintId = 65002006u;
constexpr unsigned kLocalCompanionHintCount = 5u;
constexpr unsigned kLocalStartTooltipId = 65002011u;
constexpr unsigned kStartTextId = 508000u;
constexpr unsigned kLobbyTextCapacity = 256u;
static_assert(LSS_MODE_VANILLA == 0 && LSS_MODE_SOLO == 1 && LSS_MODE_AI == 2);
static_assert(ARRAYSIZE(kLocalSlotKindIds) + 1u == lss::ui::kSlotItemCount);

template<typename Function>
Function LocalizerImport(unsigned image, HMODULE module, unsigned rva, const char* name) {
    using namespace dow2::native_memory;
    unsigned target = 0u;
    if (!image || !module || image > UINT_MAX - rva - sizeof(target) || !ReadU32(image + rva, &target))
        return nullptr;
    const FARPROC native = GetProcAddress(module, name);
    return native && reinterpret_cast<ULONG_PTR>(native) == target &&
        PageExecutableInImage(target, reinterpret_cast<unsigned>(module)) ? reinterpret_cast<Function>(target) : nullptr;
}

struct LocalLobbyText {
    wchar_t kind[ARRAYSIZE(kLocalSlotKindIds)][kLobbyTextCapacity];
    wchar_t prompt[kLobbyTextCapacity];
    wchar_t start[kLobbyTextCapacity];
    wchar_t startTooltip[kLobbyTextCapacity];
    wchar_t companionHints[kLocalCompanionHintCount][kLobbyTextCapacity];
};

bool FormatHostLevel(unsigned image, unsigned level, wchar_t (&text)[kHostLevelFormatCapacity]) {
    // The native party data row uses this Localizer call for "Level %1RANK%".
    constexpr unsigned callRva = 0x0008FBABu;
    constexpr unsigned slotRva = 0x00B87524u;
    constexpr int levelTextId = 9122797;
    using namespace dow2::native_memory;
    if (!image || image > UINT_MAX - slotRva - sizeof(unsigned)) return false;
    const unsigned slot = image + slotRva;
    const unsigned entry = image + callRva;
    if (!PageExecutableInImage(entry, image) || !PageCovers(entry, 6u)) return false;
    const auto* call = reinterpret_cast<const unsigned char*>(entry);
    if (call[0] != 0xFFu || call[1] != 0x15u) return false;
    unsigned operand = 0u;
    std::memcpy(&operand, call + 2u, sizeof(operand));
    if (operand != slot) return false;

    const HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    using FormatText = bool (__stdcall *)(wchar_t*, unsigned, int, int);
    const auto format = LocalizerImport<FormatText>(image, localizer, slotRva, "?FormatText@Localizer@@SG_NPA_WIHH@Z");
    return format && format(text, kHostLevelFormatCapacity, levelTextId, static_cast<int>(level)) &&
        text[0] && std::wmemchr(text, L'\0', kHostLevelFormatCapacity);
}

unsigned ItemForKind(LssSlotKindV1 kind) {
    if (kind == LSS_SLOT_UNKNOWN) return 0u;
    for (unsigned item = 1u; item < lss::ui::kSlotItemCount; ++item) {
        if (lss::ui::CompanionKindFromItem(item) == kind) return item;
    }
    return 0u;
}

struct LobbyMovie {
    unsigned imageBase;
    const dow2::NativeLastStandLobbyMovie& owner;

    template<unsigned Count>
    bool Invoke(const char* receiver, const MovieValue (&args)[Count]) const {
        return dow2::InvokeNativeLastStandLobbyMovie(imageBase, owner, receiver, args, Count);
    }

    bool Select(unsigned control, unsigned item) const {
        return dow2::SelectNativeLastStandLobbyDropDown(imageBase, owner, control, item);
    }

    bool SetVisible(unsigned control, bool visible) const {
        return dow2::SetNativeLastStandLobbyDropDownVisible(imageBase, owner, control, visible);
    }
};

bool PopulateCompanionLists(const LobbyMovie& movie, unsigned slot, const LocalLobbyText& text) {
    dow2::LobbyDropdownOption kinds[lss::ui::kSlotItemCount] = {
        {lss::ui::kSlotKindCaptions[slot], false}
    };
    for (unsigned item = 1u; item < lss::ui::kSlotItemCount; ++item) {
        const unsigned label = item - 1u;
        const wchar_t* caption = lss::ui::kSlotKindLabels[label];
        if (text.kind[label][0]) caption = text.kind[label];
        kinds[item] = {caption, true};
    }
    wchar_t levelTexts[lss::ui::kSlotLevelItemCount][64] = {};
    dow2::LobbyDropdownOption levels[lss::ui::kSlotLevelItemCount] = {};
    for (unsigned item = 0u; item < lss::ui::kSlotLevelItemCount; ++item) {
        (void)FormatFinalStandLevelLabel(movie.imageBase, item + 1u, levelTexts[item], ARRAYSIZE(levelTexts[item]));
        levels[item] = {levelTexts[item], true};
    }
    return dow2::PopulateNativeLastStandLobbyDropDown(movie.imageBase, movie.owner, kKindControl[slot], L"",
                                                      kinds, ARRAYSIZE(kinds)) &&
        dow2::PopulateNativeLastStandLobbyDropDown(movie.imageBase, movie.owner, kLevelControl[slot], L"",
                                                   levels, ARRAYSIZE(levels));
}

lss::ui::LobbyTextCatalog g_fsInviteLinkCatalog = {};
bool g_fsInviteLinkInitialized = false;
bool g_fsInviteLinkLocalized = false;

bool CopyFsCatalogText(void* context, unsigned id, wchar_t* out, unsigned capacity) {
    return static_cast<const dow2::NativeLocalizer*>(context)->Copy(id, out, capacity);
}

void EnsureFsInviteCatalogBase() {
    if (!g_fsInviteLinkInitialized) {
        g_fsInviteLinkCatalog.SetInviteLinkBaseId(lss::ui::kLssFsInviteLinkTextBaseId);
        g_fsInviteLinkInitialized = true;
    }
}

} // namespace

bool ConfigureLocalLobbyView(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                             bool soloReady, bool aiReady, bool populateForGuest) {
    const LobbyMovie movie = {imageBase, lobby};
    if (!SetLocalLobbyStartEnabled(imageBase, lobby, false) || !HideLocalLobbySlots(imageBase, lobby))
        return false;
    LocalLobbyText text = {};
    if (soloReady || aiReady || populateForGuest) {
        const auto localizer = dow2::BindNativeLocalizer(imageBase);
        localizer.Copy(kLocalMapPromptId, text.prompt, kLobbyTextCapacity);
        localizer.Copy(kStartTextId, text.start, kLobbyTextCapacity);
        localizer.Copy(kLocalStartTooltipId, text.startTooltip, kLobbyTextCapacity);
        MovieValue labels[3u + kLocalCompanionHintCount] = {
            MovieValue::Text(text.prompt), MovieValue::Text(text.start), MovieValue::Text(text.startTooltip)
        };
        for (unsigned i = 0u; i < kLocalCompanionHintCount; ++i) {
            if (aiReady || populateForGuest) {
                localizer.Copy(kFirstLocalCompanionHintId + i, text.companionHints[i], kLobbyTextCapacity);
            }
            labels[3u + i] = MovieValue::Text(text.companionHints[i]);
        }
        if (!movie.Invoke("Receive_SetLssFsLocalLobbyText", labels)) return false;
        if (aiReady || populateForGuest) {
            for (unsigned i = 0u; i < ARRAYSIZE(kLocalSlotKindIds); ++i)
                localizer.Copy(kLocalSlotKindIds[i], text.kind[i], kLobbyTextCapacity);
            if (!PopulateCompanionLists(movie, 0u, text) || !PopulateCompanionLists(movie, 1u, text)) return false;
        }
    }

    const dow2::LobbyDropdownOption modes[] = {
        {L"FINAL STAND", true},
        {L"SOLO", soloReady},
        {L"AI", aiReady},
    };
    return dow2::PopulateNativeLastStandLobbyDropDown(imageBase, lobby, kModeControl, L"",
                                                      modes, ARRAYSIZE(modes));
}

bool ShowLocalLobbyMode(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                       LssGlobalModeV1 mode) {
    if (mode != LSS_MODE_VANILLA && mode != LSS_MODE_SOLO && mode != LSS_MODE_AI) return false;
    if (mode != LSS_MODE_AI && !HideLocalLobbySlots(imageBase, lobby)) return false;
    return LobbyMovie{imageBase, lobby}.Select(kModeControl, static_cast<unsigned>(mode));
}

bool HideLocalLobbySlots(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby) {
    const LobbyMovie movie = {imageBase, lobby};
    bool hidden = true;
    for (unsigned slot = 0u; slot < ARRAYSIZE(kKindControl); ++slot) {
        hidden = movie.SetVisible(kKindControl[slot], false) && hidden;
        hidden = movie.SetVisible(kLevelControl[slot], false) && hidden;
    }
    return hidden;
}

bool ShowLocalLobbySlot(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                        unsigned slot, LssSlotKindV1 kind, unsigned level) {
    if (slot >= ARRAYSIZE(kKindControl)) return false;
    const unsigned item = ItemForKind(kind);
    if (!item) return false;
    const bool hasLevel = kind == LSS_SLOT_AI_RANDOM || (kind == LSS_SLOT_AI_CUSTOM && level);
    if (hasLevel && (level == 0u || level > lss::ui::kSlotLevelMax)) return false;

    const LobbyMovie movie = {imageBase, lobby};
    return movie.Select(kKindControl[slot], item) &&
        (!hasLevel || movie.Select(kLevelControl[slot], level - 1u)) &&
        movie.SetVisible(kLevelControl[slot], hasLevel) &&
        movie.SetVisible(kKindControl[slot], true);
}

bool ShowLocalLobbyParty(unsigned imageBase, unsigned partyForm, LssGlobalModeV1 mode,
                        LssSlotKindV1 first, LssSlotKindV1 second, bool swapCaptions) {
    // OPEN restores the native party invite / joined human card in SWF.
    const auto cardItem = [](LssSlotKindV1 kind) { return ItemForKind(kind); };
    const wchar_t* caption1 = swapCaptions ? lss::ui::kSlotKindCaptions[1] : lss::ui::kSlotKindCaptions[0];
    const wchar_t* caption2 = swapCaptions ? lss::ui::kSlotKindCaptions[0] : lss::ui::kSlotKindCaptions[1];
    constexpr double glyphScale = 100.0 * lobby::kRandomWargearGlyphSize / lobby::kRandomWargearGlyphSourceSize;
    const MovieValue args[] = {
        MovieValue::Number(static_cast<unsigned>(mode)),
        MovieValue::Number(cardItem(first)), MovieValue::Number(cardItem(second)),
        MovieValue::Text(caption1), MovieValue::Text(caption2),
        MovieValue::Text(lobby::kNeutralHeroPortraitUri), MovieValue::Text(lobby::kRandomWargearFrameUri),
        MovieValue::Number(lobby::kRandomWargearGlyphInset), MovieValue::Number(glyphScale)
    };
    return dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_LssFsShowLocalParty",
                                                args, ARRAYSIZE(args));
}

bool ShowLocalHostLevel(unsigned imageBase, unsigned partyForm, unsigned level) {
    if (!partyForm || dow2::ReadCurrentNativeLastStandPartyForm(imageBase) != partyForm) return false;
    wchar_t text[kHostLevelFormatCapacity] = {};
    const bool formatted = !level || (level <= lss::ui::kSlotLevelMax && FormatHostLevel(imageBase, level, text));
    const MovieValue args[] = {MovieValue::Text(formatted ? text : L"")};
    const bool shown = dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_LssFsShowLocalHostLevel",
                                                            args, ARRAYSIZE(args));
    return formatted && shown;
}

bool IsLocalHostCardCurrent(unsigned imageBase, unsigned partyForm, unsigned gearOwner) {
    const MovieValue args[] = {MovieValue::Number(gearOwner)};
    return dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_LssFsLocalHostCardCurrent",
                                                args, ARRAYSIZE(args));
}

static bool ShowCustomCompanionCard(unsigned image, unsigned party, unsigned slot, int hero,
                                    const char* const (&gear)[kFinalStandCompanionGearCells], bool ready) {
    char portrait[kPartyGearIconCapacity] = {};
    char icons[kFinalStandCompanionGearCells][kPartyGearIconCapacity] = {};
    if (hero >= 0) {
        // The party movie places its native image at the small portrait's 140 by 140 pixels.
        const char* art = AuthoredSmallHeroPortrait(static_cast<unsigned>(hero));
        if (!art || !*art) return false;
        const int written = std::snprintf(portrait, sizeof(portrait), "img://DATA:UI/Textures/%s", art);
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(portrait)) return false;

        for (unsigned cell = 0u; cell < ARRAYSIZE(icons); ++cell)
            if (gear[cell] && !ReadPartyGearIcon(static_cast<unsigned>(hero), gear[cell], icons[cell])) return false;
    }
    MovieValue args[3u + kFinalStandCompanionGearCells] = {
        MovieValue::Number(slot), MovieValue::Boolean(ready), MovieValue::Text(portrait)
    };
    for (unsigned cell = 0u; cell < ARRAYSIZE(icons); ++cell) args[3u + cell] = MovieValue::Text(icons[cell]);
    return dow2::InvokeNativeLastStandPartyMovie(image, party, "Receive_LssFsShowCustomCompanion",
                                                args, ARRAYSIZE(args));
}

bool ShowLocalCustomCompanion(unsigned image, unsigned party, unsigned slot,
                             const FinalStandCompanionLoadout* loadout) {
    const char* gear[kFinalStandCompanionGearCells] = {};
    LocalCompanionEquipment equipment;
    int hero = -1;
    if (loadout) {
        hero = FindAuthoredHero(loadout->hero);
        if (hero < 0 || !ProjectLocalCompanionEquipment(*loadout, &equipment)) return false;
        for (unsigned cell = 0u; cell < ARRAYSIZE(gear); ++cell) gear[cell] = equipment.cells[cell];
    }
    return ShowCustomCompanionCard(image, party, slot, hero, gear, loadout != nullptr);
}

bool ShowGuestCustomCompanion(unsigned image, unsigned party, unsigned slot,
                             const lss::open_sync::HostLobbySlotEntry& card) {
    const char* gear[kFinalStandCompanionGearCells] = {};
    if (card.heroIndex == 0xFFu) return ShowCustomCompanionCard(image, party, slot, -1, gear, false);
    if (card.heroIndex >= AuthoredHeroCount() || !card.level || card.level > lss::ui::kSlotLevelMax ||
        card.gearCount > ARRAYSIZE(gear)) return false;
    const unsigned count = AuthoredWargearCount();
    for (unsigned i = 0u; i < card.gearCount; ++i) {
        const unsigned id = card.gear[i];
        const unsigned cell = card.hasCells ? card.cells[i] : i;
        if (!id || id > count || cell >= ARRAYSIZE(gear) || gear[cell]) return false;
        gear[cell] = AuthoredWargearBlueprint(id - 1u);
        if (!gear[cell]) return false;
    }
    return ShowCustomCompanionCard(image, party, slot, card.heroIndex, gear,
                                   card.customReady != 0u);
}

bool SetLocalLobbyStartEnabled(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                              bool enabled) {
    return dow2::InvokeNativeLastStandLobbyBool(imageBase, lobby, "Receive_SetLssFsLocalStartEnabled", enabled);
}

bool ShowPartyRowLevel(unsigned imageBase, unsigned partyForm, unsigned rowIndex, unsigned level) {
    if (!partyForm || rowIndex >= 3u) return false;
    wchar_t text[kHostLevelFormatCapacity] = {};
    const bool formatted = !level || (level <= lss::ui::kSlotLevelMax && FormatHostLevel(imageBase, level, text));
    if (!formatted) return false;
    const MovieValue args[] = {MovieValue::Number(rowIndex), MovieValue::Text(text)};
    return dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_LssFsShowPartyRowLevel",
                                                args, ARRAYSIZE(args));
}

bool ShowPartyRowRank(unsigned imageBase, unsigned partyForm, unsigned rowIndex, unsigned heroIndex,
                      unsigned level) {
    if (!partyForm || rowIndex >= 3u) return false;
    char gem[128] = {};
    char badge[128] = {};
    if (level >= 1u && level <= lss::ui::kSlotLevelMax && heroIndex < AuthoredHeroCount() &&
        !lss::FormatHeroRankArt(heroIndex, level, gem, sizeof(gem), badge, sizeof(badge))) {
        return false;
    }
    const MovieValue args[] = {MovieValue::Number(rowIndex), MovieValue::Text(gem), MovieValue::Text(badge)};
    return dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_LssFsShowPartyRowRank",
                                                args, ARRAYSIZE(args));
}

bool ShowPeerWargear(unsigned imageBase, unsigned partyForm, unsigned rowIndex, bool enabled,
                     const char (&icons)[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity]) {
    if (!partyForm || rowIndex >= 3u) return false;
    MovieValue args[2u + dow2::kNativeLastStandGearCells] = {
        MovieValue::Number(rowIndex),
        MovieValue::Boolean(enabled),
    };
    for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
        args[2u + cell] = MovieValue::Text(enabled ? icons[cell] : "");
    }
    return dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_LssFsShowPeerWargear",
                                                args, ARRAYSIZE(args));
}

bool SetLocalLobbyAiBlocked(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                            bool blocked, lss::AiStartBlockReason blockReason) {
    if (!dow2::InvokeNativeLastStandLobbyBool(imageBase, lobby, "Receive_SetLssAiCompositionBlocked", blocked)) {
        return false;
    }
    wchar_t tip[kLobbyTextCapacity] = {};
    if (blockReason != lss::AiStartBlockReason::None) {
        unsigned offset = 9u;
        switch (blockReason) {
        case lss::AiStartBlockReason::OpenUnjoined: offset = 0u; break;
        case lss::AiStartBlockReason::GuestModChecking: offset = 1u; break;
        case lss::AiStartBlockReason::GuestMissingMod: offset = 2u; break;
        case lss::AiStartBlockReason::GuestVersionOlder: offset = 3u; break;
        case lss::AiStartBlockReason::GuestVersionNewer: offset = 4u; break;
        case lss::AiStartBlockReason::GuestDifferentMod: offset = 5u; break;
        case lss::AiStartBlockReason::GuestEditing: offset = 6u; break;
        case lss::AiStartBlockReason::NeedOpenSlotForTwoHumans: offset = 7u; break;
        case lss::AiStartBlockReason::TooManyHumans: offset = 8u; break;
        default: offset = 9u; break;
        }
        dow2::BindNativeLocalizer(imageBase).Copy(65002012u + offset, tip, kLobbyTextCapacity);
    }
    const MovieValue args[] = {MovieValue::Text(tip)};
    return dow2::InvokeNativeLastStandLobbyMovie(imageBase, lobby, "Receive_SetLssStartTooltipOverride",
                                                args, ARRAYSIZE(args));
}

bool CopyGuestStartTooltip(unsigned imageBase, wchar_t* out, unsigned capacity) {
    if (!out || !capacity) return false;
    out[0] = L'\0';
    dow2::BindNativeLocalizer(imageBase).Copy(65002022u, out, capacity);
    return out[0] != L'\0';
}

bool FormatFinalStandLevelLabel(unsigned imageBase, unsigned level, wchar_t* out, unsigned capacity) {
    if (!out || !capacity) return false;
    out[0] = L'\0';
    if (level == 0u || level > lss::ui::kSlotLevelMax) return false;
    wchar_t formatted[kHostLevelFormatCapacity] = {};
    const wchar_t* source = nullptr;
    if (imageBase && FormatHostLevel(imageBase, level, formatted)) {
        source = formatted;
    } else {
        source = lss::ui::kSlotLevelLabels[level - 1u];
    }
    if (!source) return false;
    const size_t length = std::wcslen(source);
    if (length >= capacity) return false;
    std::memcpy(out, source, (length + 1u) * sizeof(wchar_t));
    return true;
}

void EnsureFinalStandInviteLinkText(unsigned imageBase) {
    EnsureFsInviteCatalogBase();
    if (g_fsInviteLinkLocalized || !imageBase) return;
    const auto localizer = dow2::BindNativeLocalizer(imageBase);
    if (!localizer.construct || !localizer.destroy || !localizer.cstr ||
        !localizer.lookup || !localizer.readable) {
        return;
    }
    for (unsigned item = 0u; item < lss::ui::kInviteLinkTextCount; ++item) {
        g_fsInviteLinkCatalog.LookupInviteLinkText(item, &CopyFsCatalogText, const_cast<dow2::NativeLocalizer*>(&localizer));
    }
    g_fsInviteLinkLocalized = true;
}

const wchar_t* FinalStandStaleLobbyTitle() {
    EnsureFsInviteCatalogBase();
    return g_fsInviteLinkCatalog.StaleLobbyTitle();
}

const wchar_t* FinalStandStaleLobbyBody() {
    EnsureFsInviteCatalogBase();
    return g_fsInviteLinkCatalog.StaleLobbyBody();
}

bool SetLocalLobbyCopyLinkText(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby) {
    EnsureFinalStandInviteLinkText(imageBase);
    const MovieValue args[2] = {
        MovieValue::Text(g_fsInviteLinkCatalog.CopyLinkTooltip()),
        MovieValue::Text(g_fsInviteLinkCatalog.LinkCopiedTooltip()),
    };
    return dow2::InvokeNativeLastStandLobbyMovie(
        imageBase, lobby, "Receive_SetLssCopyLinkText", args, ARRAYSIZE(args));
}

bool SetLocalLobbyCopyLinkState(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                                bool show1, bool show2, bool copied1, bool copied2) {
    const MovieValue args[4] = {
        MovieValue::Boolean(show1),
        MovieValue::Boolean(show2),
        MovieValue::Boolean(copied1),
        MovieValue::Boolean(copied2),
    };
    return dow2::InvokeNativeLastStandLobbyMovie(
        imageBase, lobby, "Receive_SetLssCopyLinkState", args, ARRAYSIZE(args));
}

} // namespace lss::final_stand
