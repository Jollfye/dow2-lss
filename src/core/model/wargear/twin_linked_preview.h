#ifndef LSS_CORE_WARGEAR_TWIN_LINKED_PREVIEW_H
#define LSS_CORE_WARGEAR_TWIN_LINKED_PREVIEW_H

#include <stddef.h>

namespace lss {

struct TwinLinkedPreviewCandidate {
    const char* primary;
    const char* fallback;
};

/// Returns true when the blueprint is a Tau Networked Weapon Interface offhand.
bool IsTwinLinkedOffhandBlueprint(const char* blueprint);

/// Resolves the secondary visual wargear blueprint for an equipped mainhand and offhand pair.
bool ResolveTwinLinkedPreviewSecondary(const char* primaryBlueprint,
                                       const char* offhandBlueprint,
                                       TwinLinkedPreviewCandidate* out);

/// Scans an equipped loadout array (cell-order independent) for an NWI pair and returns its secondary blueprint.
bool ResolveTwinLinkedPreviewSecondaryFromLoadout(const char* const* equippedBlueprints,
                                                  size_t count,
                                                  TwinLinkedPreviewCandidate* out);

} // namespace lss

#endif
