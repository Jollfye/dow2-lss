#ifndef LSS_PRODUCT_SESSION_GATE_H
#define LSS_PRODUCT_SESSION_GATE_H

#include <windows.h>
#include <string.h>
#include "../../../../core/session/session_state.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "component_contract.h"
#endif

static inline int LssProductSessionDecisionV1(unsigned required,
                                              LssQuerySessionStateV1Fn query,
                                              LssSessionStateV1* out,
                                              const char** reason) {
    if (reason) *reason = "product_gate_off";
    if (required == 0u) return 1; // legacy lab behaviour is unchanged unless the carrier opts in
    if (reason) *reason = "provider_missing";
    if (!query || !out) return 0;

    memset(out, 0, sizeof(*out));
    if (!query(out, (LssU32)sizeof(*out))) {
        if (reason) *reason = "query_failed";
        return 0;
    }
    if (out->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        out->struct_size < (LssU32)sizeof(*out)) {
        if (reason) *reason = "abi_mismatch";
        return 0;
    }
    if (out->phase != LSS_SESSION_FROZEN) {
        if (reason) *reason = "not_frozen";
        return 0;
    }
    if (out->generation == 0u || out->generation != out->freeze_generation) {
        if (reason) *reason = "generation_mismatch";
        return 0;
    }
    if (out->start_kind == LSS_START_VANILLA_SEARCH ||
        out->global_mode == LSS_MODE_VANILLA) {
        if (reason) *reason = "vanilla_standdown";
        return 0;
    }
    if (!LssSessionAllowsLocalWritesV1(out)) {
        if (reason) *reason = "invalid_snapshot";
        return 0;
    }
    if (!LssProductSessionSnapshotShapeValidV1(out)) {
        if (reason) *reason = "invalid_snapshot_shape";
        return 0;
    }
    if (reason) *reason = "local_frozen";
    return 1;
}

#if !defined(LSS_UNIFIED_RUNTIME)
static inline LssQuerySessionStateV1Fn LssFindSessionStateProviderV1(const char** reason) {
    if (reason) *reason = "provider_missing";
    HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    if (!provider) return 0;
    FARPROC address = GetProcAddress(provider, "LssQuerySessionStateV1");
    if (!address) {
        if (reason) *reason = "query_export_missing";
        return 0;
    }
    if (reason) *reason = "provider_ready";
    return (LssQuerySessionStateV1Fn)address;
}
#endif

// Holds the same-image provider admission for the entire call made by its user.
// In legacy single-component builds the module remains loaded as before.
class LssSessionStateProviderLeaseV1 {
public:
    LssQuerySessionStateV1Fn Find(const char** reason) const {
#if defined(LSS_UNIFIED_RUNTIME)
        if (reason) *reason = "provider_missing";
        if (!lease_.available()) return 0;
        LssQuerySessionStateV1Fn query = lease_.providers().query_session;
        if (!query) {
            if (reason) *reason = "query_export_missing";
            return 0;
        }
        if (reason) *reason = "provider_ready";
        return query;
#else
        return LssFindSessionStateProviderV1(reason);
#endif
    }
private:
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease lease_;
#endif
};

static inline int LssCurrentProductSessionAllowsWritesV1(unsigned required,
                                                          LssSessionStateV1* out,
                                                          const char** reason) {
    if (required == 0u) return LssProductSessionDecisionV1(0u, 0, out, reason);
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = providerLease.Find(&providerReason);
    if (!query) {
        if (reason) *reason = providerReason;
        return 0;
    }
    return LssProductSessionDecisionV1(required, query, out, reason);
}

static inline void LssReadProductSessionRequiredV1(const char* path, unsigned* required,
                                                   const char** source) {
    if (required) *required = 0u;
    if (source) *source = "config_absent";
    if (!path || !path[0] || !required) {
        if (source) *source = "config_path_unresolved";
        return;
    }
    char value[32];
    const char missing[] = "__LSS_PRODUCT_KEY_MISSING__";
    DWORD n = GetPrivateProfileStringA("product", "product_session_required", missing,
                                        value, (DWORD)sizeof(value), path);
    if (lstrcmpA(value, missing) == 0) return;
    while (n > 0u && (value[n - 1u] == ' ' || value[n - 1u] == '\t' ||
                      value[n - 1u] == '\r' || value[n - 1u] == '\n')) value[--n] = '\0';
    unsigned first = 0u;
    while (value[first] == ' ' || value[first] == '\t') ++first;
    if (lstrcmpiA(value + first, "1") == 0) {
        *required = 1u;
        if (source) *source = "config_on";
    } else if (lstrcmpiA(value + first, "0") == 0) {
        *required = 0u;
        if (source) *source = "config_off";
    } else {
        // A malformed explicit product carrier must never quietly re-enable a lab writer.
        *required = 1u;
        if (source) *source = "config_malformed_fail_closed";
    }
}

// Executed by each product module's own self-test host. Runtime callbacks use the same
// decision function, while their module-specific tests exercise the guard before each writer.
static LssSessionStateV1 g_lssProductSessionTestStateV1;
static int g_lssProductSessionTestQueryAnswersV1 = 1;
static inline int __cdecl LssProductSessionFakeQueryV1(LssSessionStateV1* out, LssU32 size) {
    if (!g_lssProductSessionTestQueryAnswersV1 || !out || size < (LssU32)sizeof(*out)) return 0;
    *out = g_lssProductSessionTestStateV1;
    return 1;
}

