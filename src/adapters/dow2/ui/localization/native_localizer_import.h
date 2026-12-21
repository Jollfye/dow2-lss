#pragma once

#include "native_localizer.h"
#include "../../runtime/game_image/native_memory_guard.h"

namespace lss::dow2 {

inline constexpr unsigned kLocalizerNumberFormatImport = 0x00B874E0u;

// The verified game image must import the exact Localizer export being called.
inline unsigned ReadNativeLocalizerImport(unsigned image, unsigned importRva,
                                          HMODULE localizer, const char* name) {
    using namespace native_memory;
    if (!image || !localizer || importRva > UINT_MAX - sizeof(unsigned) ||
        image > UINT_MAX - importRva - sizeof(unsigned)) return 0u;
    const FARPROC exported = GetProcAddress(localizer, name);
    unsigned entry = 0u;
    return exported && ReadU32(image + importRva, &entry) &&
        entry == reinterpret_cast<unsigned>(exported) &&
        PageExecutableInImage(entry, reinterpret_cast<unsigned>(localizer)) ? entry : 0u;
}

inline NativeLocalizer BindNativeLocalizer(unsigned image) {
    const HMODULE module = GetModuleHandleW(L"Localizer.dll");
    return {
        reinterpret_cast<NativeLocalizer::Construct>(ReadNativeLocalizerImport(
            image, 0x00B87550u, module, NativeLocalizer::kConstructExport)),
        reinterpret_cast<NativeLocalizer::Destroy>(ReadNativeLocalizerImport(
            image, 0x00B87510u, module, NativeLocalizer::kDestroyExport)),
        reinterpret_cast<NativeLocalizer::Text>(ReadNativeLocalizerImport(
            image, 0x00B874C8u, module, NativeLocalizer::kTextExport)),
        reinterpret_cast<NativeLocalizer::Lookup>(ReadNativeLocalizerImport(
            image, 0x00B874E4u, module, NativeLocalizer::kLookupExport)),
        &native_memory::PageCovers
    };
}

}  // namespace lss::dow2
