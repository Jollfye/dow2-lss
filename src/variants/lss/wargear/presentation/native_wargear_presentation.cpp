#include "native_wargear_presentation.h"

#include <limits.h>
#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/localization/native_localizer_import.h"
#include "../../../../adapters/dow2/ui/wargear/detached_inventory_movie.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../catalog/native_wargear_level.h"
#include "../catalog/native_wargear_record.h"

namespace lss::ui {
namespace {

constexpr unsigned kWargearNameOffset = 0x24u;
constexpr unsigned kWargearPositiveOffset = 0x34u;
constexpr unsigned kWargearNegativeOffset = 0x3Cu;
constexpr unsigned kWargearRequirementOffset = 0x4Cu;
constexpr unsigned kWargearLevelOffset = 0x54u;
constexpr unsigned kWargearBasicOffset = 0x64u;
constexpr unsigned kWargearQualityOffset = 0x1B4u;
constexpr unsigned kWargearIconOffset = 0x25Cu;
constexpr unsigned kLocStringBytes = 8u;
constexpr unsigned kLocStringCStrImportRva = 0x00B874C8u;

void CopyWideSafe(unsigned source, wchar_t* out, size_t cap) {
    if (!out || !cap) return;
    out[0] = L'\0';
    if (!source || cap > UINT_MAX / sizeof(wchar_t)) return;
    if (cap == 1u) return;
    size_t copied = 0u;
    unsigned cursor = source;
    while (copied + 1u < cap) {
        if (cursor > UINT_MAX - sizeof(wchar_t)) {
            out[0] = L'\0';
            return;
        }
        MEMORY_BASIC_INFORMATION page;
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &page, sizeof(page)) != sizeof(page) ||
            page.State != MEM_COMMIT || (page.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0 ||
            !(page.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                              PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
            out[0] = L'\0';
            return;
        }
        const auto base = reinterpret_cast<ULONG_PTR>(page.BaseAddress);
        const auto pos = static_cast<ULONG_PTR>(cursor);
        if (pos < base || pos - base >= page.RegionSize) {
            out[0] = L'\0';
            return;
        }
        const unsigned availBytes = static_cast<unsigned>(page.RegionSize - (pos - base));
        const size_t availUnits = availBytes / sizeof(wchar_t);
        if (!availUnits) {
            if (!ReadableRange(cursor, sizeof(wchar_t))) {
                out[0] = L'\0';
                return;
            }
            const wchar_t ch = *reinterpret_cast<const wchar_t*>(static_cast<ULONG_PTR>(cursor));
            out[copied] = ch;
            if (ch == L'\0') return;
            ++copied;
            cursor += static_cast<unsigned>(sizeof(wchar_t));
            continue;
        }
        const size_t room = (cap - 1u) - copied;
        const size_t step = availUnits < room ? availUnits : room;
        const wchar_t* src = reinterpret_cast<const wchar_t*>(static_cast<ULONG_PTR>(cursor));
        for (size_t i = 0u; i < step; ++i) {
            const wchar_t ch = src[i];
            out[copied + i] = ch;
            if (ch == L'\0') return;
        }
        copied += step;
        cursor += static_cast<unsigned>(step * sizeof(wchar_t));
    }
    out[cap - 1u] = L'\0';
}

void ReadLocStringField(unsigned cStrVa, unsigned definition, unsigned offset, wchar_t* out, size_t cap) {
    if (!out || !cap) return;
    out[0] = L'\0';
    if (!cStrVa || definition > UINT_MAX - offset - kLocStringBytes ||
        !ReadableRange(definition + offset, kLocStringBytes)) return;
    using LocStringCStrFn = const wchar_t* (__thiscall*)(const void*);
    const auto cStr = reinterpret_cast<LocStringCStrFn>(static_cast<ULONG_PTR>(cStrVa));
    const wchar_t* text = cStr(reinterpret_cast<const void*>(static_cast<ULONG_PTR>(definition + offset)));
    CopyWideSafe(static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(text)), out, cap);
}

bool CopyAsciiSafe(unsigned source, char* out, size_t cap) {
    if (!out || !cap) return false;
    out[0] = '\0';
    if (!source || cap < 2u || cap > UINT_MAX) return false;
    return lss::dow2::native_memory::CopyCString(source, out, static_cast<unsigned>(cap), false);
}

}  // namespace