static inline unsigned LssProductSessionGateSelfTestV1(void) {
    LssSessionStateV1 out;
    const char* why = 0;
    if (!LssProductSessionDecisionV1(0u, 0, &out, &why) ||
        lstrcmpA(why, "product_gate_off") != 0) return 1u;
    if (LssProductSessionDecisionV1(1u, 0, &out, &why) ||
        lstrcmpA(why, "provider_missing") != 0) return 2u;
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    g_lssProductSessionTestQueryAnswersV1 = 0;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "query_failed") != 0) return 3u;
    g_lssProductSessionTestQueryAnswersV1 = 1;
    g_lssProductSessionTestStateV1.abi_version = LSS_SESSION_STATE_ABI_V1 + 1u;
    g_lssProductSessionTestStateV1.struct_size = (LssU32)sizeof(g_lssProductSessionTestStateV1);
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "abi_mismatch") != 0) return 4u;
    g_lssProductSessionTestStateV1.abi_version = LSS_SESSION_STATE_ABI_V1;
    g_lssProductSessionTestStateV1.phase = LSS_SESSION_EDITABLE;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "not_frozen") != 0) return 5u;
    g_lssProductSessionTestStateV1.phase = LSS_SESSION_FROZEN;
    g_lssProductSessionTestStateV1.start_kind = LSS_START_VANILLA_SEARCH;
    g_lssProductSessionTestStateV1.global_mode = LSS_MODE_VANILLA;
    g_lssProductSessionTestStateV1.generation = 4u;
    g_lssProductSessionTestStateV1.freeze_generation = 4u;
    g_lssProductSessionTestStateV1.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    for (LssU32 i = 0u; i < 2u; ++i) {
        g_lssProductSessionTestStateV1.slots[i].kind = LSS_SLOT_EMPTY;
        g_lssProductSessionTestStateV1.slots[i].fields = LSS_SLOT_HAS_KIND;
    }
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "vanilla_standdown") != 0) return 6u;
    g_lssProductSessionTestStateV1.start_kind = LSS_START_LOCAL;
    g_lssProductSessionTestStateV1.global_mode = LSS_MODE_AI;
    g_lssProductSessionTestStateV1.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
                                             LSS_SNAPSHOT_CUSTOM_COMPLETE;
    g_lssProductSessionTestStateV1.generation = 0u;
    g_lssProductSessionTestStateV1.freeze_generation = 0u;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "generation_mismatch") != 0) return 7u;
    g_lssProductSessionTestStateV1.generation = 7u;
    g_lssProductSessionTestStateV1.freeze_generation = 8u;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "generation_mismatch") != 0) return 8u;
    g_lssProductSessionTestStateV1.freeze_generation = 7u;
    g_lssProductSessionTestStateV1.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    g_lssProductSessionTestStateV1.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
        LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    g_lssProductSessionTestStateV1.slots[0].level = 10u;
    g_lssProductSessionTestStateV1.slots[0].gear_count = 1u;
    lstrcpyA(g_lssProductSessionTestStateV1.slots[0].hero, "farseer");
    g_lssProductSessionTestStateV1.slots[1].kind = LSS_SLOT_AI_RANDOM;
    g_lssProductSessionTestStateV1.slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    g_lssProductSessionTestStateV1.slots[1].level = 10u;
    if (!LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "local_frozen") != 0 || out.global_mode != LSS_MODE_AI) return 9u;
    g_lssProductSessionTestStateV1.slots[0].fields = LSS_SLOT_HAS_KIND;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "invalid_snapshot_shape") != 0) return 10u;
    g_lssProductSessionTestStateV1.global_mode = LSS_MODE_SOLO;
    memset(g_lssProductSessionTestStateV1.slots, 0, sizeof(g_lssProductSessionTestStateV1.slots));
    for (LssU32 i = 0u; i < 2u; ++i) {
        g_lssProductSessionTestStateV1.slots[i].kind = LSS_SLOT_EMPTY;
        g_lssProductSessionTestStateV1.slots[i].fields = LSS_SLOT_HAS_KIND;
    }
    if (!LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why) ||
        lstrcmpA(why, "local_frozen") != 0 || out.global_mode != LSS_MODE_SOLO) return 11u;
    g_lssProductSessionTestStateV1.global_mode = LSS_MODE_AI;
    g_lssProductSessionTestStateV1.slots[0].kind = LSS_SLOT_OPEN;
    g_lssProductSessionTestStateV1.slots[1].kind = LSS_SLOT_AI_RANDOM;
    g_lssProductSessionTestStateV1.slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    g_lssProductSessionTestStateV1.slots[1].level = 20u;
    if (!LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why)) return 13u;
    g_lssProductSessionTestStateV1.slots[0].gear[6] = 1u;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why)) return 14u;
    g_lssProductSessionTestStateV1.slots[0].gear[6] = 0u;
    g_lssProductSessionTestStateV1.slots[1].kind = LSS_SLOT_EMPTY;
    g_lssProductSessionTestStateV1.slots[1].fields = LSS_SLOT_HAS_KIND;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, &out, &why)) return 15u;
    if (LssProductSessionDecisionV1(1u, &LssProductSessionFakeQueryV1, 0, &why)) return 12u;
    return 0u;
}

#endif
