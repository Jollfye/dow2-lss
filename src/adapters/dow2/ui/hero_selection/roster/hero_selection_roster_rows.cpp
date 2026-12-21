#include "hero_selection_roster_rows.h"

#include <windows.h>
#include <string.h>

namespace lss::ui {
namespace {

const char kAcceptedRow[] = "accepted";

const char* RowReadRefusal(HeroSelectionRowRead read) {
    switch (read) {
    case HeroSelectionRowRead::Copied:
        return nullptr;
    case HeroSelectionRowRead::SelectorRowUnreadable:
        return "selector_row_unreadable";
    case HeroSelectionRowRead::FilenamePbgUnreadable:
        return "filename_pbg_unreadable";
    default:
        return "filename_copy_failed";
    }
}

bool DuplicateRosterRow(const HeroSelectionRowDiagnostic& row,
                        const HeroSelectionRowDiagnostic* preceding, unsigned count) {
    for (unsigned index = 0; index < count; ++index) {
        const auto& other = preceding[index];
        if (other.reason != kAcceptedRow) continue;
        if (row.canonical >= 0 ? row.canonical == other.canonical
                              : lstrcmpA(row.copied.filename, other.copied.filename) == 0) return true;
    }
    return false;
}

} // namespace

const char* ReadHeroSelectionRosterRows(const HeroSelectionRosterPorts& ports,
                                        unsigned nativeCount,
                                        HeroSelectionRowDiagnostic* rows,
                                        unsigned capacity,
                                        int (*canonicalFromToken)(const char*)) {
    if (!rows || !ports.readRow || !nativeCount || nativeCount > capacity)
        return "native_roster_extent_invalid";

    const char* firstFailure = nullptr;
    for (unsigned index = 0; index < nativeCount; ++index) {
        auto& row = rows[index];
        row = {};
        row.canonical = -1;
        row.reason = RowReadRefusal(ports.readRow(ports.context, index, &row.copied));
        if (!row.reason && !memchr(row.copied.filename, '\0', sizeof(row.copied.filename)))
            row.reason = "filename_copy_failed";
        if (!row.reason && canonicalFromToken) {
            row.canonical = canonicalFromToken(row.copied.filename);
            if (row.canonical < 0) row.reason = "filename_not_in_canonical_roster";
        } else if (!row.reason && !row.copied.filename[0]) {
            row.reason = "filename_copy_failed";
        }
        if (!row.reason && DuplicateRosterRow(row, rows, index))
            row.reason = "duplicate_native_token";
        if (!row.reason) row.reason = kAcceptedRow;
        else if (!firstFailure) firstFailure = row.reason;
    }
    return firstFailure;
}

const HeroSelectionCopiedRow* FindNativeHeroSelectionRow(const HeroSelectionRowDiagnostic* rows,
                                                        unsigned nativeCount, unsigned nativeItem) {
    if (!rows || nativeItem >= nativeCount) return nullptr;
    const auto& row = rows[nativeItem];
    return row.reason == kAcceptedRow && row.copied.pbg ? &row.copied : nullptr;
}

} // namespace lss::ui
