#ifndef LSS_COMPANION_LOADOUT_RESOURCES_H
#define LSS_COMPANION_LOADOUT_RESOURCES_H

#include <windows.h>

namespace lss {
namespace runtime {

// The build embeds the genuine, explicitly supplied and pin-verified local
// inputs under these RCDATA names. No generated table bytes live in this header.
#define LSS_COMPANION_ART_RESOURCE_NAME L"LSS_COMPANION_ART_TABLE_V1"
#define LSS_COMPANION_CELL_RESOURCE_NAME L"LSS_COMPANION_CELL_TABLE_V1"

struct RequiredResourceView {
    const unsigned char* bytes;
    unsigned size;
};

enum class RequiredResourceStatus : unsigned {
    Ready = 0, InvalidArgument, ImageMismatch, Missing, SizeMismatch,
    UnreadableRegion, HashUnavailable, HashMismatch
};

// runtime_image must be the actual process-attach HMODULE of this pinned DLL.
// On success the view borrows immutable image bytes for that image's process
// lifetime; on every refusal the view is zeroed. Accessors enforce exact size,
// full-file SHA-256 and committed readable image-region ownership. Existing
// table parsers must still perform their own body hash, format and row checks.
RequiredResourceStatus GetCompanionArtTable(HMODULE runtime_image,
                                             RequiredResourceView* out);
RequiredResourceStatus GetCompanionCellTable(HMODULE runtime_image,
                                              RequiredResourceView* out);

} // namespace runtime
} // namespace lss

#endif // LSS_COMPANION_LOADOUT_RESOURCES_H
