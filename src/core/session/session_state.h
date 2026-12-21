#ifndef LSS_CORE_SESSION_STATE_H
#define LSS_CORE_SESSION_STATE_H

// Same-process ABI shared by the lobby UI and the lobby/simulation writers.
// Keep this POD fixed-width and versioned; callers must check version and size.
typedef unsigned int LssU32;

enum LssSessionPhaseV1 {
    LSS_SESSION_EDITABLE = 1,
    LSS_SESSION_FROZEN = 2
};
enum LssStartKindV1 {
    LSS_START_NONE = 0,
    LSS_START_LOCAL = 1,
    LSS_START_VANILLA_SEARCH = 2
};
enum LssGlobalModeV1 {
    LSS_MODE_VANILLA = 0,
    LSS_MODE_SOLO = 1,
    LSS_MODE_AI = 2
};
enum LssSlotKindV1 {
    LSS_SLOT_UNKNOWN = 0,
    LSS_SLOT_EMPTY = 1,
    LSS_SLOT_HUMAN = 2,
    LSS_SLOT_AI_RANDOM = 3,
    LSS_SLOT_AI_CUSTOM = 4,
    LSS_SLOT_OPEN = 5
};
enum LssSlotFieldV1 {
    LSS_SLOT_HAS_KIND = 1u,
    LSS_SLOT_HAS_LEVEL = 2u,
    LSS_SLOT_HAS_HERO = 4u,
    LSS_SLOT_HAS_GEAR = 8u
};
enum LssSnapshotValidityV1 {
    LSS_SNAPSHOT_SELECTION_VALID = 1u,
    LSS_SNAPSHOT_TUPLE_VALID = 2u,
    LSS_SNAPSHOT_CUSTOM_COMPLETE = 4u,
    LSS_SNAPSHOT_RANDOM_HERO_ACCESS_KNOWN = 8u
};
// A frozen host Start carries the stock selector's per-hero access decisions.
// Bits 8..15 follow LastStandHeroId, independently of selector or SCAR order.
#define LSS_RANDOM_HERO_ACCESS_SHIFT 8u
#define LSS_RANDOM_HERO_ACCESS_MASK 0xFFu

typedef struct LssSessionSlotV1 {
    LssU32 kind;
    LssU32 fields;
    LssU32 level;
    LssU32 gear_count;
    char hero[32];       // canonical custom hero token, including NUL; empty for AI_RANDOM
    LssU32 gear[7];      // custom numeric wargear IDs; zeroed for AI_RANDOM
} LssSessionSlotV1;

typedef struct LssSessionStateV1 {
    LssU32 abi_version;
    LssU32 struct_size;
    LssU32 phase;
    LssU32 start_kind;
    LssU32 global_mode;
    LssU32 legacy_mode;
    LssU32 generation;
    LssU32 freeze_generation;
    LssU32 validity;
    LssSessionSlotV1 slots[2];
} LssSessionStateV1;

static inline LssU32 LssRandomHeroAccessMaskV1(const LssSessionStateV1* s) {
    return (s->validity >> LSS_RANDOM_HERO_ACCESS_SHIFT) & LSS_RANDOM_HERO_ACCESS_MASK;
}

#define LSS_SESSION_STATE_ABI_V1 1u
typedef int (__cdecl *LssQuerySessionStateV1Fn)(LssSessionStateV1* out, LssU32 out_size);
typedef int (__cdecl *LssPollEditableSessionV1Fn)(void);

static __inline int LssSessionAllowsLocalWritesV1(const LssSessionStateV1* s) {
    return s && s->abi_version == LSS_SESSION_STATE_ABI_V1 &&
           s->struct_size >= (LssU32)sizeof(LssSessionStateV1) &&
           s->phase == LSS_SESSION_FROZEN && s->start_kind == LSS_START_LOCAL &&
           (s->global_mode == LSS_MODE_SOLO || s->global_mode == LSS_MODE_AI) &&
           (s->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) ==
               (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID);
}

// Validate the copied tuple independently of its native transport.
static inline int LssProductSessionSnapshotShapeValidV1(const LssSessionStateV1* s) {
    if (!s || s->generation == 0u || s->generation != s->freeze_generation) return 0;
    if (s->global_mode == LSS_MODE_SOLO) {
        for (LssU32 i = 0u; i < 2u; ++i)
            if (s->slots[i].kind != LSS_SLOT_EMPTY || s->slots[i].fields != LSS_SLOT_HAS_KIND)
                return 0;
        return 1;
    }
    if (s->global_mode != LSS_MODE_AI) return 0;
    LssU32 ai = 0u, vacant = 0u, open = 0u, human = 0u;
    for (LssU32 i = 0u; i < 2u; ++i) {
        const LssSessionSlotV1* slot = &s->slots[i];
        if (!(slot->fields & LSS_SLOT_HAS_KIND)) return 0;
        if (slot->kind == LSS_SLOT_EMPTY || slot->kind == LSS_SLOT_OPEN ||
            slot->kind == LSS_SLOT_HUMAN) {
            if (slot->fields != LSS_SLOT_HAS_KIND) return 0;
            if (slot->kind == LSS_SLOT_HUMAN) {
                ++human;
            } else {
                ++vacant;
                if (slot->kind == LSS_SLOT_OPEN) ++open;
            }
            if (slot->kind != LSS_SLOT_EMPTY) {
                if (slot->level != 0u || slot->gear_count != 0u) return 0;
                for (LssU32 j = 0u; j < sizeof(slot->hero); ++j)
                    if (slot->hero[j] != 0) return 0;
                for (LssU32 j = 0u; j < 7u; ++j)
                    if (slot->gear[j] != 0u) return 0;
            }
        } else if (slot->kind == LSS_SLOT_AI_RANDOM) {
            ++ai;
            if (slot->fields != (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL) ||
                slot->level < 1u || slot->level > 20u || slot->hero[0] != '\0' ||
                slot->gear_count != 0u) return 0;
        } else if (slot->kind == LSS_SLOT_AI_CUSTOM) {
            ++ai;
            if (slot->fields != (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                                 LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR) ||
                slot->level < 1u || slot->level > 20u || slot->hero[0] == '\0' ||
                slot->gear_count > 7u || !(s->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE)) return 0;
            LssU32 nul = 0u;
            while (nul < sizeof(slot->hero) && slot->hero[nul] != '\0') ++nul;
            if (nul == sizeof(slot->hero)) return 0;
        } else {
            return 0;
        }
    }
    if (human == 0u) return ai != 0u && vacant <= 1u;
    return (human == 1u && vacant <= 1u && open == 0u) ||
           (human == 2u && ai == 0u && vacant == 0u && open == 0u);
}

#ifndef LSS_STANDALONE_SESSION_PROVIDER_MODULE
#define LSS_STANDALONE_SESSION_PROVIDER_MODULE "LSS.dll"
#endif

#endif
