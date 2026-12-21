#ifndef LSS_LOBBY_MODE_SELECTION_H
#define LSS_LOBBY_MODE_SELECTION_H

#include "../../core/session/session_state.h"

namespace lss::ui {

// Extents remain compile-time constants for the interface's fixed native vectors.
const unsigned kModeCount = 5u;
const unsigned kGlobalModeCount = 3u;
const unsigned kItemCount = kGlobalModeCount;
const unsigned kItemMax = 8u;
const unsigned kSlotItemCount = 5u;
const unsigned kSlotItemMaxIndex = 4u;
const unsigned kItemBias = 0u;
const unsigned kItemMaxIndex = kGlobalModeCount - 1u + kItemBias;
const unsigned kSlotKindCount = 5u;

// These immutable strings and tables have module lifetime, including the
// pointers returned through the existing interface metadata exports.
extern const wchar_t* const kCaption;
extern const wchar_t* const kModes[];
extern const wchar_t* const kGlobalModeLabels[];
extern const char* const kGlobalModeLogLabels[];
extern const unsigned kGlobalModeLegacy[];
extern const wchar_t* const kSlotKindCaptions[];
extern const wchar_t* const kSlotKindLabels[];
extern const char* const kModeTokens[];
extern const char* const kModeSlotKind[];
extern const char* const kSlotKinds[];

bool LegacyModeFromGlobalItem(unsigned item, unsigned* legacyMode);
unsigned GlobalItemFromLegacyMode(unsigned mode);
LssGlobalModeV1 GlobalModeFromLegacy(unsigned mode);

// Native operations are borrowed for one synchronous call; the selection owner
// retains neither these ports nor the identity of the native form as a pointer.
struct LobbyModePopulatePorts {
    void* context;
    bool (*prepare)(void*);
    unsigned char (*invoke)(void*, unsigned form);
    void (*completed)(void*, unsigned form, unsigned char al);
};

struct LobbyModeMirrorPorts {
    void* context;
    bool (*prepare)(void*);
    unsigned char (*invoke)(void*, unsigned form, unsigned item);
    void (*completed)(void*, unsigned form, unsigned item, unsigned mode, unsigned char al);
};

struct LobbyModeReadPorts {
    void* context;
    bool (*ingressHeld)(void*);
    bool (*frozenLocalAi)(void*, unsigned turn);
    unsigned (*getSelection)(void*, unsigned form);
    void (*recordRead)(void*, unsigned raw);
    void (*observePick)(void*, unsigned turn, unsigned item, int priorWritten, unsigned mode);
    void (*adopted)(void*, unsigned mode);
    void (*persistGlobalMode)(void*, unsigned mode);
    void (*finishPick)(void*, unsigned turn);
};

enum class LobbyModeReadStatus {
    IngressHeld, WrongIndex, FrozenLocalAi, BeforePopulate, ForeignForm,
    GetterFailed, IngressHeldAfterGet, OutOfRange, InvalidMapping,
    Unmirrored, Unchanged, Changed
};

struct LobbyModeReadResult {
    LobbyModeReadStatus status;
    unsigned raw;
};

// Owns the actual global selector protocol and its five scalar observations.
// Native admission, configuration and session publication remain with callers.
class LobbyModeSelection {
public:
    constexpr LobbyModeSelection()
        : mode_(0u), populateAl_(-1), selectAl_(-1), written_(-1), populatedForm_(0u) {}
    LobbyModeSelection(const LobbyModeSelection&) = delete;
    LobbyModeSelection& operator=(const LobbyModeSelection&) = delete;
    LobbyModeSelection(LobbyModeSelection&&) = delete;
    LobbyModeSelection& operator=(LobbyModeSelection&&) = delete;

    int Populate(unsigned form, const LobbyModePopulatePorts& ports);
    int Mirror(unsigned form, const LobbyModeMirrorPorts& ports);
    LobbyModeReadResult ReadBack(unsigned form, unsigned index, unsigned turn, bool persist,
                                 const LobbyModeReadPorts& ports);

    unsigned Mode() const { return mode_; }
    int PopulateAl() const { return populateAl_; }
    int SelectAl() const { return selectAl_; }
    int WrittenItem() const { return written_; }
    unsigned PopulatedForm() const { return populatedForm_; }
    void AdoptMode(unsigned mode) { mode_ = mode; }
    void ResetPopulationAls() { populateAl_ = -1; selectAl_ = -1; }
    void ResetPopulatedForm() { populatedForm_ = 0u; }
    void ResetWrittenItem() { written_ = -1; }

private:
    friend struct LobbyModeSelectionTestAccess;
    unsigned mode_;
    int populateAl_, selectAl_, written_;
    unsigned populatedForm_;
};

}  // namespace lss::ui

#endif
