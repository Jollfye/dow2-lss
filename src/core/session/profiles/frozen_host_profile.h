#ifndef LSS_FROZEN_HOST_PROFILE_H
#define LSS_FROZEN_HOST_PROFILE_H

#include "../session_state.h"
#include "../../model/heroes/hero_identity.h"

// Each value describes a possible profile, not the selected native hero.
#define LSS_FROZEN_HOST_PROFILE_ABI_V1 1u
#define LSS_FROZEN_HOST_BANK_ABI_V1 1u
#define LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1 1u
#define LSS_FROZEN_HOST_GEAR_MAX 7u
#define LSS_FROZEN_HOST_ENTRY_ABSENT 0u
#define LSS_FROZEN_HOST_ENTRY_VALID 1u
#define LSS_FROZEN_HOST_ENTRY_REFUSED 2u
// UNBOUND means no bank was supplied; AVAILABLE includes absent/refused entries.
#define LSS_FROZEN_HOST_QUERY_UNAVAILABLE 0
#define LSS_FROZEN_HOST_QUERY_AVAILABLE 1
#define LSS_FROZEN_HOST_QUERY_UNBOUND 2
typedef struct LssFrozenHostProfileV1 {
    LssU32 abi_version, struct_size;
    LssU32 generation, freeze_generation, global_mode;
    LssU32 target;
    LssU32 hero_id; // lss::LastStandHeroId
    LssU32 profile_present, level, gear_count, has_cells;
    LssU32 gear[LSS_FROZEN_HOST_GEAR_MAX];
    LssU32 cells[LSS_FROZEN_HOST_GEAR_MAX];
    LssU32 configuration_revision;
} LssFrozenHostProfileV1;

typedef struct LssFrozenHostProfileEntryV1 {
    LssU32 state, origin;
    LssFrozenHostProfileV1 profile;
} LssFrozenHostProfileEntryV1;

// One copied configuration snapshot. Hero selection and local-human ownership
// are established by the mission from its actual post-stock clone.
typedef struct LssFrozenHostProfileBankV1 {
    LssU32 abi_version, struct_size, generation, freeze_generation;
    LssU32 global_mode, configuration_revision;
    LssFrozenHostProfileEntryV1 profiles[2][lss::kHeroCount];
} LssFrozenHostProfileBankV1;

static __inline int LssFrozenHostBankModeIndexV1(LssU32 mode) {
    return mode == LSS_MODE_SOLO ? 0 : (mode == LSS_MODE_AI ? 1 : -1);
}

typedef int (__cdecl *LssQueryFrozenHostProfileBankV1Fn)(
    LssFrozenHostProfileBankV1* out, LssU32 out_size);
extern "C" int __cdecl LssQueryFrozenHostProfileBankV1(
    LssFrozenHostProfileBankV1* out, LssU32 out_size);

#endif
