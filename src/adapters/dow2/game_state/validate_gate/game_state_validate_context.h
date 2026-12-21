#ifndef LSS_GAME_STATE_VALIDATE_CONTEXT_H
#define LSS_GAME_STATE_VALIDATE_CONTEXT_H

// V1 cross-module contract for the game-state telemetry's active GameInfo::Validate body.
// Callers seed abi_version/struct_size before querying; success means the
// current thread is inside the game-state telemetry's original-body call with the exact
// same GameInfo and argument values.
#define LSS_VALIDATE_CALLER_CONTEXT_ABI_V1 1u
#define LSS_VALIDATE_CALLER_CONTEXT_MAGIC_V1 0x56414C31u
#define LSS_VALIDATE_CALLER_CONTEXT_EXPORT_V1 "LssQueryValidateCallerContextV1"
#define LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V1 1u
#define LSS_VALIDATE_CALLER_CONTEXT_DIAG_EXPORT_V1 "LssQueryValidateCallerContextDiagV1"
#define LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2 2u
#define LSS_VALIDATE_CALLER_CONTEXT_DIAG_EXPORT_V2 "LssQueryValidateCallerContextDiagV2"

enum LssValidateCallerContextFailureV1 {
    LSS_VALIDATE_CONTEXT_FAIL_NONE = 0u,
    LSS_VALIDATE_CONTEXT_FAIL_TLS_UNAVAILABLE = 1u,
    LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_MISSING = 2u,
    LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_UNREADABLE = 3u,
    LSS_VALIDATE_CONTEXT_FAIL_MAGIC_MISMATCH = 4u,
    LSS_VALIDATE_CONTEXT_FAIL_ABI_MISMATCH = 5u,
    LSS_VALIDATE_CONTEXT_FAIL_SIZE_MISMATCH = 6u,
    LSS_VALIDATE_CONTEXT_FAIL_INACTIVE = 7u,
    LSS_VALIDATE_CONTEXT_FAIL_FRAME_INVALID = 8u,
    LSS_VALIDATE_CONTEXT_FAIL_BODY_MISSING = 9u,
    LSS_VALIDATE_CONTEXT_FAIL_BODY_MISMATCH = 10u,
    LSS_VALIDATE_CONTEXT_FAIL_THREAD_MISMATCH = 11u,
    LSS_VALIDATE_CONTEXT_FAIL_GAMEINFO_MISMATCH = 12u,
    LSS_VALIDATE_CONTEXT_FAIL_STRICT_MISMATCH = 13u,
    LSS_VALIDATE_CONTEXT_FAIL_OUTCODE_MISMATCH = 14u
};

typedef struct LssValidateCallerContextV1 {
    unsigned abi_version;
    unsigned struct_size;
    unsigned native_caller;
    unsigned thread_id;
    unsigned active;
    unsigned frame_valid;
} LssValidateCallerContextV1;

typedef int (__cdecl *LssQueryValidateCallerContextV1Fn)(
    void* game_info, int strict_teams, int* out_code,
    LssValidateCallerContextV1* context);

// Separate diagnostic ABI. It leaves the V1 24-byte decision record unchanged
// and returns the exact first predicate that denied the active TLS context.
typedef struct LssValidateCallerContextDiagV1 {
    unsigned abi_version;
    unsigned struct_size;
    unsigned query_id;
    unsigned query_thread_id;
    unsigned query_game_info;
    unsigned query_strict_teams;
    unsigned query_out_code;
    unsigned query_result;
    unsigned failure_code;
    unsigned tls_index;
    unsigned tls_available;
    unsigned context_present;
    unsigned context_readable;
    unsigned context_magic;
    unsigned context_abi_version;
    unsigned context_struct_size;
    unsigned context_native_caller;
    unsigned context_thread_id;
    unsigned context_active;
    unsigned context_frame_valid;
    unsigned context_body;
    unsigned current_body;
    unsigned context_game_info;
    unsigned context_strict_teams;
    unsigned context_out_code;
} LssValidateCallerContextDiagV1;

typedef int (__cdecl *LssQueryValidateCallerContextDiagV1Fn)(
    void* game_info, int strict_teams, int* out_code, unsigned query_id,
    LssValidateCallerContextDiagV1* diagnostic);

// V2 preserves the complete V1 diagnostic prefix and adds proof of the
// game-state telemetry-verified native wrapper return. V1 decision ABI above stays 24 bytes.
typedef struct LssValidateCallerContextDiagV2 {
    unsigned abi_version;
    unsigned struct_size;
    unsigned query_id;
    unsigned query_thread_id;
    unsigned query_game_info;
    unsigned query_strict_teams;
    unsigned query_out_code;
    unsigned query_result;
    unsigned failure_code;
    unsigned tls_index;
    unsigned tls_available;
    unsigned context_present;
    unsigned context_readable;
    unsigned context_magic;
    unsigned context_abi_version;
    unsigned context_struct_size;
    unsigned context_native_caller;
    unsigned context_thread_id;
    unsigned context_active;
    unsigned context_frame_valid;
    unsigned context_body;
    unsigned current_body;
    unsigned context_game_info;
    unsigned context_strict_teams;
    unsigned context_out_code;
    unsigned context_wrapper_caller;
    unsigned context_wrapper_caller_verified;
} LssValidateCallerContextDiagV2;

typedef int (__cdecl *LssQueryValidateCallerContextDiagV2Fn)(
    void* game_info, int strict_teams, int* out_code, unsigned query_id,
    LssValidateCallerContextDiagV2* diagnostic);

#endif // LSS_GAME_STATE_VALIDATE_CONTEXT_H
