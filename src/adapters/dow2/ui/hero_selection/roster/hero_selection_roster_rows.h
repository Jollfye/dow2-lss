#ifndef LSS_HERO_SELECTION_ROSTER_ROWS_H
#define LSS_HERO_SELECTION_ROSTER_ROWS_H

#include "../../../../../core/model/heroes/blueprint_identity.h"

namespace lss::ui {

constexpr unsigned kHeroSelectionFilenameCapacity = lss::kBlueprintPathCapacity;

// Native addresses are scalar identities only. The reader does not dereference
// them after the native adapter has copied the row.
struct HeroSelectionCopiedRow {
    char filename[kHeroSelectionFilenameCapacity];
    unsigned pbg;
    unsigned filenameAddress;
};

enum class HeroSelectionRowRead {
    Copied,
    SelectorRowUnreadable,
    FilenamePbgUnreadable,
    FilenameCopyFailed
};

struct HeroSelectionRowDiagnostic {
    HeroSelectionCopiedRow copied;
    int canonical;
    const char* reason;  // Static text, valid after the synchronous call.
};

struct HeroSelectionRosterPorts {
    void* context;
    HeroSelectionRowRead (*readRow)(void*, unsigned row, HeroSelectionCopiedRow*);
    unsigned (*captureThread)(void*);
};

// Copies rows in native order and calls readRow once per row, even after a
// refusal. The caller supplies its variant's catalogue lookup when needed.
// Returns the first refusal, or nullptr when all rows have been copied.
const char* ReadHeroSelectionRosterRows(const HeroSelectionRosterPorts& ports,
                                        unsigned nativeCount,
                                        HeroSelectionRowDiagnostic* rows,
                                        unsigned capacity,
                                        int (*canonicalFromToken)(const char*) = nullptr);

// Borrows an accepted row from a successful capture and requires its engine-issued PBG identity.
const HeroSelectionCopiedRow* FindNativeHeroSelectionRow(const HeroSelectionRowDiagnostic* rows,
                                                        unsigned nativeCount, unsigned nativeItem);

} // namespace lss::ui
#endif
