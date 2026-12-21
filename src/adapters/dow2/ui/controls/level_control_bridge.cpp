#include "level_control_bridge.h"

#if defined(LSS_UNIFIED_RUNTIME)
#include "../../runtime/services/diagnostics_sink.h"
#endif
#include <windows.h>
#include <string.h>

namespace lss::ui {

// Narrow live LSS UI ports. No form, native pointer, or callback is retained.
bool NativeRuntimeUsesSyntheticEngine();
const char* LevelControlLocalizationIneligibleReason(unsigned form, bool vectorBuilt);
unsigned NativeRuntimeVa(unsigned preferredVa);
bool ReadableRange(unsigned va, unsigned len);
bool ReadNativeU32(unsigned va, unsigned* out);
bool ExecutableRange(unsigned va, unsigned len);
#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char*, ...);
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#else
void Log(const char*, ...);
#endif

constexpr LevelControlBridge::LevelControlBridge()
    : items_{}, vectors_{}, vectorBuilt_(false), nativeLabels_{}, nativeAttempted_(false),
      labelsForm_(0u),
      status_{{ 0u, -1 }, { 0u, -1 }} {}

LevelControlBridge LevelControlBridge::owner_;

void LevelControlBridge::BuildItems() {
    if (vectorBuilt_) return;
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        for (unsigned item = 0u; item < kSlotLevelItemCount; ++item)
            items_[slot][item].start = kSlotLevelLabels[item];
        for (unsigned item = 0u; item < kSlotLevelItemCount; ++item) {
            items_[slot][item].pad[0] = 0u;
            items_[slot][item].pad[1] = 0u;
        }
        vectors_[slot].begin = &items_[slot][0];
        vectors_[slot].end = &items_[slot][kSlotLevelItemCount];
    }
    vectorBuilt_ = true;
}

// The admitted lobby or hero screen supplies a current frontend form on the
// engine thread. The native formatter provides one set of labels for both.
void LevelControlBridge::TryNativeLabels(unsigned form) {
    if (NativeRuntimeUsesSyntheticEngine() || nativeAttempted_) return;
    nativeAttempted_ = true;
    const char* reason = nullptr;
    unsigned failedLevel = 0u;
    bool prepared = false;
    do {
        reason = LevelControlLocalizationIneligibleReason(form, vectorBuilt_);
        if (reason) break;

        // The native data-row call is FF 15 [IAT]. Resolve both VAs from the verified image
        // base and compare its operand with that slot before inspecting the slot's target.
        const unsigned callVa = NativeRuntimeVa(0x0048FBABu);
        const unsigned slotVa = NativeRuntimeVa(0x00F87524u);
        unsigned callSlot = 0u, target = 0u;
        reason = "native_call_or_slot";
        if (!ReadableRange(callVa, 6u) || *(const unsigned char*)callVa != 0xFFu ||
            *(const unsigned char*)(callVa + 1u) != 0x15u ||
            !ReadNativeU32(callVa + 2u, &callSlot) || callSlot != slotVa ||
            !ReadNativeU32(slotVa, &target)) break;
        HMODULE localizer = GetModuleHandleA("Localizer.dll");
        FARPROC formatExport = localizer ?
            GetProcAddress(localizer, "?FormatText@Localizer@@SG_NPA_WIHH@Z") : 0;
        reason = "formatter_target";
        if (!formatExport || target != (unsigned)(ULONG_PTR)formatExport ||
            !ExecutableRange(target, 16u)) break;

        typedef bool (__stdcall *FormatTextFn)(wchar_t*, unsigned, int, int);
        const FormatTextFn formatText = (FormatTextFn)(ULONG_PTR)target;
        reason = "format_empty_failed_or_unterminated";
        for (unsigned item = 0u; item < kSlotLevelItemCount; ++item) {
            wchar_t* const text = nativeLabels_[item];
            memset(text, 0, kSlotLevelFormatCap * sizeof(wchar_t));
            const bool ok = formatText(text, kSlotLevelFormatCap, 9122797, (int)item + 1);
            unsigned units = 0u;
            while (units < kSlotLevelFormatCap && text[units] != L'\0') ++units;
            if (!ok || units == 0u || units == kSlotLevelFormatCap) {
                failedLevel = item + 1u;
                break;
            }
        }
        if (failedLevel) break;

        // Publish only a complete set before either movie list is populated. Both vectors share
        // owned stable buffers; a failure leaves both using the original English literals.
        for (unsigned slot = 0u; slot < 2u; ++slot)
            for (unsigned item = 0u; item < kSlotLevelItemCount; ++item)
                items_[slot][item].start = nativeLabels_[item];
        prepared = true;
        reason = "ok";
    } while (0);
    Log("LSS_UI SLOT_LEVEL_LOCALIZATION source=%s reason=%s failed_level=%u count=%u",
        prepared ? "native" : "english_fallback", reason, failedLevel,
        prepared ? kSlotLevelItemCount : 0u);
}

