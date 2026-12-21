#include "editor_draft.h"
#include "../model/wargear/gear_catalog.h"
#include "../model/heroes/companion_profile.h"
#include "../model/heroes/hero_identity.h"
#include "../model/rules/session_rules.h"
#include <string.h>

namespace lss::ui {

bool DetachedAiDraftMatches(const DetachedAiCustomDraft* draft,
                            const LssSessionStateV1* state) {
    if (!draft) return false;
    const lss::DraftGuardView view = {
        draft->active, draft->slot, draft->stage, draft->generation, draft->heroIndex,
        draft->sourceHeroIndex, draft->sourceLevel, draft->level, draft->gearCount
    };
    return lss::DraftMatches(&view, state);
}

EditorDraftOwner::EditorDraftOwner(EditorDraftPorts ports)
    : draft_{}, revision_(0u), ports_(ports) {}

void EditorDraftOwner::MarkChanged() {
    if (ports_.beforeRevision) ports_.beforeRevision();
    ++revision_;
    if (revision_ == 0u) ++revision_;
    draft_.revision = revision_;
}

void EditorDraftOwner::ClearAfterNativeGuard() {
    memset(&draft_, 0, sizeof(draft_));
    draft_.heroIndex = 9u;
    draft_.sourceHeroIndex = 9u;
    MarkChanged();
}

void EditorDraftOwner::CaptureNativePaint(unsigned hero, unsigned race, unsigned ordinal,
                                         unsigned definition, const void* paint,
                                         bool countExplicitPreview, const HeroPaintScheme& scheme) {
    draft_.hasPaint = true;
    draft_.paintRace = race;
    draft_.paintOrdinal = ordinal;
    draft_.paintDefinition = definition;
    draft_.paintScheme = scheme;
    memcpy(draft_.paintPreview, paint, sizeof(draft_.paintPreview));
    draft_.stagedProfileValid[hero] = true;
    draft_.stagedProfileHasPaint[hero] = true;
    draft_.stagedProfilePaintRace[hero] = race;
    draft_.stagedProfilePaintOrdinal[hero] = ordinal;
    draft_.stagedProfilePaintDefinition[hero] = definition;
    draft_.stagedProfilePaintScheme[hero] = scheme;
    if (countExplicitPreview && ports_.reportExplicitPaint) ports_.reportExplicitPaint();
    MarkChanged();
}

void EditorDraftOwner::CaptureVerifiedReadyCells(const unsigned cells[7]) {
    draft_.hasGearCells = true;
    memcpy(draft_.gearCells, cells, sizeof(draft_.gearCells));
}

void EditorDraftOwner::StageNativeCurrentRecord(const DetachedAiCustomDraft& before,
                                                const unsigned gear[7], unsigned count,
                                                const unsigned cells[7]) {
    DetachedAiCustomDraft next = before;
    memcpy(next.gear, gear, sizeof(next.gear));
    next.gearCount = count;
    next.hasGear = true;
    next.hasGearCells = true;
    memcpy(next.gearCells, cells, sizeof(next.gearCells));
    draft_ = next;
    MarkChanged();
}

void EditorDraftOwner::RollbackNativeCurrentRecord(const DetachedAiCustomDraft& before) {
    draft_ = before;
    MarkChanged();
}

void EditorDraftOwner::AdoptNormalizedGear(const DetachedAiCustomDraft& before,
                                           const unsigned gear[7], unsigned count,
                                           const unsigned cells[7]) {
    DetachedAiCustomDraft next = before;
    next.hasGear = true;
    next.hasGearCells = true;
    next.gearCount = count;
    memcpy(next.gear, gear, sizeof(next.gear));
    memcpy(next.gearCells, cells, sizeof(next.gearCells));
    draft_ = next;
    MarkChanged();
}

void EditorDraftOwner::RollbackNormalizationAfterOwnerProof(const DetachedAiCustomDraft& before) {
    draft_ = before;
    MarkChanged();
}

void EditorDraftOwner::RollbackLegacyGearProjection(const DetachedAiCustomDraft& before,
                                                   unsigned failedRevision) {
    draft_ = before;
    revision_ = failedRevision;
    draft_.revision = failedRevision;
}

void EditorDraftOwner::ReturnToHeroAfterNativeBack() {
    draft_.stage = 1u;
    MarkChanged();
}

void EditorDraftOwner::RollbackLevelAfterPublishFailure(unsigned priorLevel) {
    draft_.level = priorLevel;
    MarkChanged();
}

void EditorDraftOwner::RollbackHeroAfterPreviewFailure(const DetachedAiCustomDraft& before) {
    draft_ = before;
    MarkChanged();
}

static void DetachedAiDraftRemoveCell(DetachedAiCustomDraft* draft, unsigned cellClass) {
    if (!draft || cellClass >= 5u) return;
    for (unsigned i = 0u; i < draft->gearCount;) {
        const NativeGearRule* rule = NativeGearRuleFor(draft->gear[i]);
        if (rule && rule->cellClass == cellClass) {
            for (unsigned j = i; j + 1u < draft->gearCount; ++j)
                draft->gear[j] = draft->gear[j + 1u];
            --draft->gearCount;
            draft->gear[draft->gearCount] = 0u;
        } else ++i;
    }
}

static unsigned DetachedAiDraftCellCount(const DetachedAiCustomDraft* draft, unsigned cellClass) {
    if (!draft || cellClass >= 5u) return 0u;
    unsigned count = 0u;
    for (unsigned i = 0u; i < draft->gearCount; ++i) {
        const NativeGearRule* rule = NativeGearRuleFor(draft->gear[i]);
        if (rule && rule->cellClass == cellClass) ++count;
    }
    return count;
}

static bool DetachedAiDraftOffhandHasProvenMain(const DetachedAiCustomDraft* draft,
                                          unsigned heroIndex) {
    if (!draft || heroIndex >= lss::kHeroCount) return false;
    const NativeGearRule* main = 0;
    unsigned mainCount = 0u;
    for (unsigned i = 0u; i < draft->gearCount; ++i) {
        const NativeGearRule* rule = NativeGearRuleFor(draft->gear[i]);
        if (!rule || rule->hero != heroIndex) return false;
        if (rule->cellClass == NATIVE_GEAR_MAIN) { main = rule; ++mainCount; }
        if (rule->cellClass == NATIVE_GEAR_OFFHAND && rule->hero != heroIndex) return false;
    }
    return mainCount == 1u && main && main->pair == 1;
}

bool EditorDraftOwner::ApplyGearClick(unsigned heroIndex, unsigned ordinal,
                                      bool nativeStageValid) {
    if (!draft_.active ||
        (draft_.stage != 2u && !nativeStageValid) || heroIndex >= lss::kHeroCount ||
        draft_.heroIndex != heroIndex || draft_.gearCount > 7u ||
        ordinal > kCustomGearOrdinalMax || StandalonePrestigeWargearRank(ordinal)) return false;
    DetachedAiCustomDraft next = draft_;
    // This legacy ordinal-only path cannot prove physical positions. Native input stages a
    // complete owned record instead; a profile with an existing map cannot save a lost map.
    next.hasGearCells = false;
    memset(next.gearCells, 0, sizeof(next.gearCells));
    bool selected = false;
    for (unsigned i = 0u; i < next.gearCount; ++i) {
        if (next.gear[i] == ordinal) { selected = true; break; }
    }
    if (selected) {
        const NativeGearRule* removedRule = NativeGearRuleFor(ordinal);
        for (unsigned i = 0u; i < next.gearCount;) {
            if (next.gear[i] == ordinal) {
                for (unsigned j = i; j + 1u < next.gearCount; ++j)
                    next.gear[j] = next.gear[j + 1u];
                --next.gearCount;
                next.gear[next.gearCount] = 0u;
            } else ++i;
        }
        if (removedRule && removedRule->cellClass == NATIVE_GEAR_MAIN &&
            DetachedAiDraftCellCount(&next, NATIVE_GEAR_OFFHAND) != 0u &&
            !DetachedAiDraftOffhandHasProvenMain(&next, heroIndex))
            DetachedAiDraftRemoveCell(&next, NATIVE_GEAR_OFFHAND);
        next.hasGear = true;
        draft_ = next;
        MarkChanged();
        return true;
    }

    const NativeGearRule* choice = NativeGearRuleFor(ordinal);
    if (!choice || choice->hero != heroIndex || next.level < choice->minLevel ||
        choice->cellClass >= 5u) return false;
    // An unknown or cross-hero saved cell makes category occupancy unknowable. It remains
    // removable above, but cannot be combined with a new pick until it has been repaired.
    for (unsigned i = 0u; i < next.gearCount; ++i) {
        const NativeGearRule* existing = NativeGearRuleFor(next.gear[i]);
        if (!existing || existing->hero != heroIndex) return false;
    }
    if (choice->cellClass == NATIVE_GEAR_OFFHAND &&
        !DetachedAiDraftOffhandHasProvenMain(&next, heroIndex)) return false;

    if (choice->cellClass == NATIVE_GEAR_ACCESSORY) {
        if (DetachedAiDraftCellCount(&next, NATIVE_GEAR_ACCESSORY) >= 3u) return false;
    } else {
        // Armor, commander, main and offhand each occupy one native cell and replace that cell
        // in this single action. No second UI event is required to complete replacement.
        DetachedAiDraftRemoveCell(&next, choice->cellClass);
    }
    if (choice->cellClass == NATIVE_GEAR_MAIN &&
        DetachedAiDraftCellCount(&next, NATIVE_GEAR_OFFHAND) != 0u && choice->pair != 1)
        DetachedAiDraftRemoveCell(&next, NATIVE_GEAR_OFFHAND);
    if (next.gearCount >= 7u) return false;
    next.gear[next.gearCount++] = ordinal;
    next.hasGear = true;
    draft_ = next;
    MarkChanged();
    return true;
}

bool EditorDraftOwner::SelectHero(unsigned slot, unsigned heroIndex,
                               const LssSessionStateV1* state) {
    if (!ports_.readProfile || !ports_.isNativeDefault || !state ||
        slot >= 2u || heroIndex >= lss::kHeroCount || !draft_.active ||
        draft_.slot != slot || !DetachedAiDraftMatches(&draft_, state))
        return false;
    if (heroIndex == draft_.heroIndex) return true;

    // Work on a copy so an unreadable or malformed target profile leaves both the draft and
    // native preview unchanged. Per-hero cache is editor-local; only final Ready persists it.
    DetachedAiCustomDraft next = draft_;
    if (next.heroIndex < lss::kHeroCount) {
        const unsigned previous = next.heroIndex;
        next.stagedProfileValid[previous] = true;
        next.stagedProfileHasGear[previous] = next.hasGear;
        next.stagedProfileLevel[previous] = next.level;
        next.stagedProfileGearCount[previous] = next.gearCount;
        memcpy(next.stagedProfileGear[previous], next.gear, sizeof(next.gear));
        next.stagedProfileHasGearCells[previous] = next.hasGearCells;
        memcpy(next.stagedProfileGearCells[previous], next.gearCells, sizeof(next.gearCells));
        next.stagedProfileHasPaint[previous] = next.hasPaint;
        next.stagedProfilePaintRace[previous] = next.paintRace;
        next.stagedProfilePaintOrdinal[previous] = next.paintOrdinal;
        next.stagedProfilePaintDefinition[previous] = next.paintDefinition;
        next.stagedProfilePaintScheme[previous] = next.paintScheme;
    }

    if (next.stagedProfileValid[heroIndex]) {
        next.level = next.stagedProfileLevel[heroIndex];
        next.hasGear = next.stagedProfileHasGear[heroIndex];
        next.gearCount = next.stagedProfileGearCount[heroIndex];
        memcpy(next.gear, next.stagedProfileGear[heroIndex], sizeof(next.gear));
        next.hasGearCells = next.stagedProfileHasGearCells[heroIndex];
        memcpy(next.gearCells, next.stagedProfileGearCells[heroIndex], sizeof(next.gearCells));
        next.hasPaint = next.stagedProfileHasPaint[heroIndex];
        next.paintRace = next.stagedProfilePaintRace[heroIndex];
        next.paintOrdinal = next.stagedProfilePaintOrdinal[heroIndex];
        next.paintDefinition = next.stagedProfilePaintDefinition[heroIndex];
        next.paintScheme = next.stagedProfilePaintScheme[heroIndex];
        memset(next.paintPreview, 0, sizeof(next.paintPreview));
    } else {
        StoredAiHeroProfile saved;
        const StoredAiHeroProfileResult result =
            ports_.readProfile(slot, heroIndex, &saved);
        if (result != AI_HERO_PROFILE_ABSENT && result != AI_HERO_PROFILE_VALID) return false;
        next.hasGearCells = false;
        memset(next.gearCells, 0, sizeof(next.gearCells));
        // A target with no stored row (including the legacy source tuple) has no saved paint.
        // Stored profiles below replace these defaults before the draft is published.
        next.hasPaint = false;
        next.paintRace = 0u;
        next.paintOrdinal = 0u;
        next.paintDefinition = 0u;
        next.paintScheme = {};
        if (result == AI_HERO_PROFILE_VALID) {
            next.level = saved.level;
            next.hasGear = true;
            next.gearCount = saved.gearCount;
            memcpy(next.gear, saved.gear, sizeof(next.gear));
            next.hasGearCells = saved.hasGearCells;
            memcpy(next.gearCells, saved.gearCells, sizeof(next.gearCells));
            next.hasPaint = saved.hasPaint;
            next.paintRace = saved.hasPaint ? saved.paintRace : 0u;
            next.paintOrdinal = saved.hasPaint ? saved.paintOrdinal : 0u;
            next.paintDefinition = saved.hasPaint ? saved.paintDefinition : 0u;
            next.paintScheme = saved.hasPaint ? saved.paintScheme : HeroPaintScheme{};
        } else if (heroIndex == next.sourceHeroIndex) {
            const LssSessionSlotV1* source = &state->slots[slot];
            if ((source->fields & LSS_SLOT_HAS_LEVEL) == 0u ||
                source->level < 1u || source->level > 20u ||
                ((source->fields & LSS_SLOT_HAS_GEAR) != 0u && source->gear_count > 7u))
                return false;
            next.level = source->level;
            next.hasGear = (source->fields & LSS_SLOT_HAS_GEAR) != 0u &&
                !ports_.isNativeDefault(slot, source);
            next.gearCount = next.hasGear ? source->gear_count : 0u;
            memset(next.gear, 0, sizeof(next.gear));
            if (next.gearCount)
                memcpy(next.gear, source->gear, next.gearCount * sizeof(next.gear[0]));
        } else {
            // A hero without its own saved profile starts at the AI default. No store byte is
            // written while switching heroes or staging this selection.
            next.level = kSessionRandomLevelDefault;
            next.hasGear = false;
            next.gearCount = 0u;
            memset(next.gear, 0, sizeof(next.gear));
        }
        next.stagedProfileValid[heroIndex] = true;
        next.stagedProfileHasGear[heroIndex] = next.hasGear;
        next.stagedProfileLevel[heroIndex] = next.level;
        next.stagedProfileGearCount[heroIndex] = next.gearCount;
        memcpy(next.stagedProfileGear[heroIndex], next.gear, sizeof(next.gear));
        next.stagedProfileHasGearCells[heroIndex] = next.hasGearCells;
        memcpy(next.stagedProfileGearCells[heroIndex], next.gearCells, sizeof(next.gearCells));
        next.stagedProfileHasPaint[heroIndex] = next.hasPaint;
        next.stagedProfilePaintRace[heroIndex] = next.paintRace;
        next.stagedProfilePaintOrdinal[heroIndex] = next.paintOrdinal;
        next.stagedProfilePaintDefinition[heroIndex] = next.paintDefinition;
        next.stagedProfilePaintScheme[heroIndex] = next.paintScheme;
        memset(next.paintPreview, 0, sizeof(next.paintPreview));
    }
    next.heroIndex = heroIndex;
    draft_ = next;
    MarkChanged();
    return true;
}

bool EditorDraftOwner::Begin(unsigned slot, unsigned heroIndex, const LssSessionStateV1* state) {
    if (!ports_.readProfile || !ports_.heroIndex || !ports_.isNativeDefault || draft_.active) return false;
    if ((state->slots[slot].fields & LSS_SLOT_HAS_GEAR) != 0u &&
        state->slots[slot].gear_count > 7u) return false;
    const int savedHero = (state->slots[slot].fields & LSS_SLOT_HAS_HERO) ?
        ports_.heroIndex(state->slots[slot].hero) : -1;
    if ((savedHero >= 0 && heroIndex != 9u && heroIndex != (unsigned)savedHero) ||
        (savedHero < 0 && heroIndex != 9u)) return false;
    // Do not publish a draft or advance its revision if the profile owner
    // cannot prove this hero's saved data.
    DetachedAiCustomDraft next = {};
    next.active = true;
    next.slot = slot;
    next.stage = 1u;
    next.generation = state->generation;
    next.heroIndex = savedHero >= 0 ? (unsigned)savedHero : 9u;
    next.sourceHeroIndex = savedHero >= 0 ? (unsigned)savedHero : 9u;
    next.sourceLevel = state->slots[slot].level;
    next.level = state->slots[slot].level;
    if ((state->slots[slot].fields & LSS_SLOT_HAS_GEAR) != 0u && savedHero >= 0 &&
        !ports_.isNativeDefault(slot, &state->slots[slot])) {
        next.hasGear = true;
        next.gearCount = state->slots[slot].gear_count;
        memcpy(next.gear, state->slots[slot].gear, sizeof(next.gear));
    }
    if (savedHero >= 0) {
        StoredAiHeroProfile saved;
        const StoredAiHeroProfileResult profileResult =
            ports_.readProfile(slot, (unsigned)savedHero, &saved);
        if (profileResult != AI_HERO_PROFILE_ABSENT && profileResult != AI_HERO_PROFILE_VALID)
            return false;
        if (profileResult == AI_HERO_PROFILE_VALID) {
            if (saved.hasGearCells && (saved.gearCount != next.gearCount ||
                memcmp(saved.gear, next.gear, sizeof(saved.gear)) != 0)) return false;
            next.hasGearCells = saved.hasGearCells;
            memcpy(next.gearCells, saved.gearCells, sizeof(next.gearCells));
            next.stagedProfileHasGearCells[savedHero] = saved.hasGearCells;
            memcpy(next.stagedProfileGearCells[savedHero], saved.gearCells,
                sizeof(next.gearCells));
            next.hasPaint = saved.hasPaint;
            next.paintRace = saved.hasPaint ? saved.paintRace : 0u;
            next.paintOrdinal = saved.hasPaint ? saved.paintOrdinal : 0u;
            next.paintDefinition = saved.hasPaint ? saved.paintDefinition : 0u;
            next.paintScheme = saved.hasPaint ? saved.paintScheme : HeroPaintScheme{};
            next.stagedProfileValid[savedHero] = true;
            next.stagedProfileHasGear[savedHero] = next.hasGear;
            next.stagedProfileLevel[savedHero] = next.level;
            next.stagedProfileGearCount[savedHero] = next.gearCount;
            memcpy(next.stagedProfileGear[savedHero], next.gear, sizeof(next.gear));
            next.stagedProfileHasPaint[savedHero] = saved.hasPaint;
            next.stagedProfilePaintRace[savedHero] = saved.hasPaint ? saved.paintRace : 0u;
            next.stagedProfilePaintOrdinal[savedHero] = saved.hasPaint ? saved.paintOrdinal : 0u;
            next.stagedProfilePaintDefinition[savedHero] = saved.hasPaint ?
                saved.paintDefinition : 0u;
            next.stagedProfilePaintScheme[savedHero] = next.paintScheme;
        }
    }
    draft_ = next;
    MarkChanged();
    return true;
}

bool EditorDraftOwner::EnterGear(unsigned stage, unsigned heroIndex) {
    if (stage != 2u || heroIndex >= lss::kHeroCount || heroIndex != draft_.heroIndex ||
        draft_.stage != 1u) return false;
    draft_.stage = 2u;
    // Entering the gear screen establishes an explicit empty draft when this hero has no
    // hydrated gear list. This records the user's current selection state; the separate
    // native legality gate still decides whether an empty/default set may be committed.
    if (!draft_.hasGear) {
        draft_.hasGear = true;
        draft_.gearCount = 0u;
        memset(draft_.gear, 0, sizeof(draft_.gear));
    }
    MarkChanged();
    return true;
}

bool EditorDraftOwner::SetLevel(unsigned stage, unsigned heroIndex, unsigned gearOrdinal) {
    if (stage != 1u || draft_.stage != 1u ||
        heroIndex != draft_.heroIndex || gearOrdinal < 1u || gearOrdinal > 20u)
        return false;
    draft_.level = gearOrdinal;
    MarkChanged();
    return true;
}

}  // namespace lss::ui
