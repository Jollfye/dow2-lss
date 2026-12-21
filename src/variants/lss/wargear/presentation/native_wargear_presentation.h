#pragma once

#include <stddef.h>

namespace lss::ui {

struct NativeWargearPresentation {
    unsigned nativeType;
    int movieSlot;
    unsigned quality;
    wchar_t name[256];
    wchar_t levelText[64];
    wchar_t basicText[1024];
    wchar_t positiveText[512];
    wchar_t negativeText[512];
    wchar_t requirementText[512];
    char iconPath[260];
};

bool ReadNativeWargearPresentation(unsigned image, unsigned catalogue, unsigned ordinal,
                                   NativeWargearPresentation* out, const char** refusalOut = nullptr);

bool ReadNativeWargearPresentationByItem(unsigned image, unsigned itemPbg, unsigned ordinal,
                                         bool verifiedDefault, NativeWargearPresentation* out,
                                         const char** refusalOut = nullptr);

bool FormatNativeInventoryProgress(unsigned image, unsigned heroPbg, unsigned level,
                                   wchar_t* levelOut, size_t levelCap,
                                   wchar_t* xpOut, size_t xpCap, unsigned* fullOut);

}  // namespace lss::ui
