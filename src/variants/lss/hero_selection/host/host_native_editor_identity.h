#pragma once

#include "../../../../core/editor/host_editor_draft.h"

namespace lss::ui {

// The selector index and PBG are native identities. hero is the independent
// LastStandHeroId obtained by joining the current selector roster.
struct HostNativeEditorIdentity {
    unsigned parent, panel;
    HostEditorContext draft;
    unsigned ownerToken, selectorIndex, heroPbg;
};

inline bool SameHostNativeEditorIdentity(const HostNativeEditorIdentity& a,
                                         const HostNativeEditorIdentity& b) {
    return a.parent == b.parent && a.panel == b.panel && a.ownerToken == b.ownerToken &&
        a.draft.mode == b.draft.mode && a.draft.generation == b.draft.generation &&
        a.draft.hero == b.draft.hero && a.selectorIndex == b.selectorIndex && a.heroPbg == b.heroPbg;
}

} // namespace lss::ui
