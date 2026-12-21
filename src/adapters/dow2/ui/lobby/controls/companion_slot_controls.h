#ifndef LSS_COMPANION_SLOT_CONTROLS_H
#define LSS_COMPANION_SLOT_CONTROLS_H

#include "../../../../../ui/lobby/lobby_mode_selection.h"
#include "../../controls/native_control_types.h"
#include "../../../../../core/model/rules/session_rules.h"
#include "../../../../../core/model/rules/last_stand_settings.h"

namespace lss::ui {

struct CompanionSlotStatus { unsigned populatedForm; int populateAl; };

// Ports and their context are borrowed for one synchronous operation only.
struct CompanionPopulatePorts {
    void* context;
    bool (*prepare)(void*);
    void (*localize)(void*, unsigned form);
    void (*before)(void*, unsigned form, unsigned slot, const VecIn*);
    unsigned char (*invoke)(void*, unsigned form, unsigned slot, const VecIn*);
    void (*after)(void*, unsigned form, unsigned slot, const VecIn*, unsigned char al);
};

struct CompanionSelectPorts {
    void* context;
    bool (*prepare)(void*);
    void (*before)(void*, unsigned form, unsigned slot, const VecIn*);
    unsigned char (*invoke)(void*, unsigned form, unsigned slot, unsigned item);
    void (*after)(void*, unsigned form, unsigned slot, unsigned item,
                  const VecIn*, unsigned char al);
};

struct CompanionVisiblePorts {
    CompanionPopulatePorts populate;
    CompanionSelectPorts select;
    void* context;
    unsigned (*itemFromStore)(void*, unsigned slot);
    void (*reused)(void*, unsigned form, unsigned slot);
};

// The lobby owns the observations; the configuration service owns the write.
// Both callbacks and their context are borrowed only for this synchronous call.
struct CompanionKindPersistencePorts {
    void* context;
    bool (*copy)(void*, lss::LastStandSettings*, unsigned*);
    bool (*commit)(void*, const lss::LastStandSettings&, unsigned, const char**);
};

enum class CompanionKindPersistenceResult { Unarmed, Invalid, Unchanged, Disabled, Saved, Refused };

inline LssSlotKindV1 CompanionKindFromItem(unsigned item) {
    switch (item) {
    case 1u: return LSS_SLOT_AI_RANDOM;
    case 2u: return LSS_SLOT_AI_CUSTOM;
    case 3u: return LSS_SLOT_EMPTY;
    case 4u: return LSS_SLOT_OPEN;
    default: return LSS_SLOT_UNKNOWN;
    }
}

class CompanionKindPersistence {
public:
    constexpr CompanionKindPersistence() : forms_{0u, 0u}, items_{0u, 0u} {}

    // Populate starts a new observation even if the native select later fails.
    void Reset(unsigned slot) {
        if (slot < 2u) { forms_[slot] = 0u; items_[slot] = 0u; }
    }
    void Arm(unsigned form, unsigned slot, unsigned item) {
        if (form && slot < 2u && CompanionKindFromItem(item) != LSS_SLOT_UNKNOWN) {
            forms_[slot] = form;
            items_[slot] = item;
        }
    }
    bool KindChanged(unsigned form, unsigned slot, unsigned item) const {
        return form && slot < 2u && forms_[slot] == form && items_[slot] != item;
    }
    CompanionKindPersistenceResult Observe(unsigned form, const unsigned items[2], bool enabled,
                                           const CompanionKindPersistencePorts& ports,
                                           const char** why) {
        if (!items || !form || forms_[0] != form || forms_[1] != form)
            return CompanionKindPersistenceResult::Unarmed;
        const LssSlotKindV1 first = CompanionKindFromItem(items[0]);
        const LssSlotKindV1 second = CompanionKindFromItem(items[1]);
        if (!lss::AiLobbyCompositionValid(first, second))
            return CompanionKindPersistenceResult::Invalid;
        if (items_[0] == items[0] && items_[1] == items[1])
            return CompanionKindPersistenceResult::Unchanged;
        // A refused change is not retried on every poll. A later choice or
        // freshly populated form is a new observation and may try again.
        items_[0] = items[0]; items_[1] = items[1];
        if (!enabled) return CompanionKindPersistenceResult::Disabled;
        lss::LastStandSettings candidate;
        unsigned revision = 0u;
        if (!ports.copy(ports.context, &candidate, &revision)) {
            if (why) *why = "configuration_owner_unavailable";
            return CompanionKindPersistenceResult::Refused;
        }
        if (candidate.companions[0].kind == first && candidate.companions[1].kind == second)
            return CompanionKindPersistenceResult::Unchanged;
        candidate.companions[0].kind = first;
        candidate.companions[1].kind = second;
        return ports.commit(ports.context, candidate, revision, why)
            ? CompanionKindPersistenceResult::Saved : CompanionKindPersistenceResult::Refused;
    }

private:
    unsigned forms_[2], items_[2];
};

// One DLL-lifetime owner supplies stable native vector headers and records.
// Form values are identity observations, not retained native form pointers.
class CompanionSlotControls {
public:
    constexpr CompanionSlotControls()
        : items_{}, vectors_{}, built_(false), populateAl_{-1, -1},
          populatedForm_{0u, 0u} {}
    CompanionSlotControls(const CompanionSlotControls&) = delete;
    CompanionSlotControls& operator=(const CompanionSlotControls&) = delete;
    CompanionSlotControls(CompanionSlotControls&&) = delete;
    CompanionSlotControls& operator=(CompanionSlotControls&&) = delete;

    void EnsureBuilt();
    bool Built() const { return built_; }
    void ApplyLocalizedLabel(unsigned labelIndex, const wchar_t* stableText);
    int Populate(unsigned form, unsigned slot, const CompanionPopulatePorts& ports);
    int Select(unsigned form, unsigned slot, unsigned item, const CompanionSelectPorts& ports);
    void PopulateOrReuse(unsigned form, unsigned slot, const CompanionVisiblePorts& ports);
    bool PopulatedFor(unsigned form, unsigned slot) const;
    CompanionSlotStatus Status(unsigned slot) const;
    void ResetPopulatedForms();
    void ResetPopulateAls();

private:
    VecElem items_[2][kSlotItemCount];
    VecIn vectors_[2];
    bool built_;
    int populateAl_[2];
    unsigned populatedForm_[2];

    friend struct CompanionSlotControlsTestAccess;
};

}  // namespace lss::ui

#endif
