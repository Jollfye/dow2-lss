// GameInfo::Validate whole-function entry detour.
//
// Design: the first 17 bytes of Validate (its SEH prologue) are moved into a
// trampoline that is entered through a *normal* 3-argument __stdcall call, so
// the shared SEH-prolog helper builds exactly the frame it would have built in
// place: it derives EBP from the stack pointer at the call and reads its return
// address with `push eax; ret`, which makes the relocated copy position
// independent. The trampoline replays the stolen prologue and jumps back into
// the untouched body at 0x0041A282.
//
// Because the site is a function entry reached only by `call`, a 5-byte jmp to
// this detour is ABI-identical to entering the original function: at entry
// [ESP] = caller return address and [ESP+4..0xC] = the three arguments, which is
// exactly the frame a __stdcall hook expects, and the hook's own `ret 0x0C`
// returns to the caller and cleans the arguments just as the original did.

#include "../hook_support.h"
#include "build_profile.h"
#include "../jsonbuf.h"
#include "../logger.h"
#include "../safe_mem.h"
#include "../snapshot.h"
#include "game_state_validate_context.h"

#include <windows.h>

namespace lss::game_state {

namespace {

typedef unsigned char (__stdcall *ValidateBody)(void* gi, int strictTeams, int* outCode);

// Published before the entry patch is made visible; see ValidateHookInstall().
// Volatile so the publish/store ordering cannot be optimised away.
ValidateBody volatile g_body = 0;
bool          g_installed = false;
bool          g_wrapper_verified = false;
bool          g_entry_patched = false;
bool          g_detour_verified = false;
bool          g_body_trampoline_ready = false;
volatile LONG g_calls = 0;
volatile LONG g_selfcheck_failed = 0;
volatile LONG g_startgame_calls = 0;
volatile LONG g_truncated_lines = 0;
volatile LONG g_validateContextTls = (LONG)TLS_OUT_OF_INDEXES;
const unsigned long kValidateContextMagic = LSS_VALIDATE_CALLER_CONTEXT_MAGIC_V1;

struct ActiveValidateContext {
    unsigned long magic;
    LssValidateCallerContextV1 api;
    ValidateBody body;
    void* gameInfo;
    int strictTeams;
    int* outCode;
    unsigned long wrapperCaller;
    bool wrapperCallerVerified;
    ActiveValidateContext* previous;
};

const unsigned long kExpectedWrapperCaller = 0x004468F5ul;

const char kKindEarly[]     = "EARLY_VALIDATE";
const char kKindStartGame[] = "STARTGAME_VALIDATE";
const char kKindUnknown[]   = "UNKNOWN_VALIDATE";

bool EnsureValidateContextTls() {
    LONG current = InterlockedCompareExchange(&g_validateContextTls, 0, 0);
    if ((DWORD)current != TLS_OUT_OF_INDEXES) return true;
    DWORD allocated = TlsAlloc();
    if (allocated == TLS_OUT_OF_INDEXES) return false;
    LONG previous = InterlockedCompareExchange(&g_validateContextTls,
                                               (LONG)allocated,
                                               (LONG)TLS_OUT_OF_INDEXES);
    if ((DWORD)previous != TLS_OUT_OF_INDEXES) TlsFree(allocated);
    return (DWORD)InterlockedCompareExchange(&g_validateContextTls, 0, 0) !=
           TLS_OUT_OF_INDEXES;
}

bool PushValidateContext(ActiveValidateContext* context, unsigned long caller,
                         ValidateBody body,
                         void* gameInfo, int strictTeams, int* outCode,
                         bool frameValid, unsigned long wrapperCaller,
                         bool wrapperCallerVerified) {
    if (!context || !EnsureValidateContextTls()) return false;
    DWORD index = (DWORD)InterlockedCompareExchange(&g_validateContextTls, 0, 0);
    context->magic = kValidateContextMagic;
    context->api.abi_version = LSS_VALIDATE_CALLER_CONTEXT_ABI_V1;
    context->api.struct_size = (unsigned)sizeof(context->api);
    context->api.native_caller = frameValid ? (unsigned)caller : 0u;
    context->api.thread_id = GetCurrentThreadId();
    context->api.active = 1u;
    context->api.frame_valid = frameValid ? 1u : 0u;
    context->body = body;
    context->gameInfo = gameInfo;
    context->strictTeams = strictTeams;
    context->outCode = outCode;
    context->wrapperCaller = wrapperCallerVerified ? wrapperCaller : 0ul;
    context->wrapperCallerVerified = wrapperCallerVerified;
    context->previous = (ActiveValidateContext*)TlsGetValue(index);
    return TlsSetValue(index, context) != 0;
}

bool PopValidateContext(ActiveValidateContext* context) {
    if (!context) return false;
    context->api.active = 0u;
    DWORD index = (DWORD)InterlockedCompareExchange(&g_validateContextTls, 0, 0);
    if (index == TLS_OUT_OF_INDEXES) return false;
    return TlsSetValue(index, context->previous) != 0;
}

// `entry` is the caller's stack pointer, captured on arrival by
// ValidateDetourEntry (see validate_entry.S) and passed down explicitly, so
// nothing here assumes anything about this function's own stack frame.
void LogSelfCheckFailure(unsigned long ret, void** entry, void* gi,
                         int strictTeams, int* outCode) {
    if (InterlockedIncrement(&g_selfcheck_failed) > 1) return;
    if (!LoggerTracingEnabled()) return;
    JsonBuf j;
    char ts[40];
    LoggerWallClock(ts, sizeof(ts));
    j.raw("{\"ev\":\"self_check_failed\",");
    j.kvDec("t_ms", (long long)LoggerNowMs());
    j.kvStr("ts", ts);
    j.kvHex("ret", ret);
    j.kvHex("entry_ret", (unsigned long)(ULONG_PTR)entry[0]);
    j.kvHex("entry_1", (unsigned long)(ULONG_PTR)entry[1]);
    j.kvHex("entry_2", (unsigned long)(ULONG_PTR)entry[2]);
    j.kvHex("entry_3", (unsigned long)(ULONG_PTR)entry[3]);
    j.kvHex("arg_gi", (unsigned long)(ULONG_PTR)gi);
    j.kvDec("arg_strict", (long long)strictTeams);
    j.kvHex("arg_outcode", (unsigned long)(ULONG_PTR)outCode);
    j.kvStr("effect", "caller_derived_fields_suppressed_for_this_session");
    j.closeObject();
    LogLine(j.c_str());
}

void AppendSlots(JsonBuf& j, const GiSnapshot& s) {
    j.key("slots");
    j.raw("[");
    for (unsigned i = 0; i < s.slotsRead; ++i) {
        if (i) j.raw(",");
        j.raw("{\"i\":");
        j.dec((long long)i);
        j.raw(",\"type\":");
        j.dec((long long)s.slots[i].playerType);
        // Slot + 0x60 is a 64-bit user id: lo dword then hi dword. It is what
        // the engine compares against the local user to pick playerType 1 vs 4.
        j.raw(",\"uid\":\"");
        j.hex(((unsigned long long)s.slots[i].userIdHi << 32) |
              (unsigned long long)s.slots[i].userIdLo, 16);
        j.raw("\"");
        j.raw(",\"team\":");
        j.dec((long long)s.slots[i].team);
        j.raw(",\"ready\":");
        j.dec((long long)s.slots[i].isReady);
        j.raw("}");
    }
    j.raw("],");
}

} // namespace

// Implemented in validate_entry.S. The entry patch jumps here, so this symbol -
// not ValidateDetourImpl - is the hook's ABI boundary. It captures the entry
// stack pointer (which C cannot do reliably: see the comment in that file) and
// forwards it as the fourth argument.
extern "C" unsigned char __stdcall ValidateDetourEntry(void* gi, int strictTeams, int* outCode);

extern "C" unsigned char __stdcall ValidateDetourImpl(void* gi, int strictTeams, int* outCode,
                                                      void** entry) {
    // `entry` is the caller's stack pointer as captured on arrival by
    // ValidateDetourEntry: entry[0] is the native return address and entry[1..3]
    // are the three arguments. For the statically verified early wrapper only,
    // entry[5] is its caller return address; that slot is never trusted from an
    // unverified frame or another caller.
    LONG call_no = InterlockedIncrement(&g_calls);
    unsigned long ret = (unsigned long)(ULONG_PTR)entry[0];

    bool frame_ok = (entry[1] == gi) &&
                    ((int)(ULONG_PTR)entry[2] == strictTeams) &&
                    (entry[3] == (void*)outCode);
    if (!frame_ok) {
        LogSelfCheckFailure(ret, entry, gi, strictTeams, outCode);
        ret = 0;   // suppress caller-derived fields for this call
    }

    const char* kind = kKindUnknown;
    unsigned long wrapper_caller = 0;
    bool wrapper_caller_verified = false;
    if (ret == RuntimeAddr(kRetFromWrapper)) {
        kind = kKindEarly;
        if (frame_ok && g_wrapper_verified &&
            (unsigned long)(ULONG_PTR)entry[5] == kExpectedWrapperCaller) {
            wrapper_caller = (unsigned long)(ULONG_PTR)entry[5];
            wrapper_caller_verified = true;
        }
    } else if (ret == RuntimeAddr(kRetFromStartGame)) {
        kind = kKindStartGame;
    }

    // Run the original function through the trampoline. `body` is read once:
    // the pointer is published before the entry patch is made visible, so it is
    // non-null on every reachable path. The guard is a last-resort safeguard
    // that also reports itself, because reaching it would mean the game is about
    // to receive a substituted result.
    ValidateBody body_snapshot = g_body;
    unsigned char result;
    if (body_snapshot) {
        ActiveValidateContext context;
        bool context_published = PushValidateContext(&context, ret, body_snapshot, gi, strictTeams,
                                                      outCode, frame_ok, wrapper_caller,
                                                      wrapper_caller_verified);
        result = body_snapshot(gi, strictTeams, outCode);
        if (context_published) PopValidateContext(&context);
    } else {
        result = 0;
        if (LoggerTracingEnabled()) {
            JsonBuf err;
            char ts_err[40];
            LoggerWallClock(ts_err, sizeof(ts_err));
            err.raw("{\"ev\":\"detour_error\",");
            err.kvStr("reason", "g_body_not_published_before_entry_patch");
            err.kvDec("t_ms", (long long)LoggerNowMs());
            err.kvStr("ts", ts_err);
            err.kvStr("effect", "original validation was NOT executed");
            err.closeObject();
            LogLine(err.c_str());
        }
    }

    // Preserve the counter independently of optional formatting. The original
    // body and the TLS caller context above run in every diagnostics profile.
    if (kind == kKindStartGame) InterlockedIncrement(&g_startgame_calls);
    if (!LoggerTracingEnabled()) return result;

    int code = 0;
    bool code_ok = false;
    if (outCode) code_ok = ReadI32((unsigned long)(ULONG_PTR)outCode, &code);

    GiSnapshot snap;
    TakeSnapshot((u32)(ULONG_PTR)gi, &snap);

    char ts[40];
    LoggerWallClock(ts, sizeof(ts));

    JsonBuf j;
    j.raw("{\"ev\":\"validate\",");
    j.kvDec("seq", (long long)LoggerNextSeq());
    j.kvDec("t_ms", (long long)LoggerNowMs());
    j.kvStr("ts", ts);
    j.kvDec("tid", (long long)GetCurrentThreadId());
    j.kvDec("call", (long long)call_no);
    j.kvStr("kind", kind);
    j.kvHex("caller_ret", ret);
    if (wrapper_caller) j.kvHex("wrapper_caller", wrapper_caller);
    j.kvBool("frame_check_ok", frame_ok);
    j.kvHex("gameinfo", (unsigned long)(ULONG_PTR)gi);
    j.kvDec("strict", (long long)strictTeams);
    j.kvHex("outcode_ptr", (unsigned long)(ULONG_PTR)outCode);
    j.kvDec("result", (long long)result);
    j.kvBool("outcode_read", code_ok);
    if (code_ok) j.kvDec("outcode", (long long)code);
    j.kvStr("snapshot", snap.ok ? (snap.slotsOk ? "ok" : "partial") : "error");
    if (snap.error) j.kvStr("snapshot_error", snap.error);
    j.key("gi");
    j.raw("{");
    j.kvHex("flags", snap.flags);
    j.kvHex("seed", snap.seed);
    j.kvHex("unidentified_118", snap.unidentified118);
    j.kvHex("slotArray", snap.slotArray);
    j.kvDec("m", (long long)snap.slotCount);
    j.kvDec("autoTeams", (long long)snap.autoTeams);
    j.kvDec("ffa", (long long)snap.ffa);
    j.kvDec("teamsByRace", (long long)snap.teamsByRace);
    j.kvDec("teamCount", (long long)snap.teamCount);
    j.closeNested();          // nested object: must NOT terminate the line
    j.raw(",");
    AppendSlots(j, snap);
    j.kvDec("slots_read", (long long)snap.slotsRead);
    j.kvBool("sentinel_unchanged", code_ok && code == kValidateSentinel);
    j.closeObject();

    // A line that overflowed JsonBuf is not valid JSON, and emitting it would
    // corrupt the log for every later parser. Report the overflow instead and
    // keep the rest of the record. This became reachable once each slot gained
    // its 64-bit uid, so it is checked rather than assumed impossible.
    if (j.truncated()) {
        InterlockedIncrement(&g_truncated_lines);
        char ts_t[40];
        LoggerWallClock(ts_t, sizeof(ts_t));
        j.reset();
        j.raw("{\"ev\":\"validate_line_truncated\",");
        j.kvDec("seq", (long long)LoggerNextSeq());
        j.kvDec("t_ms", (long long)LoggerNowMs());
        j.kvStr("ts", ts_t);
        j.kvDec("call", (long long)call_no);
        j.kvDec("slots_read", (long long)snap.slotsRead);
        j.kvDec("json_max", (long long)kJsonMax);
        j.kvStr("effect", "the original validation still ran and returned normally");
        j.closeObject();
        LogLine(j.c_str());
    } else {
        LogLine(j.c_str());
    }

    if (kind == kKindStartGame) {
        // Reuse the same buffer: the previous line was already copied into the
        // log queue, and halving the stack frame keeps the hook cheap.
        j.reset();
        char ts2[40];
        LoggerWallClock(ts2, sizeof(ts2));
        j.raw("{\"ev\":\"startgame_call\",");
        j.kvDec("seq", (long long)LoggerNextSeq());
        j.kvDec("t_ms", (long long)LoggerNowMs());
        j.kvStr("ts", ts2);
        j.kvHex("ret", ret);
        j.kvStr("derived_from", "validate_caller_return_address");
        j.kvHex("site", RuntimeAddr(0x0045BA3Au));
        j.closeObject();
        LogLine(j.c_str());
    }

    return result;
}

extern "C" __declspec(dllexport) int __cdecl LssQueryValidateCallerContextV1(
    void* gameInfo, int strictTeams, int* outCode, LssValidateCallerContextV1* out) {
    if (!out || out->abi_version != LSS_VALIDATE_CALLER_CONTEXT_ABI_V1 ||
        out->struct_size != (unsigned)sizeof(*out)) return 0;
    out->native_caller = 0u;
    out->thread_id = 0u;
    out->active = 0u;
    out->frame_valid = 0u;
    DWORD index = (DWORD)InterlockedCompareExchange(&g_validateContextTls, 0, 0);
    if (index == TLS_OUT_OF_INDEXES) return 0;
    ActiveValidateContext* context = (ActiveValidateContext*)TlsGetValue(index);
    if (!context || context->magic != kValidateContextMagic ||
        context->api.abi_version != LSS_VALIDATE_CALLER_CONTEXT_ABI_V1 ||
        context->api.struct_size != (unsigned)sizeof(context->api) ||
        !context->api.active || !context->api.frame_valid ||
        !context->body || context->body != (ValidateBody)g_body ||
        context->api.thread_id != GetCurrentThreadId() ||
        context->gameInfo != gameInfo || context->strictTeams != strictTeams ||
        context->outCode != outCode) return 0;
    *out = context->api;
    return 1;
}

const char* ValidateContextFailureName(unsigned failure) {
    switch (failure) {
    case LSS_VALIDATE_CONTEXT_FAIL_NONE: return "none";
    case LSS_VALIDATE_CONTEXT_FAIL_TLS_UNAVAILABLE: return "tls_unavailable";
    case LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_MISSING: return "context_missing";
    case LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_UNREADABLE: return "context_unreadable";
    case LSS_VALIDATE_CONTEXT_FAIL_MAGIC_MISMATCH: return "magic_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_ABI_MISMATCH: return "abi_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_SIZE_MISMATCH: return "size_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_INACTIVE: return "inactive";
    case LSS_VALIDATE_CONTEXT_FAIL_FRAME_INVALID: return "frame_invalid";
    case LSS_VALIDATE_CONTEXT_FAIL_BODY_MISSING: return "body_missing";
    case LSS_VALIDATE_CONTEXT_FAIL_BODY_MISMATCH: return "body_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_THREAD_MISMATCH: return "thread_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_GAMEINFO_MISMATCH: return "gameinfo_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_STRICT_MISMATCH: return "strict_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_OUTCODE_MISMATCH: return "outcode_mismatch";
    default: return "unknown_failure";
    }
}

void LogValidateContextQuery(const LssValidateCallerContextDiagV2& d) {
    if (!LoggerTracingEnabled()) return;
    JsonBuf j;
    char ts[40];
    LoggerWallClock(ts, sizeof(ts));
    j.raw("{\"ev\":\"validate_context_query\",");
    j.kvDec("seq", (long long)LoggerNextSeq());
    j.kvDec("t_ms", (long long)LoggerNowMs());
    j.kvStr("ts", ts);
    j.kvDec("tid", (long long)d.query_thread_id);
    j.kvDec("query_id", (long long)d.query_id);
    j.kvBool("query_result", d.query_result != 0u);
    j.kvStr("failure", ValidateContextFailureName(d.failure_code));
    j.kvHex("query_gameinfo", d.query_game_info);
    j.kvDec("query_strict", (long long)d.query_strict_teams);
    j.kvHex("query_outcode", d.query_out_code);
    j.kvHex("tls_index", d.tls_index);
    j.kvBool("tls_available", d.tls_available != 0u);
    j.kvBool("context_present", d.context_present != 0u);
    j.kvBool("context_readable", d.context_readable != 0u);
    j.kvHex("context_magic", d.context_magic);
    j.kvDec("context_abi_version", (long long)d.context_abi_version);
    j.kvDec("context_struct_size", (long long)d.context_struct_size);
    j.kvHex("context_native_caller", d.context_native_caller);
    j.kvDec("context_thread_id", (long long)d.context_thread_id);
    j.kvDec("context_active", (long long)d.context_active);
    j.kvDec("context_frame_valid", (long long)d.context_frame_valid);
    j.kvHex("context_body", d.context_body);
    j.kvHex("current_body", d.current_body);
    j.kvHex("context_gameinfo", d.context_game_info);
    j.kvDec("context_strict", (long long)d.context_strict_teams);
    j.kvHex("context_outcode", d.context_out_code);
    j.kvHex("context_wrapper_caller", d.context_wrapper_caller);
    j.kvBool("context_wrapper_caller_verified", d.context_wrapper_caller_verified != 0u);
    j.closeObject();
    LogLine(j.c_str());
}

extern "C" __declspec(dllexport) int __cdecl LssQueryValidateCallerContextDiagV2(
    void* gameInfo, int strictTeams, int* outCode, unsigned queryId,
    LssValidateCallerContextDiagV2* out) {
    if (!out || !lss::game_state::IsReadableRange((unsigned long)(ULONG_PTR)out,
                                      (unsigned)sizeof(*out)) ||
        out->abi_version != LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2 ||
        out->struct_size != (unsigned)sizeof(*out)) return 0;

    memset(out, 0, sizeof(*out));
    out->abi_version = LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2;
    out->struct_size = (unsigned)sizeof(*out);
    out->query_id = queryId;
    out->query_thread_id = GetCurrentThreadId();
    out->query_game_info = (unsigned)(ULONG_PTR)gameInfo;
    out->query_strict_teams = (unsigned)strictTeams;
    out->query_out_code = (unsigned)(ULONG_PTR)outCode;

    DWORD index = (DWORD)InterlockedCompareExchange(&g_validateContextTls, 0, 0);
    out->tls_index = index;
    unsigned failure = LSS_VALIDATE_CONTEXT_FAIL_NONE;
    if (index == TLS_OUT_OF_INDEXES) {
        failure = LSS_VALIDATE_CONTEXT_FAIL_TLS_UNAVAILABLE;
    } else {
        out->tls_available = 1u;
        ActiveValidateContext* context = (ActiveValidateContext*)TlsGetValue(index);
        if (!context) {
            failure = LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_MISSING;
        } else {
            out->context_present = 1u;
            ActiveValidateContext snapshot;
            memset(&snapshot, 0, sizeof(snapshot));
            if (!lss::game_state::ReadBytes((unsigned long)(ULONG_PTR)context,
                                (unsigned char*)&snapshot,
                                (unsigned)sizeof(snapshot))) {
                failure = LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_UNREADABLE;
            } else {
                out->context_readable = 1u;
                out->context_magic = snapshot.magic;
                out->context_abi_version = snapshot.api.abi_version;
                out->context_struct_size = snapshot.api.struct_size;
                out->context_native_caller = snapshot.api.native_caller;
                out->context_thread_id = snapshot.api.thread_id;
                out->context_active = snapshot.api.active;
                out->context_frame_valid = snapshot.api.frame_valid;
                out->context_body = (unsigned)(ULONG_PTR)snapshot.body;
                out->current_body = (unsigned)(ULONG_PTR)g_body;
                out->context_game_info = (unsigned)(ULONG_PTR)snapshot.gameInfo;
                out->context_strict_teams = (unsigned)snapshot.strictTeams;
                out->context_out_code = (unsigned)(ULONG_PTR)snapshot.outCode;
                out->context_wrapper_caller = (unsigned)snapshot.wrapperCaller;
                out->context_wrapper_caller_verified = snapshot.wrapperCallerVerified ? 1u : 0u;

                if (snapshot.magic != kValidateContextMagic)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_MAGIC_MISMATCH;
                else if (snapshot.api.abi_version != LSS_VALIDATE_CALLER_CONTEXT_ABI_V1)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_ABI_MISMATCH;
                else if (snapshot.api.struct_size != (unsigned)sizeof(snapshot.api))
                    failure = LSS_VALIDATE_CONTEXT_FAIL_SIZE_MISMATCH;
                else if (!snapshot.api.active)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_INACTIVE;
                else if (!snapshot.api.frame_valid)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_FRAME_INVALID;
                else if (!snapshot.body)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_BODY_MISSING;
                else if (snapshot.body != (ValidateBody)g_body)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_BODY_MISMATCH;
                else if (snapshot.api.thread_id != GetCurrentThreadId())
                    failure = LSS_VALIDATE_CONTEXT_FAIL_THREAD_MISMATCH;
                else if (snapshot.gameInfo != gameInfo)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_GAMEINFO_MISMATCH;
                else if (snapshot.strictTeams != strictTeams)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_STRICT_MISMATCH;
                else if (snapshot.outCode != outCode)
                    failure = LSS_VALIDATE_CONTEXT_FAIL_OUTCODE_MISMATCH;
            }
        }
    }

    out->failure_code = failure;
    out->query_result = failure == LSS_VALIDATE_CONTEXT_FAIL_NONE ? 1u : 0u;
    LogValidateContextQuery(*out);
    return (int)out->query_result;
}

// Keep the V1 diagnostic export and layout available to existing consumers.
// The new provider uses V2 so wrapper provenance is explicit and size-checked.
extern "C" __declspec(dllexport) int __cdecl LssQueryValidateCallerContextDiagV1(
    void* gameInfo, int strictTeams, int* outCode, unsigned queryId,
    LssValidateCallerContextDiagV1* out) {
    if (!out || !lss::game_state::IsReadableRange((unsigned long)(ULONG_PTR)out,
                                      (unsigned)sizeof(*out)) ||
        out->abi_version != LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V1 ||
        out->struct_size != (unsigned)sizeof(*out)) return 0;
    LssValidateCallerContextDiagV2 v2;
    memset(&v2, 0, sizeof(v2));
    v2.abi_version = LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2;
    v2.struct_size = (unsigned)sizeof(v2);
    const int result = LssQueryValidateCallerContextDiagV2(
        gameInfo, strictTeams, outCode, queryId, &v2);
    memcpy(out, &v2, sizeof(*out));
    out->abi_version = LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V1;
    out->struct_size = (unsigned)sizeof(*out);
    return result;
}

bool ValidateHookInstall() {
    const SiteDesc& s = kSites[SITE_VALIDATE_ENTRY];

    if (!EnsureValidateContextTls()) {
        LogInstallFailure(s, "caller_context_tls_unavailable", 0);
        return false;
    }

    if (SiteIsForbidden(s.va, s.steal)) {
        LogInstallFailure(s, "site_too_close_to_laststandpatch_site", 0);
        return false;
    }

    unsigned char observed[32];
    for (unsigned i = 0; i < sizeof(observed); ++i) observed[i] = 0;
    if (!VerifySite(s, observed)) {
        LogInstallFailure(s, "byte_mismatch", observed);
        return false;
    }
    // Save verified original site bytes before writing the detour.
    RecordSiteOriginal(s.id, observed, s.steal);

    if (!FitsRel32(RuntimeAddr(s.va) + 5, 0)) { /* placeholder, checked below */ }

    // --- body trampoline --------------------------------------------------
    // Replays the stolen prologue and jumps back into the untouched body. This
    // is what ValidateDetour calls; it is NOT what the entry jumps to.
    unsigned char* stub = StubAlloc(64);
    if (!stub) { LogInstallFailure(s, "stub_alloc_failed", observed); return false; }
    unsigned long stub_va = (unsigned long)(ULONG_PTR)stub;

    for (unsigned i = 0; i < s.steal; ++i) stub[i] = observed[i];

    unsigned long call_site = stub_va + 5;         // the relocated `call helper`
    if (!FitsRel32(call_site + 5, RuntimeAddr(kSehPrologHelper))) {
        LogInstallFailure(s, "seh_helper_out_of_range", observed);
        return false;
    }
    EmitRel32(stub + 5, 0xE8, call_site + 5, RuntimeAddr(kSehPrologHelper));

    unsigned long jmp_site = stub_va + s.steal;    // jmp back into the body
    if (!FitsRel32(jmp_site + 5, RuntimeAddr(kValidateBodyVa))) {
        LogInstallFailure(s, "body_out_of_range", observed);
        return false;
    }
    EmitRel32(stub + s.steal, 0xE9, jmp_site + 5, RuntimeAddr(kValidateBodyVa));
    FlushInstructionCache(GetCurrentProcess(), stub, s.steal + 5);
    g_body_trampoline_ready = true;

    // --- PUBLISH g_body BEFORE the entry patch becomes live ---------------
    // ValidateDetour runs with the entry already redirected, so every part of
    // its dependency - the fully written, cache-flushed trampoline above and
    // this pointer - must be visible to any thread that can reach the detour.
    // Publishing after WriteCode() would open a window in which a concurrent
    // Validate call falls through to the "no body" path and the game would get
    // result=0 instead of the original validation result.
    //
    // Volatile + an explicit full barrier: the store must not be reordered with
    // the code patch below on any compiler or CPU this ships on.
    g_body = (ValidateBody)stub;
    MemoryBarrier();
    if (g_body != (ValidateBody)stub) {          // paranoia; must never trip
        LogInstallFailure(s, "g_body_publication_failed", observed);
        return false;
    }

    // --- verify the wrapper layout the early-route caller recovery relies on
    {
        unsigned char w[32];
        bool ok = ReadBytes(RuntimeAddr(kWrapperVa), w, 22);
        if (ok) {
            const char* hex = kWrapperBytes;
            unsigned idx = 0;
            int acc = -1;
            for (const char* p = hex; *p; ++p) {
                int v = -1;
                char c = *p;
                if (c >= '0' && c <= '9') v = c - '0';
                else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
                if (v < 0) continue;
                if (acc < 0) { acc = v; continue; }
                if (idx < 22 && w[idx] != (unsigned char)((acc << 4) | v)) { ok = false; break; }
                acc = -1; idx++;
            }
            if (idx != 22) ok = false;
        }
        g_wrapper_verified = ok;
        if (LoggerTracingEnabled()) {
            JsonBuf j;
            j.raw("{\"ev\":\"wrapper_layout_check\",");
            j.kvHex("va", RuntimeAddr(kWrapperVa));
            j.kvBool("verified", ok);
            j.kvDec("caller_return_offset", (long long)kWrapperReturnOff);
            j.closeObject();
            LogLine(j.c_str());
        }
    }

    // --- resolve the entry target: ValidateDetourEntry, never the trampoline --
    unsigned long detour_va = (unsigned long)(ULONG_PTR)&ValidateDetourEntry;
    int used_bridge = 0;
    const char* resolve_reason = 0;
    unsigned long entry_target = ResolveEntryJumpTarget(
        RuntimeAddr(s.va) + 5, detour_va, &used_bridge, &resolve_reason);
    if (!entry_target) {
        LogInstallFailure(s, resolve_reason ? resolve_reason : "detour_unreachable", observed);
        return false;
    }

    // --- patch the entry to the detour -------------------------------------
    // Only now: the detour and everything it needs are already published.
    unsigned char patch[32];
    EmitRel32(patch, 0xE9, RuntimeAddr(s.va) + 5, entry_target);
    for (unsigned i = 5; i < s.steal; ++i) patch[i] = 0x90;
    if (!WriteCode(RuntimeAddr(s.va), patch, s.steal)) {
        // g_body stays published but unused: harmless, and it keeps the
        // publication-before-visibility invariant trivially true.
        LogInstallFailure(s, "virtualprotect_failed", observed);
        return false;
    }
    g_entry_patched = true;

    // --- read the patch back and prove the route reaches the detour --------
    char route_detail[160];
    route_detail[0] = '\0';
    bool route_ok = VerifyEntryRoute(RuntimeAddr(s.va), detour_va,
                                     used_bridge ? entry_target : 0,
                                     route_detail, sizeof(route_detail));
    LogRouteCheck(s.name, RuntimeAddr(s.va), entry_target, used_bridge, route_ok, route_detail);
    if (!route_ok) {
        // Loudly refuse to claim the hook works. The patch is left in place
        // (removing it mid-flight is not safe), but it is reported as broken.
        LogInstallFailure(s, "entry_route_verification_failed", observed);
        return false;
    }
    g_detour_verified = true;

    g_installed = true;
    LogInstallOk(s, stub_va, s.steal);
    MarkSiteInstalled(s.id);
    return true;
}

unsigned ValidateCallCount() { return (unsigned)g_calls; }
unsigned StartGameValidateCount() { return (unsigned)g_startgame_calls; }
unsigned ValidateTruncatedLineCount() { return (unsigned)g_truncated_lines; }
bool ValidateHookEntryPatched() { return g_entry_patched; }
bool ValidateHookDetourVerified() { return g_detour_verified; }
bool ValidateHookTrampolineReady() { return g_body_trampoline_ready; }

} // namespace lss::game_state