const VecIn* PrepareLevelControlItems(unsigned form, unsigned slot) {
    if (slot >= 2u) return 0;
    LevelControlBridge& owner = LevelControlBridge::owner_;
    owner.BuildItems();
    owner.TryNativeLabels(form);
    return &owner.vectors_[slot];
}

void RecordLevelControlPopulate(unsigned form, unsigned slot, unsigned char al) {
    if (slot >= 2u) return;
    LevelControlStatus& status = LevelControlBridge::owner_.status_[slot];
    status.populateAl = (int)al;
    if (al != 0u) status.populatedForm = form;
}

bool LevelControlPopulatedFor(unsigned form, unsigned slot) {
    if (slot >= 2u) return false;
    const LevelControlStatus& status = LevelControlBridge::owner_.status_[slot];
    return form == status.populatedForm && status.populateAl == 1;
}

LevelControlStatus ReadLevelControlStatus(unsigned slot) {
    if (slot >= 2u) return LevelControlStatus{ 0u, -1 };
    return LevelControlBridge::owner_.status_[slot];
}

void InvalidateLevelControl(unsigned slot) {
    if (slot >= 2u) return;
    LevelControlStatus& status = LevelControlBridge::owner_.status_[slot];
    status.populatedForm = 0u;
    status.populateAl = 0;
}

void ResetLevelControlObservations() {
    LevelControlBridge& owner = LevelControlBridge::owner_;
    owner.labelsForm_ = 0u;
    owner.status_[0].populatedForm = owner.status_[1].populatedForm = 0u;
    owner.status_[0].populateAl = owner.status_[1].populateAl = -1;
}

bool PrepareSharedLevelControlLabels(unsigned form) {
    LevelControlBridge& owner = LevelControlBridge::owner_;
    owner.labelsForm_ = 0u;
    if (!form) return false;
    owner.BuildItems();
    // Admission is independent of whether either companion movie populated.
    if (LevelControlLocalizationIneligibleReason(form, owner.vectorBuilt_)) return false;
    owner.TryNativeLabels(form);
    for (unsigned i = 0u; i < kSlotLevelItemCount; ++i)
        if (!owner.items_[0][i].start || !owner.items_[0][i].start[0]) return false;
    owner.labelsForm_ = form;
    return true;
}

bool CopySharedLevelControlLabels(unsigned form, const wchar_t** labels, unsigned count) {
    LevelControlBridge& owner = LevelControlBridge::owner_;
    if (!form || form != owner.labelsForm_ || !labels || count != kSlotLevelItemCount ||
        !owner.vectorBuilt_) return false;
    for (unsigned i = 0u; i < count; ++i)
        if (!owner.items_[0][i].start || !owner.items_[0][i].start[0]) return false;
    // Both native vectors borrow this same set of stable level labels.
    for (unsigned i = 0u; i < count; ++i) labels[i] = owner.items_[0][i].start;
    return true;
}

bool CopyPopulatedLevelControlLabels(unsigned form, unsigned slot,
                                     const wchar_t** labels, unsigned count) {
    LevelControlBridge& owner = LevelControlBridge::owner_;
    if (!form || !labels || count != kSlotLevelItemCount || !owner.vectorBuilt_ ||
        !LevelControlPopulatedFor(form, slot)) return false;
    for (unsigned i = 0u; i < count; ++i)
        if (!owner.items_[slot][i].start || !owner.items_[slot][i].start[0]) return false;
    for (unsigned i = 0u; i < count; ++i) labels[i] = owner.items_[slot][i].start;
    return true;
}

bool SlotLevelFromItem(unsigned item, unsigned* level) {
    if (!level || item > kSlotLevelItemMaxIndex) return false;
    *level = item + 1u;
    return true;
}

bool SlotLevelItemFromLevel(unsigned level, unsigned* item) {
    if (!item || level == 0u || level > kSlotLevelMax) return false;
    *item = level - 1u;
    return true;
}

}  // namespace lss::ui
