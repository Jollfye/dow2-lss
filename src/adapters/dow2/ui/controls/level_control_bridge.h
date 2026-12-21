#ifndef LSS_UI_LEVEL_CONTROL_BRIDGE_H
#define LSS_UI_LEVEL_CONTROL_BRIDGE_H

#include "native_control_types.h"
#include "../../../../ui/controls/level_control_labels.h"

namespace lss::ui {

const unsigned kSlotLevelItemMaxIndex = kSlotLevelItemCount - 1u;
const unsigned kSlotLevelFormatCap = 0x100u;

struct LevelControlStatus { unsigned populatedForm; int populateAl; };

// The vector is borrowed only for the immediately following native populate call.
const VecIn* PrepareLevelControlItems(unsigned form, unsigned slot);
void RecordLevelControlPopulate(unsigned form, unsigned slot, unsigned char al);
bool LevelControlPopulatedFor(unsigned form, unsigned slot);
LevelControlStatus ReadLevelControlStatus(unsigned slot);
void InvalidateLevelControl(unsigned slot);
void ResetLevelControlObservations();
bool SlotLevelFromItem(unsigned item, unsigned* level);
bool SlotLevelItemFromLevel(unsigned level, unsigned* item);
// Copies borrowed pointers to the stable labels actually populated on this lobby form.
bool CopyPopulatedLevelControlLabels(unsigned form, unsigned slot,
                                     const wchar_t** labels, unsigned count);
// Prepared at the admitted lobby lifecycle, independently of companion controls.
bool PrepareSharedLevelControlLabels(unsigned form);
bool CopySharedLevelControlLabels(unsigned form, const wchar_t** labels, unsigned count);

// One private owner lasts for the DLL's lifetime, including the vector headers,
// element arrays and strings the native movie may still reference.
class LevelControlBridge {
    constexpr LevelControlBridge();
    LevelControlBridge(const LevelControlBridge&) = delete;
    LevelControlBridge& operator=(const LevelControlBridge&) = delete;
    void BuildItems();
    void TryNativeLabels(unsigned form);

    static LevelControlBridge owner_;
    VecElem items_[2][kSlotLevelItemCount];
    VecIn vectors_[2];
    bool vectorBuilt_;
    wchar_t nativeLabels_[kSlotLevelItemCount][kSlotLevelFormatCap];
    bool nativeAttempted_;
    unsigned labelsForm_;
    LevelControlStatus status_[2];

    friend const VecIn* PrepareLevelControlItems(unsigned, unsigned);
    friend void RecordLevelControlPopulate(unsigned, unsigned, unsigned char);
    friend bool LevelControlPopulatedFor(unsigned, unsigned);
    friend LevelControlStatus ReadLevelControlStatus(unsigned);
    friend void InvalidateLevelControl(unsigned);
    friend void ResetLevelControlObservations();
    friend bool CopyPopulatedLevelControlLabels(unsigned, unsigned, const wchar_t**, unsigned);
    friend bool PrepareSharedLevelControlLabels(unsigned);
    friend bool CopySharedLevelControlLabels(unsigned, const wchar_t**, unsigned);
    friend struct LevelControlBridgeTestAccess;
};

}  // namespace lss::ui

#endif
