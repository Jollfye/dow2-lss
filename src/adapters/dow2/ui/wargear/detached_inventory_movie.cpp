#include "detached_inventory_movie.h"

#include <limits.h>
#include <wchar.h>

#include "../localization/native_localizer_import.h"

namespace lss::dow2 {
namespace {

using MovieValue = NativeLastStandMovieValue;

bool InvokeBooleanMovieCount(unsigned image, DWORD thread, const NativeLastStandInventoryMovie& movie,
                             const char* receiver, const MovieValue* args, unsigned count) {
    MovieValue result = {};
    return InvokeNativeLastStandInventoryMovie(image, thread, movie, receiver, &result, args, count) &&
        result.type == MovieValue::Type::Boolean && result.value.bits != 0u;
}

template <size_t N>
bool InvokeBooleanMovie(unsigned image, DWORD thread, const NativeLastStandInventoryMovie& movie,
                        const char* receiver, const MovieValue (&args)[N]) {
    return InvokeBooleanMovieCount(image, thread, movie, receiver, args, static_cast<unsigned>(N));
}

bool PollNumericMovieValue(unsigned image, DWORD thread, const NativeLastStandInventoryMovie& movie,
                           const char* receiver, unsigned owner, unsigned* out) {
    if (!owner || !out) return false;
    *out = 0u;
    const MovieValue args[] = { MovieValue::Number(owner) };
    MovieValue result = {};
    if (!InvokeNativeLastStandInventoryMovie(image, thread, movie, receiver, &result, args, ARRAYSIZE(args)) ||
        result.type != MovieValue::Type::Number ||
        !(result.value.number >= 0.0 && result.value.number <= UINT_MAX))
        return false;
    const auto value = static_cast<unsigned>(result.value.number);
    if (result.value.number != value) return false;
    *out = value;
    return true;
}

}  // namespace

unsigned NextDetachedInventoryOwner() {
    static unsigned owner = 0u;
    if (++owner == 0u) ++owner;
    return owner;
}

bool SetDetachedInventoryStockInput(unsigned image, DWORD thread,
                                    const NativeLastStandInventoryMovie& movie, bool stock) {
    const MovieValue args[] = { MovieValue::Boolean(stock) };
    return InvokeBooleanMovie(image, thread, movie, "Receive_LssFsHostInventoryUseStock", args);
}

bool BeginDetachedInventorySession(unsigned image, DWORD thread,
                                   const NativeLastStandInventoryMovie& movie, unsigned owner,
                                   bool nativeTooltips) {
    if (!owner) return false;
    const MovieValue args[] = { MovieValue::Number(owner), MovieValue::Boolean(nativeTooltips) };
    return InvokeBooleanMovie(image, thread, movie, "Receive_LssFsHostInventoryBegin", args);
}

bool AddDetachedInventoryItem(unsigned image, DWORD thread,
                              const NativeLastStandInventoryMovie& movie, unsigned owner,
                              const DetachedInventoryItem& item) {
    if (!owner) return false;
    const MovieValue args[] = {
        MovieValue::Number(owner),
        MovieValue::Number(item.blueprint),
        MovieValue::Number(item.cellMask),
        MovieValue::Number(item.nativeType),
        MovieValue::Number(item.movieSlot),
        item.includeDetailText ? MovieValue::Text(item.nameW ? item.nameW : L"")
                               : MovieValue::Text(item.nameA ? item.nameA : ""),
        MovieValue::Text(item.levelText ? item.levelText : L""),
        item.includeDetailText ? MovieValue::Text(item.basicTextW ? item.basicTextW : L"")
                               : MovieValue::Text(item.basicTextA ? item.basicTextA : ""),
        MovieValue::Text(item.iconPath ? item.iconPath : ""),
        MovieValue::Number(item.quality),
        MovieValue::Boolean(item.isDefault),
        MovieValue::Text(item.positiveText ? item.positiveText : L""),
        MovieValue::Text(item.negativeText ? item.negativeText : L""),
        MovieValue::Text(item.requirementText ? item.requirementText : L""),
    };
    const unsigned count = item.includeDetailText ? 14u : 11u;
    return InvokeBooleanMovieCount(image, thread, movie, "Receive_LssFsHostInventoryAdd", args, count);
}

bool CopyDetachedInventoryText(unsigned image, unsigned id, wchar_t* out, unsigned capacity) {
    return BindNativeLocalizer(image).Copy(id, out, capacity);
}

bool FormatDetachedInventoryProgress(unsigned image, unsigned level, unsigned currentXp,
                                     unsigned requiredXp, unsigned maxLevel,
                                     wchar_t* levelOut, size_t levelCap,
                                     wchar_t* xpOut, size_t xpCap, unsigned* fullOut) {
    if (!levelOut || !levelCap || !xpOut || !xpCap || !fullOut) return false;
    levelOut[0] = L'\0';
    xpOut[0] = L'\0';
    *fullOut = 0u;
    if (!level || currentXp > static_cast<unsigned>(INT_MAX) ||
        requiredXp > static_cast<unsigned>(INT_MAX))
        return false;

    constexpr unsigned kFormatTextImportRva = 0x00B874F4u;
    constexpr int kExperienceCaptionId = 38254;
    const HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    using FormatNumberFn = NativeLocalizer::FormatNumber;
    using FormatTextFn = bool (__stdcall*)(wchar_t*, unsigned, int, int, int);
    const auto formatNumber = reinterpret_cast<FormatNumberFn>(static_cast<ULONG_PTR>(
        ReadNativeLocalizerImport(image, kLocalizerNumberFormatImport, localizer,
                                  NativeLocalizer::kNumberFormatExport)));
    const auto formatText = reinterpret_cast<FormatTextFn>(static_cast<ULONG_PTR>(
        ReadNativeLocalizerImport(image, kFormatTextImportRva, localizer,
                                  "?FormatText@Localizer@@SG_NPA_WIHHH@Z")));
    if (!formatNumber || !formatText ||
        !formatNumber(levelOut, static_cast<unsigned>(levelCap), static_cast<int>(level)) ||
        !formatText(xpOut, static_cast<unsigned>(xpCap), kExperienceCaptionId,
                    static_cast<int>(currentXp), static_cast<int>(requiredXp)) ||
        !levelOut[0] || !wmemchr(levelOut, L'\0', levelCap) ||
        !xpOut[0] || !wmemchr(xpOut, L'\0', xpCap)) {
        levelOut[0] = L'\0';
        xpOut[0] = L'\0';
        *fullOut = 0u;
        return false;
    }
    *fullOut = (maxLevel && level == maxLevel) ? 1u : 0u;
    return true;
}

DetachedInventoryPresentation PresentDetachedInventory(unsigned image, DWORD thread,
                                                       const NativeLastStandInventoryMovie& movie,
                                                       unsigned owner,
                                                       const unsigned (&slotValues)[7],
                                                       const wchar_t* levelText,
                                                       const wchar_t* xpText,
                                                       unsigned full,
                                                       bool mainTwoHanded,
                                                       unsigned acceptedEdit) {
    if (!owner) return DetachedInventoryPresentation::MovieOwnershipUnavailable;
    const MovieValue args[] = {
        MovieValue::Number(owner),
        MovieValue::Number(slotValues[0]),
        MovieValue::Number(slotValues[1]),
        MovieValue::Number(slotValues[2]),
        MovieValue::Number(slotValues[3]),
        MovieValue::Number(slotValues[4]),
        MovieValue::Number(slotValues[5]),
        MovieValue::Number(slotValues[6]),
        MovieValue::Text(levelText ? levelText : L""),
        MovieValue::Text(xpText ? xpText : L""),
        MovieValue::Number(full),
        MovieValue::Boolean(mainTwoHanded),
        MovieValue::Number(acceptedEdit),
    };
    MovieValue result = {};
    if (!InvokeNativeLastStandInventoryMovie(image, thread, movie, "Receive_LssFsHostInventoryPresent",
                                             &result, args, ARRAYSIZE(args)) ||
        result.type != MovieValue::Type::Number)
        return DetachedInventoryPresentation::DisplayUnavailable;
    if (result.value.number == 0.0) return DetachedInventoryPresentation::Visible;
    if (result.value.number == 1.0) return DetachedInventoryPresentation::MovieControlsUnavailable;
    if (result.value.number == 2.0) return DetachedInventoryPresentation::MovieCatalogueUnavailable;
    if (result.value.number == 3.0) return DetachedInventoryPresentation::EquippedCellUnavailable;
    if (result.value.number == 4.0) return DetachedInventoryPresentation::InventoryListUnavailable;
    return DetachedInventoryPresentation::DisplayUnavailable;
}

bool PollDetachedInventoryCommand(unsigned image, DWORD thread,
                                  const NativeLastStandInventoryMovie& movie,
                                  unsigned owner, unsigned* commandOut) {
    return PollNumericMovieValue(image, thread, movie, "Receive_LssFsHostInventoryEdit", owner, commandOut);
}

bool PollDetachedInventoryHover(unsigned image, DWORD thread,
                                const NativeLastStandInventoryMovie& movie,
                                unsigned owner, unsigned* hoverOut) {
    return PollNumericMovieValue(image, thread, movie, "Receive_LssFsHostInventoryHover", owner, hoverOut);
}

void EndDetachedInventorySession(unsigned image, DWORD thread,
                                 const NativeLastStandInventoryMovie& movie, unsigned owner) {
    if (!owner) return;
    const MovieValue args[] = { MovieValue::Number(owner) };
    (void)InvokeBooleanMovie(image, thread, movie, "Receive_LssFsHostInventoryEnd", args);
}

}  // namespace lss::dow2
