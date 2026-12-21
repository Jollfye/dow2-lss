#include "companion_slot_controls.h"

#include <stddef.h>

namespace lss::ui {

#if defined(__i386__) || defined(_M_IX86)
static_assert(sizeof(VecElem) == 12u && offsetof(VecElem, start) == 0u &&
              offsetof(VecElem, pad) == 4u, "native string-record ABI");
static_assert(sizeof(VecIn) == 8u && offsetof(VecIn, begin) == 0u &&
              offsetof(VecIn, end) == 4u, "native vector-header ABI");
#endif

void CompanionSlotControls::EnsureBuilt() {
    if (built_) return;
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        items_[slot][0].start = kSlotKindCaptions[slot];
        for (unsigned item = 0u; item < 4u; ++item)
            items_[slot][item + 1u].start = kSlotKindLabels[item];
        for (unsigned item = 0u; item < kSlotItemCount; ++item) {
            items_[slot][item].pad[0] = 0u;
            items_[slot][item].pad[1] = 0u;
        }
        vectors_[slot].begin = &items_[slot][0];
        vectors_[slot].end = &items_[slot][kSlotItemCount];
    }
    built_ = true;
}

void CompanionSlotControls::ApplyLocalizedLabel(unsigned labelIndex, const wchar_t* stableText) {
    if (!built_ || labelIndex >= 4u || !stableText) return;
    for (unsigned slot = 0u; slot < 2u; ++slot)
        items_[slot][labelIndex + 1u].start = stableText;
}

int CompanionSlotControls::Populate(unsigned form, unsigned slot,
                                    const CompanionPopulatePorts& ports) {
    if (slot >= 2u) return -1;
    if (!ports.prepare(ports.context)) return -1;
    EnsureBuilt();
    ports.localize(ports.context, form);
    const VecIn* const vector = &vectors_[slot];
    ports.before(ports.context, form, slot, vector);
    const unsigned char al = ports.invoke(ports.context, form, slot, vector);
    populateAl_[slot] = (int)al;
    if (al != 0u) populatedForm_[slot] = form;
    ports.after(ports.context, form, slot, vector, al);
    return (int)al;
}

int CompanionSlotControls::Select(unsigned form, unsigned slot, unsigned item,
                                  const CompanionSelectPorts& ports) {
    if (slot >= 2u || item == 0u || item > kSlotItemMaxIndex) return -1;
    if (!ports.prepare(ports.context)) return -1;
    const VecIn* const vector = &vectors_[slot];
    ports.before(ports.context, form, slot, vector);
    const unsigned char al = ports.invoke(ports.context, form, slot, item);
    ports.after(ports.context, form, slot, item, vector, al);
    return (int)al;
}

void CompanionSlotControls::PopulateOrReuse(unsigned form, unsigned slot,
                                             const CompanionVisiblePorts& ports) {
    if (PopulatedFor(form, slot)) {
        ports.reused(ports.context, form, slot);
        return;
    }
    if (Populate(form, slot, ports.populate) <= 0) return;
    const unsigned item = ports.itemFromStore(ports.context, slot);
    if (item >= 1u && item <= kSlotItemMaxIndex)
        (void)Select(form, slot, item, ports.select);
}

bool CompanionSlotControls::PopulatedFor(unsigned form, unsigned slot) const {
    return slot < 2u && populatedForm_[slot] == form && populateAl_[slot] == 1;
}

CompanionSlotStatus CompanionSlotControls::Status(unsigned slot) const {
    if (slot >= 2u) return CompanionSlotStatus{ 0u, -1 };
    return CompanionSlotStatus{ populatedForm_[slot], populateAl_[slot] };
}

void CompanionSlotControls::ResetPopulatedForms() {
    populatedForm_[0] = populatedForm_[1] = 0u;
}

void CompanionSlotControls::ResetPopulateAls() {
    populateAl_[0] = populateAl_[1] = -1;
}

}  // namespace lss::ui