bool ReadNativeWargearPresentation(unsigned image, unsigned catalogue, unsigned ordinal,
                                   NativeWargearPresentation* out, const char** refusalOut) {
    const unsigned lookupVa = NativeRuntimeVa(kNativeAiGearOrdinalLookupVa);
    if (!catalogue || !ExecutableRange(lookupVa, 1u)) {
        if (refusalOut) *refusalOut = "wargear_presentation_lookup";
        return false;
    }
    using LookupFn = unsigned (__stdcall*)(unsigned, short);
    const unsigned item = reinterpret_cast<LookupFn>(static_cast<ULONG_PTR>(lookupVa))(
        catalogue, static_cast<short>(ordinal));
    return ReadNativeWargearPresentationByItem(image, item, ordinal, false, out, refusalOut);
}

bool ReadNativeWargearPresentationByItem(unsigned image, unsigned itemPbg, unsigned ordinal,
                                         bool verifiedDefault, NativeWargearPresentation* out,
                                         const char** refusalOut) {
    if (!out) {
        if (refusalOut) *refusalOut = "wargear_presentation_output";
        return false;
    }
    *out = {};
    unsigned nativeType = 0u, rawSlot = 0u, definition = 0u;
    if (!ReadNativeAiGearItemIdentity(itemPbg, ordinal, &nativeType, &rawSlot,
                                      refusalOut, &definition, verifiedDefault))
        return false;
    if (definition > UINT_MAX - kWargearQualityOffset - sizeof(unsigned) ||
        !ReadableRange(definition + kWargearQualityOffset, sizeof(unsigned))) {
        if (refusalOut) *refusalOut = "wargear_presentation_quality";
        return false;
    }
    if (definition > UINT_MAX - kWargearIconOffset ||
        !CopyAsciiSafe(definition + kWargearIconOffset, out->iconPath, sizeof(out->iconPath))) {
        if (refusalOut) *refusalOut = "wargear_presentation_icon";
        return false;
    }
    const HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    const unsigned cStrVa = lss::dow2::ReadNativeLocalizerImport(
        image, kLocStringCStrImportRva, localizer, "?c_str@LocString@@QBEPB_WXZ");
    if (!cStrVa) {
        if (refusalOut) *refusalOut = "wargear_presentation_localizer";
        return false;
    }
    out->nativeType = nativeType;
    out->movieSlot = static_cast<int>(rawSlot) - 1;
    out->quality = *reinterpret_cast<const unsigned*>(static_cast<ULONG_PTR>(definition + kWargearQualityOffset));
    ReadLocStringField(cStrVa, definition, kWargearNameOffset, out->name, ARRAYSIZE(out->name));
    ReadLocStringField(cStrVa, definition, kWargearLevelOffset, out->levelText, ARRAYSIZE(out->levelText));
    ReadLocStringField(cStrVa, definition, kWargearBasicOffset, out->basicText, ARRAYSIZE(out->basicText));
    ReadLocStringField(cStrVa, definition, kWargearPositiveOffset, out->positiveText, ARRAYSIZE(out->positiveText));
    ReadLocStringField(cStrVa, definition, kWargearNegativeOffset, out->negativeText, ARRAYSIZE(out->negativeText));
    ReadLocStringField(cStrVa, definition, kWargearRequirementOffset, out->requirementText, ARRAYSIZE(out->requirementText));
    if (refusalOut) *refusalOut = "valid";
    return out->name[0] != L'\0';
}

bool FormatNativeInventoryProgress(unsigned image, unsigned heroPbg, unsigned level,
                                   wchar_t* levelOut, size_t levelCap,
                                   wchar_t* xpOut, size_t xpCap, unsigned* fullOut) {
    if (!levelOut || !levelCap || !xpOut || !xpCap || !fullOut) return false;
    levelOut[0] = L'\0';
    xpOut[0] = L'\0';
    *fullOut = 0u;
    float currentXp = 0.0f, requiredXp = 0.0f, previousXp = 0.0f;
    if (!heroPbg || level < 1u || level > 20u ||
        !QueryNativeHeroExperienceCore(heroPbg, level, 20u, false, &currentXp, &requiredXp, &previousXp) ||
        currentXp < 0.0f || requiredXp < currentXp || requiredXp > static_cast<float>(INT_MAX))
        return false;

    return lss::dow2::FormatDetachedInventoryProgress(
        image, level, static_cast<unsigned>(currentXp), static_cast<unsigned>(requiredXp), 20u,
        levelOut, levelCap, xpOut, xpCap, fullOut);
}

}  // namespace lss::ui
