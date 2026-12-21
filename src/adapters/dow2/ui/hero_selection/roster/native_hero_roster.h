#ifndef LSS_DOW2_NATIVE_HERO_ROSTER_H
#define LSS_DOW2_NATIVE_HERO_ROSTER_H

#include <windows.h>
#include "hero_selection_roster_rows.h"

namespace lss::dow2 {

inline constexpr unsigned kNativeHeroSelectorRecordStride = 0x828u;
inline constexpr unsigned kNativeHeroSelectorPbgOffset = 0x624u;
inline constexpr unsigned kNativeHeroGetFilenameIatRva = 0x00B88128u;
// The editor stores the index in a byte and reserves 0xfe and 0xff.
inline constexpr unsigned kNativeHeroSelectorCapacity = 0xFEu;

struct NativeHeroSelectorRows {
    unsigned begin;
    unsigned filenameGetter;
};

using NativeBlueprintFilename = const char* (__thiscall *)(void*);
NativeBlueprintFilename ResolveNativeBlueprintFilename(unsigned imageBase);
bool CopyNativeHeroFilename(unsigned address, char* out, unsigned capacity);
lss::ui::HeroSelectionRowRead ReadNativeHeroSelectorRow(void* source, unsigned index,
                                                    lss::ui::HeroSelectionCopiedRow* row);

// Call from a current editor on the verified game's UI thread. The game builds
// and releases its temporary selector range before the caller uses the copy.
bool CopyNativeHeroRoster(unsigned imageBase, lss::ui::HeroSelectionCopiedRow* rows,
                          unsigned capacity, unsigned* count);

} // namespace lss::dow2

#endif
