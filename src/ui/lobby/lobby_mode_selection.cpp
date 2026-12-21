#include "lobby_mode_selection.h"

namespace lss::ui {

// The movie-visible global selector is VANILLA / SOLO / AI. Session and
// store APIs retain their legacy tokens 0 / 4 / 2. Companion slot controls
// remain independent of this global choice.
const wchar_t* const kCaption = L"Mode";
const wchar_t* const kModes[] = { L"OPEN", L"HUMAN", L"AI_RANDOM", L"AI_CUSTOM", L"SOLO" };
const wchar_t* const kGlobalModeLabels[] = { L"VANILLA", L"SOLO", L"AI" };
const char* const kGlobalModeLogLabels[] = { "VANILLA", "SOLO", "AI" };
const unsigned kGlobalModeLegacy[] = { 0u, 4u, 2u };
const wchar_t* const kSlotKindCaptions[] = { L"AI Companion 1", L"AI Companion 2" };
const wchar_t* const kSlotKindLabels[] = { L"RANDOM", L"CUSTOM", L"EMPTY", L"OPEN" };

// SOLO is the legacy OPEN+OPEN preset, not a companion slot kind.
const char* const kModeTokens[] = { "OPEN", "HUMAN", "AI_RANDOM", "AI_CUSTOM", "SOLO" };
const char* const kModeSlotKind[] = { "OPEN", "HUMAN", "AI_RANDOM", "AI_CUSTOM", "OPEN" };
const char* const kSlotKinds[] = { "EMPTY", "HUMAN", "AI_RANDOM", "AI_CUSTOM", "OPEN" };

static_assert(sizeof(kModes) / sizeof(kModes[0]) == kModeCount, "legacy mode count");
static_assert(sizeof(kGlobalModeLabels) / sizeof(kGlobalModeLabels[0]) == kGlobalModeCount,
              "global mode label count");
static_assert(sizeof(kGlobalModeLogLabels) / sizeof(kGlobalModeLogLabels[0]) == kGlobalModeCount,
              "global mode log label count");
static_assert(sizeof(kGlobalModeLegacy) / sizeof(kGlobalModeLegacy[0]) == kGlobalModeCount,
              "global mode legacy count");
static_assert(sizeof(kModeTokens) / sizeof(kModeTokens[0]) == kModeCount, "mode token count");
static_assert(sizeof(kModeSlotKind) / sizeof(kModeSlotKind[0]) == kModeCount, "mode slot kind count");
static_assert(sizeof(kSlotKinds) / sizeof(kSlotKinds[0]) == kSlotKindCount, "slot kind count");
static_assert(sizeof(kSlotKindCaptions) / sizeof(kSlotKindCaptions[0]) == 2u, "companion count");
static_assert(sizeof(kSlotKindLabels) / sizeof(kSlotKindLabels[0]) + 1u == kSlotItemCount,
              "companion item count");

bool LegacyModeFromGlobalItem(unsigned item, unsigned* legacyMode) {
    if (!legacyMode || item > kItemMaxIndex) return false;
    *legacyMode = kGlobalModeLegacy[item];
    return true;
}

unsigned GlobalItemFromLegacyMode(unsigned mode) {
    unsigned choice = 0u; // the carrier's legacy OPEN/HUMAN states display as VANILLA
    if (mode == 4u) choice = 1u;
    else if (mode == 2u || mode == 3u) choice = 2u;
    return choice + kItemBias;
}

LssGlobalModeV1 GlobalModeFromLegacy(unsigned mode) {
    if (mode <= 1u) return LSS_MODE_VANILLA;
    return mode == 4u ? LSS_MODE_SOLO : LSS_MODE_AI;
}

int LobbyModeSelection::Populate(unsigned form, const LobbyModePopulatePorts& ports) {
    if (!ports.prepare(ports.context)) return -1;
    // Population selects raw 0; it is not a player choice until mirrored.
    written_ = -1;
    const unsigned char al = ports.invoke(ports.context, form);
    populateAl_ = (int)al;
    if (al != 0u) populatedForm_ = form;
    ports.completed(ports.context, form, al);
    return (int)al;
}

int LobbyModeSelection::Mirror(unsigned form, const LobbyModeMirrorPorts& ports) {
    written_ = -1;
    if (!ports.prepare(ports.context)) return -1;
    const unsigned item = GlobalItemFromLegacyMode(mode_);
    const unsigned char al = ports.invoke(ports.context, form, item);
    selectAl_ = (int)al;
    ports.completed(ports.context, form, item, mode_, al);
    if (al != 0u) written_ = (int)item;
    return (int)al;
}

LobbyModeReadResult LobbyModeSelection::ReadBack(unsigned form, unsigned index, unsigned turn,
                                                bool persist, const LobbyModeReadPorts& ports) {
    LobbyModeReadResult result = { LobbyModeReadStatus::IngressHeld, 0xFFFFFFFFu };
    if (ports.ingressHeld(ports.context)) return result;
    result.status = LobbyModeReadStatus::WrongIndex;
    if (index != 1u) return result;
    result.status = LobbyModeReadStatus::FrozenLocalAi;
    if (ports.frozenLocalAi(ports.context, turn)) return result;
#ifndef LSS_UI_MUTATION_PICK_BEFORE_POPULATE
    result.status = LobbyModeReadStatus::BeforePopulate;
    if (populateAl_ != 1) return result;
#endif
#ifndef LSS_UI_MUTATION_PICK_ANY_FORM
    result.status = LobbyModeReadStatus::ForeignForm;
    if (populatedForm_ != form) return result;
#endif
    unsigned read = ports.getSelection(ports.context, form);
    result.raw = read;
    result.status = LobbyModeReadStatus::GetterFailed;
    if (read == 0xFFFFFFFFu) return result;
    result.status = LobbyModeReadStatus::IngressHeldAfterGet;
    if (ports.ingressHeld(ports.context)) return result;
    ports.recordRead(ports.context, read);
    result.status = LobbyModeReadStatus::OutOfRange;
#ifdef LSS_UI_MUTATION_PICK_NO_RANGE
    if (read > kItemMaxIndex + 1u) return result;
    if (read == kItemMaxIndex + 1u) read = kItemMaxIndex;
#else
    if (read > kItemMaxIndex) return result;
#endif
    result.status = LobbyModeReadStatus::Unmirrored;
    if (written_ < 0) return result;
    result.status = LobbyModeReadStatus::Unchanged;
    if ((int)read == written_) return result;
    unsigned mode = 0u;
    result.status = LobbyModeReadStatus::InvalidMapping;
    if (!LegacyModeFromGlobalItem(read, &mode)) return result;
    ports.observePick(ports.context, turn, read, written_, mode);
    written_ = (int)read;
    mode_ = mode;
    ports.adopted(ports.context, mode);
    if (persist) ports.persistGlobalMode(ports.context, mode);
    ports.finishPick(ports.context, turn);
    result.status = LobbyModeReadStatus::Changed;
    return result;
}

}  // namespace lss::ui
