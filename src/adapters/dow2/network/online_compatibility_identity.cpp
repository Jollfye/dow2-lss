// Clean-room online compatibility identity adapter for Dawn of War II: Retribution.
// Supports LSS unified "DOW2" identity (2-byte fast-path at 0x0040FB26) and
// LSSFS "finalstand" compatibility alias (7-byte literal patch at 0x0040FB26..2C)
// with pinned RVA/byte signatures, read-only record checks, and bounded assign belt.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "../../../core/session/session_state.h"
#include "../../../bootstrap/verification/supported_game.h"
#include "final_stand_version.generated.h"
#include "online_compatibility_identity.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/game_image/component_contract.h"
#if !defined(LSS_FINAL_STAND_RUNTIME)
#include "../runtime/services/diagnostics_sink.h"
#include "../runtime/game_image/verified_game_image.h"
#endif
#endif

namespace lvoi {

typedef char LvoiPointerSizeCheck[sizeof(void*) == 4u ? 1 : -1];

// ===========================================================================
// 1. the pinned build, the producer/site, the record and the literals
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;
const char     kEngineSha256[] = LSS_SUPPORTED_GAME_SHA256;

// --- the producer 0x0040FA70 (read-only evidence, never written) -----------
const unsigned kProducerVa = 0x0040FA70u;
const unsigned char kProducerHead[13] = {
    0xB8, 0x54, 0xDD, 0xED, 0x00,             // mov eax, 0xEDDD54
    0xE8, 0x5A, 0xB4, 0x99, 0x00,             // call 0x00DAAED4
    0x83, 0xEC, 0x34                          // sub esp, 0x34
};

// --- the site 0x0040FB26 ----------------------------------------------------
const unsigned kSiteVa = 0x0040FB26u;
const unsigned kSiteLength = 7u;              // the verified signature length
const unsigned char kSiteSignature[7] = {
    0x75, 0x05,                               // jne 0x0040FB2D (original)
    0xB8, 0x50, 0x5D, 0x08, 0x01              // mov eax, 0x01085D50
};
const unsigned char kSitePatch[2] = { 0xEB, 0x00 };   // jmp +0 -> falls into "DOW2"

// --- the engine's own string assign and the stock literal -------------------
const unsigned kAssignVa        = 0x0041017Eu;   // ecx=this, eax=src, ret
const unsigned char kAssignHead[7] = { 0x56, 0x57, 0x33, 0xFF, 0x80, 0x38, 0x00 };
const unsigned kStockLiteralVa  = 0x01085D50u;
const unsigned char kStockLiteral[5] = { 'D', 'O', 'W', '2', 0x00 };

// --- the stored compatibility record ---------------------------------------
const unsigned kServiceGlobalVa   = 0x01335030u;   // dword holding the pointer
const unsigned kRecordOffset      = 0x1734u;
const unsigned kRecordSize        = 0x34u;
const unsigned kModNameOffset     = 0x00u;
const unsigned kModVersionOffset  = 0x0Cu;
const unsigned kModDllFileOffset  = 0x18u;
const unsigned kDataCrcOffset     = 0x24u;
const unsigned kAppBinCrcOffset   = 0x28u;
const unsigned kModDllCrcOffset   = 0x2Cu;
const unsigned kCheatsOffset      = 0x30u;
const unsigned kMaxRecordString   = 64u;           // never dereference beyond
const char     kStockIdentity[]   = "DOW2";
const char     kProducedVersion[] = "3.19";

// Process-lifetime policy configuration and pinned target string literal storage.
char g_sourceModStorage[32]      = "LSS";
char g_targetModStorage[32]      = "DOW2";
char g_expectedVersionStorage[16] = "3.19";
lss::network::CompatibilityIdentityMode g_policyMode =
    lss::network::CompatibilityIdentityMode::UnifiedDow2;
bool g_useStockFastPath = true;

// --- the optional record-identity probe (copy constructor 0x005779F0) ------
#if defined(LVOI_ENABLE_IDENTITY_PROBE)
const unsigned kProbeSiteVa   = 0x005779F0u;
const unsigned kProbeSteal    = 8u;                // push -1 + mov eax,fs:[0]
const unsigned char kProbeOriginal[8] = {
    0x6A, 0xFF,                                // push -1
    0x64, 0xA1, 0x00, 0x00, 0x00, 0x00         // mov eax, fs:[0]
};
const unsigned kProbeResumeVa = 0x005779F8u;
const unsigned kProbeStubLength = 30u;
const unsigned kProbeFrameSrcOff  = 0x2Cu;         // [frame+0x2C] = arg2 (src)
#endif

// ===========================================================================
// 2. tiny helpers (every engine access is page-guarded)
// ===========================================================================
bool PageState(unsigned va, unsigned len, bool needWrite) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const DWORD okRead = (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                          PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    if (!(mbi.Protect & okRead)) return false;
    if (needWrite && !(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                                      PAGE_EXECUTE_WRITECOPY)))
        return false;
    return ((const unsigned char*)va + len) <= ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

bool ReadU8At(unsigned va, unsigned char* out) {
    if (!out || !PageState(va, 1u, false)) return false;
    *out = *(const volatile unsigned char*)va;
    return true;
}

bool ReadU16At(unsigned va, unsigned* out) {
    if (!out || !PageState(va, 2u, false)) return false;
    *out = (unsigned)*(const volatile unsigned short*)va;
    return true;
}

bool ReadU32At(unsigned va, unsigned* out) {
    if (!out || !PageState(va, 4u, false)) return false;
    *out = *(const volatile unsigned*)va;
    return true;
}

bool BytesEqualAt(unsigned va, const unsigned char* want, unsigned len) {
    if (!want) return false;
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8At(va + i, &b) || b != want[i]) return false;
    }
    return true;
}

// The module's only engine-code writer. It never writes the record: the record
// string goes through the engine's own assign (section 6).
bool WriteCode(void* at, const void* bytes, unsigned len) {
    if (!at || !bytes || !len) return false;
    DWORD old = 0;
    if (!VirtualProtect(at, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, bytes, len);
    FlushInstructionCache(GetCurrentProcess(), at, len);
    DWORD ignored = 0;
    VirtualProtect(at, len, old, &ignored);
    return true;
}

void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
    if (!out || cap < 4u) return;
    const char* hex = "0123456789ABCDEF";
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 4u < cap; ++i) {
        unsigned char b = 0;
        if (!ReadU8At(va + i, &b)) { out[n++] = '?'; out[n++] = '?'; }
        else { out[n++] = hex[(b >> 4) & 0xF]; out[n++] = hex[b & 0xF]; }
        if (i + 1u < len && n + 1u < cap) out[n++] = ' ';
    }
    out[n] = '\0';
}

// ===========================================================================
// 3. diagnostics (the LSS unified runtime's optional sink; OFF in a release)
// ===========================================================================
#if defined(LSS_UNIFIED_RUNTIME) && !defined(LSS_FINAL_STAND_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[2048u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::VanillaOnlineIdentity,
        line, (unsigned)length);
}
#define LVOI_LOG(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) lvoi::LogToRuntime(__VA_ARGS__); } while (0)
#else
#define LVOI_LOG(...) ((void)0)
#endif

// ===========================================================================
// 4. the engine image identity and the read-only producer evidence
// ===========================================================================
struct EngineIdentity {
    unsigned base;
    unsigned timeDateStamp;
    unsigned sizeOfImage;
    unsigned machine;
};

const EngineIdentity kExpectedEngine = {
    kImageBase, kTimeDateStamp, kSizeOfImage, kMachine
};

bool IdentityFieldsMatch(const EngineIdentity& got, const EngineIdentity& want, const char** why) {
    if (got.base != want.base) { if (why) *why = "engine_base_mismatch"; return false; }
    if (got.timeDateStamp != want.timeDateStamp) {
        if (why) *why = "engine_time_date_stamp_mismatch";
        return false;
    }
    if (got.sizeOfImage != want.sizeOfImage) {
        if (why) *why = "engine_size_of_image_mismatch";
        return false;
    }
    if (got.machine != want.machine) { if (why) *why = "engine_machine_mismatch"; return false; }
    if (why) *why = "engine_identity_matches";
    return true;
}

bool ReadEngineIdentity(unsigned base, EngineIdentity* out, const char** why) {
    if (why) *why = "engine_identity_unreadable";
    if (!out || !base) return false;
    memset(out, 0, sizeof(*out));
    if (!PageState(base, 0x40u, false)) { if (why) *why = "engine_base_unreadable"; return false; }
    unsigned lfanew = 0;
    if (!ReadU32At(base + 0x3Cu, &lfanew) || lfanew < 0x40u || lfanew > 0x1000u) {
        if (why) *why = "engine_dos_header_invalid";
        return false;
    }
    const unsigned pe = base + lfanew;
    if (!PageState(pe, 0x58u, false)) { if (why) *why = "engine_headers_unreadable"; return false; }
    const unsigned char peSignature[4] = { 'P', 'E', 0x00, 0x00 };
    if (!BytesEqualAt(pe, peSignature, 4u)) { if (why) *why = "engine_pe_signature_mismatch"; return false; }
    unsigned machine = 0, stamp = 0, sizeOfImage = 0;
    if (!ReadU16At(pe + 0x04u, &machine) || !ReadU32At(pe + 0x08u, &stamp) ||
        !ReadU32At(pe + 0x18u + 0x38u, &sizeOfImage)) {
        if (why) *why = "engine_headers_unreadable";
        return false;
    }
    out->base = base;
    out->timeDateStamp = stamp;
    out->sizeOfImage = sizeOfImage;
    out->machine = machine;
    if (why) *why = "engine_identity_readable";
    return true;
}

bool EngineIdentityOk(const char** why) {
    if (why) *why = "engine_identity_unproven";
#if defined(LSS_UNIFIED_RUNTIME) && !defined(LSS_FINAL_STAND_RUNTIME)
    lss::runtime::VerifiedGameImage proof;
    if (!lss::runtime::GetVerifiedGameImage(&proof)) return false;
    if (proof.image_base != kImageBase) { if (why) *why = "engine_base_mismatch"; return false; }
    if (lstrcmpiA(proof.sha256, kEngineSha256) != 0) {
        if (why) *why = "engine_sha256_mismatch";
        return false;
    }
    if (!proof.module || proof.module != GetModuleHandleW(0)) {
        if (why) *why = "engine_module_mismatch";
        return false;
    }
    EngineIdentity got;
    const char* readWhy = 0;
    if (!ReadEngineIdentity(kImageBase, &got, &readWhy)) { if (why) *why = readWhy; return false; }
    return IdentityFieldsMatch(got, kExpectedEngine, why);
#elif defined(LSS_UNIFIED_RUNTIME) && defined(LSS_FINAL_STAND_RUNTIME)
    HMODULE mainModule = GetModuleHandleW(0);
    if (!mainModule || reinterpret_cast<unsigned>(mainModule) != kImageBase) {
        if (why) *why = "engine_module_mismatch";
        return false;
    }
    EngineIdentity got;
    const char* readWhy = 0;
    if (!ReadEngineIdentity(kImageBase, &got, &readWhy)) { if (why) *why = readWhy; return false; }
    return IdentityFieldsMatch(got, kExpectedEngine, why);
#else
    return false;
#endif
}

bool VerifyProducerContext(const char** why) {
    if (why) *why = "producer_context_mismatch";
    if (!BytesEqualAt(kProducerVa, kProducerHead, sizeof(kProducerHead))) {
        if (why) *why = "producer_signature_mismatch";
        return false;
    }
    if (!BytesEqualAt(kStockLiteralVa, kStockLiteral, sizeof(kStockLiteral))) {
        if (why) *why = "stock_literal_mismatch";
        return false;
    }
    if (!BytesEqualAt(kAssignVa, kAssignHead, sizeof(kAssignHead))) {
        if (why) *why = "assign_signature_mismatch";
        return false;
    }
    if (why) *why = "producer_context_matches";
    return true;
}

// ===========================================================================
// 5. the site: signature, patch and restore
// ===========================================================================
unsigned g_siteVa = kSiteVa;                   // relocated only by the self-test
unsigned g_serviceGlobalVa = kServiceGlobalVa; // relocated only by the self-test
bool g_selfTestSyntheticImage = false;         // set only inside SelfTest

unsigned char g_savedSite[kSiteLength];
bool g_patchInstalled = false;
unsigned g_patchWrites = 0u;
unsigned g_restoreWrites = 0u;
unsigned g_patchRefusals = 0u;
unsigned g_restoreRefusals = 0u;
const char* g_installRefusal = "not_installed";

char g_siteReason[48];

bool CopyBoundedPolicyString(const char* src, char* dst, unsigned cap) {
    if (!src || !src[0] || !dst || cap < 2u) return false;
    unsigned len = 0u;
    while (src[len]) {
        if (len + 1u >= cap) return false;
        ++len;
    }
    memcpy(dst, src, len + 1u);
    return true;
}

lss::network::OnlineCompatibilityPolicy CurrentPolicy() {
    return {
        g_policyMode,
        g_sourceModStorage,
        g_targetModStorage,
        g_expectedVersionStorage,
        g_useStockFastPath,
    };
}

int SignatureFirstMismatch(unsigned siteVa) {
    for (unsigned i = 0; i < kSiteLength; ++i) {
        unsigned char b = 0;
        if (!ReadU8At(siteVa + i, &b) || b != kSiteSignature[i]) return (int)i;
    }
    return -1;
}

bool SignatureMatches(unsigned siteVa, const char** why) {
    const int bad = SignatureFirstMismatch(siteVa);
    if (bad < 0) { if (why) *why = "site_signature_matches"; return true; }
    wsprintfA(g_siteReason, "site_signature_byte_%02d", bad);
    if (why) *why = g_siteReason;
    return false;
}

bool PatchSite(const char** why) {
    if (why) *why = "unresolved";
    if (!g_selfTestSyntheticImage) {
        const char* idWhy = 0;
        if (!EngineIdentityOk(&idWhy)) { ++g_patchRefusals; if (why) *why = idWhy; return false; }
        const char* ctxWhy = 0;
        if (!VerifyProducerContext(&ctxWhy)) {
            ++g_patchRefusals;
            if (why) *why = ctxWhy;
            return false;
        }
    }
    unsigned char patchBytes[kSiteLength] = {};
    unsigned patchLen = 0u;
    const unsigned literalVa = static_cast<unsigned>(reinterpret_cast<uintptr_t>(g_targetModStorage));
    if (!lss::network::BuildCompatSitePatch(
            CurrentPolicy(), literalVa, patchBytes, sizeof(patchBytes), &patchLen, why)) {
        ++g_patchRefusals;
        return false;
    }
    if (g_patchInstalled) {
        for (unsigned i = 0u; i < patchLen; ++i) {
            unsigned char b = 0u;
            if (!ReadU8At(g_siteVa + i, &b) || b != patchBytes[i]) {
                g_patchInstalled = false;   // changed under us: fail closed, never claim ownership
                ++g_patchRefusals;
                if (why) *why = "site_patch_lost";
                return false;
            }
        }
        if (why) *why = "site_already_patched";
        return true;
    }
    const char* sigWhy = 0;
    if (!SignatureMatches(g_siteVa, &sigWhy)) { ++g_patchRefusals; if (why) *why = sigWhy; return false; }
    for (unsigned i = 0; i < kSiteLength; ++i) {
        if (!ReadU8At(g_siteVa + i, &g_savedSite[i])) {
            ++g_patchRefusals;
            if (why) *why = "site_unreadable";
            return false;
        }
    }
    if (!WriteCode((void*)g_siteVa, patchBytes, patchLen)) {
        ++g_patchRefusals;
        if (why) *why = "site_write_failed";
        return false;
    }
    ++g_patchWrites;
    unsigned char back[kSiteLength];
    bool readable = true;
    for (unsigned i = 0; i < kSiteLength; ++i)
        if (!ReadU8At(g_siteVa + i, &back[i])) readable = false;
    bool match = readable;
    for (unsigned i = 0; i < patchLen && match; ++i) {
        if (back[i] != patchBytes[i]) match = false;
    }
    if (!match) {
        WriteCode((void*)g_siteVa, g_savedSite, kSiteLength);
        ++g_patchRefusals;
        if (why) *why = readable ? "site_readback_mismatch" : "site_readback_unreadable";
        return false;
    }
    // For the 2-byte fast-path, the trailing 5 bytes must remain mov eax, 0x01085D50.
    for (unsigned i = patchLen; i < kSiteLength; ++i) {
        if (back[i] != kSiteSignature[i]) {
            WriteCode((void*)g_siteVa, g_savedSite, kSiteLength);
            ++g_patchRefusals;
            if (why) *why = "site_tail_changed";
            return false;
        }
    }
    g_patchInstalled = true;
    if (why) *why = "site_patched";
    return true;
}

bool RestoreSite(const char** why) {
    if (why) *why = "unresolved";
    if (!g_patchInstalled) {
        if (SignatureFirstMismatch(g_siteVa) < 0) {
            if (why) *why = "site_already_original";
            return true;
        }
        ++g_restoreRefusals;
        if (why) *why = "site_not_original_unowned";
        return false;
    }
    if (!WriteCode((void*)g_siteVa, g_savedSite, kSiteLength)) {
        ++g_restoreRefusals;
        if (why) *why = "restore_write_failed";
        return false;
    }
    ++g_restoreWrites;
    bool exact = true;
    for (unsigned i = 0; i < kSiteLength; ++i) {
        unsigned char b = 0;
        if (!ReadU8At(g_siteVa + i, &b) || b != g_savedSite[i]) exact = false;
    }
    if (!exact) {
        ++g_restoreRefusals;
        if (why) *why = "restore_readback_mismatch";
        return false;
    }
    g_patchInstalled = false;
    if (why) *why = "site_restored";
    return true;
}

// ===========================================================================
// 6. the belt: rewrite the stored record's modName through the engine's assign
// ===========================================================================
typedef bool (*RecordAssignFn)(void* context, void* stringObject, const char* text);

struct RecordOps {
    RecordAssignFn assign;
    void* context;
};

RecordOps g_testRecordOps = { 0, 0 };

unsigned g_assignCalls = 0u;
unsigned g_recordRewrites = 0u;
char g_savedModName[32] = {};

extern "C" __attribute__((naked, noinline, used)) void LvoiEngineAssignThunk(
    void* stringObject, const char* text, unsigned functionVa);

extern "C" __attribute__((naked, noinline, used)) void LvoiEngineAssignThunk(
    void*, const char*, unsigned) {
    __asm__ __volatile__(
        "movl 4(%%esp), %%ecx\n\t"
        "movl 8(%%esp), %%eax\n\t"
        "jmp *12(%%esp)\n\t"
        : : : "eax", "ecx", "edx", "memory");
}

bool EngineRecordAssign(void* context, void* stringObject, const char* text) {
    (void)context;
    if (!stringObject || !text) return false;
    const char* why = 0;
    if (!VerifyProducerContext(&why)) return false;
    if (!EngineIdentityOk(&why)) return false;
    LvoiEngineAssignThunk(stringObject, text, kAssignVa);
    return true;
}

bool ReadRecordString(unsigned record, unsigned offset, char* out, unsigned cap,
                      const char** why) {
    if (why) *why = "record_string_unreadable";
    if (!out || cap < 2u) return false;
    out[0] = '\0';
    unsigned ptr = 0, capacity = 0, length = 0;
    if (!ReadU32At(record + offset + 0x00u, &ptr) ||
        !ReadU32At(record + offset + 0x04u, &capacity) ||
        !ReadU32At(record + offset + 0x08u, &length)) {
        if (why) *why = "record_string_unreadable";
        return false;
    }
    (void)capacity;
    if (length > kMaxRecordString) { if (why) *why = "record_string_too_long"; return false; }
    if (length + 1u > cap) { if (why) *why = "record_string_buffer_small"; return false; }
    if (length != 0u) {
        if (!ptr) { if (why) *why = "record_string_null"; return false; }
        if (!PageState(ptr, length + 1u, false)) {
            if (why) *why = "record_string_unreadable";
            return false;
        }
        memcpy(out, reinterpret_cast<const void*>(ptr), length);
    }
    out[length] = '\0';
    if (why) *why = "record_string_read";
    return true;
}

bool ResolveAndCheckRecord(unsigned* recordOut, char* nameOut, unsigned nameCap,
                           const char** why) {
    if (recordOut) *recordOut = 0u;
    unsigned service = 0;
    if (!ReadU32At(g_serviceGlobalVa, &service)) {
        if (why) *why = "record_service_unreadable";
        return false;
    }
    if (!service) { if (why) *why = "record_service_null"; return false; }
    if (service > 0xFFFFFFFFu - kRecordOffset) {
        if (why) *why = "record_service_invalid";
        return false;
    }
    const unsigned record = service + kRecordOffset;
    if (!PageState(record, kRecordSize, true)) {
        if (why) *why = "record_not_writable";
        return false;
    }
    char version[32];
    if (!ReadRecordString(record, kModVersionOffset, version, sizeof(version), why)) return false;
    if (version[0] == '\0' || lstrcmpA(version, "INVALID") == 0) {
        if (why) *why = "record_not_populated";
        return false;
    }
    if (lstrcmpA(version, g_expectedVersionStorage) != 0) {
        if (why) *why = "record_version_mismatch";
        return false;
    }
    if (!ReadRecordString(record, kModNameOffset, nameOut, nameCap, why)) return false;
    if (recordOut) *recordOut = record;
    return true;
}

bool RecordRewriteWith(const RecordOps& ops, const char** why) {
    if (why) *why = "record_unresolved";
    unsigned record = 0u;
    char name[32];
    if (!ResolveAndCheckRecord(&record, name, sizeof(name), why)) return false;
    if (lstrcmpA(name, g_targetModStorage) == 0) {
        if (why) *why = "record_already_stock";
        return true;
    }
    if (g_savedModName[0] == '\0' && name[0] != '\0') {
        lstrcpynA(g_savedModName, name, sizeof(g_savedModName));
    }
    if (!ops.assign) { if (why) *why = "record_assign_missing"; return false; }
    ++g_assignCalls;
    if (!ops.assign(ops.context, (void*)record, g_targetModStorage)) {
        if (why) *why = "record_assign_failed";
        return false;
    }
    char after[32];
    if (!ReadRecordString(record, kModNameOffset, after, sizeof(after), why)) return false;
    if (lstrcmpA(after, g_targetModStorage) != 0) {
        if (why) *why = "record_verify_failed";
        return false;
    }
    ++g_recordRewrites;
    if (why) *why = "record_stock";
    return true;
}

bool RecordRestoreWith(const RecordOps& ops, const char** why) {
    if (why) *why = "record_not_rewritten";
    const char* restoreName = g_savedModName[0] ? g_savedModName : g_sourceModStorage;
    if (!g_savedModName[0]) return true;
    unsigned record = 0u;
    char name[32];
    if (!ResolveAndCheckRecord(&record, name, sizeof(name), why)) return false;
    if (lstrcmpA(name, restoreName) == 0) {
        if (why) *why = "record_already_mod";
        return true;
    }
    if (lstrcmpA(name, g_targetModStorage) != 0) {
        if (why) *why = "record_foreign_name";
        return true;
    }
    if (!ops.assign) { if (why) *why = "record_assign_missing"; return false; }
    ++g_assignCalls;
    if (!ops.assign(ops.context, (void*)record, restoreName)) {
        if (why) *why = "record_restore_failed";
        return false;
    }
    char after[32];
    if (!ReadRecordString(record, kModNameOffset, after, sizeof(after), why)) return false;
    if (lstrcmpA(after, restoreName) != 0) {
        if (why) *why = "record_restore_verify_failed";
        return false;
    }
    if (why) *why = "record_restored";
    return true;
}

RecordOps ActiveRecordOps() {
    RecordOps ops;
    if (g_selfTestSyntheticImage && g_testRecordOps.assign) {
        ops = g_testRecordOps;
    } else {
        ops.assign = &EngineRecordAssign;
        ops.context = 0;
    }
    return ops;
}

bool RecordRewrite(const char** why) {
    return RecordRewriteWith(ActiveRecordOps(), why);
}

bool RecordRestore(const char** why) {
    return RecordRestoreWith(ActiveRecordOps(), why);
}

// ===========================================================================
// 7. the product session gate
// ===========================================================================
LssSessionStateV1 g_testSession;
unsigned g_testSessionAnswer = 1u;

bool ReadProductSession(LssSessionStateV1* out, const char** why) {
    if (why) *why = "provider_missing";
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (g_selfTestSyntheticImage) {
        if (!g_testSessionAnswer) { if (why) *why = "provider_query_failed"; return false; }
        *out = g_testSession;
    } else {
#if defined(LSS_UNIFIED_RUNTIME) && !defined(LSS_FINAL_STAND_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease lease;
        if (!lease.available()) { if (why) *why = "provider_missing"; return false; }
        LssQuerySessionStateV1Fn query = lease.providers().query_session;
        if (!query) { if (why) *why = "query_export_missing"; return false; }
        if (!query(out, (LssU32)sizeof(*out))) {
            if (why) *why = "provider_query_failed";
            return false;
        }
#elif defined(LSS_UNIFIED_RUNTIME) && defined(LSS_FINAL_STAND_RUNTIME)
        if (g_policyMode == lss::network::CompatibilityIdentityMode::PinnedModAlias) {
            out->abi_version = LSS_SESSION_STATE_ABI_V1;
            out->struct_size = sizeof(*out);
            out->phase = LSS_SESSION_EDITABLE;
            out->start_kind = LSS_START_NONE;
            out->global_mode = LSS_MODE_VANILLA;
            if (why) *why = "snapshot_valid";
            return true;
        }
        return false;
#else
        (void)why;
        return false;
#endif
    }
    if (out->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        out->struct_size < (LssU32)sizeof(*out)) {
        if (why) *why = "abi_mismatch";
        return false;
    }
    if (out->phase != LSS_SESSION_EDITABLE && out->phase != LSS_SESSION_FROZEN) {
        if (why) *why = "invalid_phase";
        return false;
    }
    if (out->phase == LSS_SESSION_FROZEN &&
        (out->generation == 0u || out->generation != out->freeze_generation)) {
        if (why) *why = "generation_mismatch";
        return false;
    }
    if (why) *why = "snapshot_valid";
    return true;
}

bool StateSelectsCompatIdentity(const LssSessionStateV1& s, bool vanillaDispatch, const char** why) {
    (void)vanillaDispatch;
    if (g_policyMode == lss::network::CompatibilityIdentityMode::Disabled) {
        if (why) *why = "policy_disabled";
        return false;
    }
    if (g_policyMode == lss::network::CompatibilityIdentityMode::PinnedModAlias) {
        if (why) *why = "pinned_mod_alias";
        return true;
    }
    if (s.phase == LSS_SESSION_FROZEN) {
        if (s.start_kind == LSS_START_VANILLA_SEARCH || s.global_mode == LSS_MODE_VANILLA) {
            if (why) *why = "frozen_vanilla";
            return true;
        }
        if (s.global_mode == LSS_MODE_SOLO || s.global_mode == LSS_MODE_AI) {
            if (why) *why = "frozen_solo_or_ai_unified_dow2";
            return true;
        }
        if (why) *why = "frozen_mode_unrecognized";
        return false;
    }
    if (s.phase == LSS_SESSION_EDITABLE) {
        if (s.start_kind == LSS_START_NONE &&
            (s.global_mode == LSS_MODE_VANILLA ||
             s.global_mode == LSS_MODE_SOLO ||
             s.global_mode == LSS_MODE_AI)) {
            if (why) *why = vanillaDispatch ? "editable_vanilla_dispatch" : "editable_unified_dow2";
            return true;
        }
        if (why) *why = "editable_mode_unrecognized";
        return false;
    }
    if (why) *why = "phase_unrecognized";
    return false;
}

bool ApplyForState(const LssSessionStateV1& state, bool vanillaDispatch,
                   const char** why, bool* engaged) {
    if (engaged) *engaged = false;
    const char* modeWhy = 0;
    if (StateSelectsCompatIdentity(state, vanillaDispatch, &modeWhy)) {
        const char* patchWhy = 0;
        if (!PatchSite(&patchWhy)) { if (why) *why = patchWhy; return false; }
        const char* recordWhy = 0;
        const bool recordOk = RecordRewrite(&recordWhy);
        (void)recordOk;
        LVOI_LOG("VANILLA_IDENTITY stock=1 site=%s record=%s (%s)",
                 patchWhy, recordOk ? "stock" : "refused", recordWhy ? recordWhy : "unresolved");
        if (engaged) *engaged = true;
        if (why) *why = "vanilla_stock_identity";
        return true;
    }
    const char* restoreWhy = 0;
    if (!RestoreSite(&restoreWhy)) { if (why) *why = restoreWhy; return false; }
    const char* recordWhy = "record_not_rewritten";
    const bool recordOk = RecordRestore(&recordWhy);
    (void)recordOk;
    LVOI_LOG("VANILLA_IDENTITY stock=0 mode=%s site=%s record=%s (%s)",
             modeWhy, restoreWhy, recordOk ? "mod" : "refused",
             recordWhy ? recordWhy : "unresolved");
    if (why) *why = modeWhy;
    return true;
}

bool ApplyForSession(const LssSessionStateV1& state, const char** why) {
    bool engaged = false;
    return ApplyForState(state, false, why, &engaged);
}

// ===========================================================================
// 8. lifecycle
// ===========================================================================
bool g_installed = false;
bool g_stopped = false;
unsigned g_notifications = 0u;
unsigned g_dispatches = 0u;
unsigned g_engagedDispatches = 0u;
unsigned g_refusals = 0u;
const char* g_lastReason = "none";

bool Install() {
    if (g_installed) return true;
    g_installRefusal = "install_refused_while_selftest";
    if (g_selfTestSyntheticImage) return false;
    if (g_policyMode == lss::network::CompatibilityIdentityMode::Disabled) {
        g_installRefusal = "policy_disabled";
        return false;
    }
    const char* why = 0;
    if (!EngineIdentityOk(&why)) {
        g_installRefusal = why;
        LVOI_LOG("INSTALL refused=%s (engine identity is not proven; nothing was written)", why);
        return false;
    }
    if (!VerifyProducerContext(&why)) {
        g_installRefusal = why;
        LVOI_LOG("INSTALL refused=%s (the analysed producer evidence did not match)", why);
        return false;
    }
    if (!SignatureMatches(g_siteVa, &why)) {
        g_installRefusal = why;
        char got[24];
        HexLine(g_siteVa, kSiteLength, got, sizeof(got));
        LVOI_LOG("INSTALL refused=%s site=0x%08X read=[%s] want=[75 05 B8 50 5D 08 01] "
                 "(no patch is installed)", why, g_siteVa, got);
        return false;
    }
    g_installed = true;
    g_stopped = false;
    g_installRefusal = "install_verified";
    LVOI_LOG("INSTALLED site=0x%08X signature=[75 05 B8 50 5D 08 01] "
             "record=*(0x%08X)+0x%X (target=%s version=%s)",
             g_siteVa, kServiceGlobalVa, kRecordOffset,
             g_targetModStorage, g_expectedVersionStorage);
    return true;
}

void Uninstall() {
    if (!g_installed && !g_patchInstalled) return;
    const char* why = 0;
    const bool restored = RestoreSite(&why);
    (void)restored;
    const char* recordWhy = "record_not_rewritten";
    const bool recordOk = RecordRestore(&recordWhy);
    (void)recordOk;
    LVOI_LOG("UNINSTALL site=0x%08X restored=%u reason=%s record=%s (%s) "
             "patch_writes=%u restore_writes=%u record_rewrites=%u refusals=%u",
             g_siteVa, restored ? 1u : 0u, why, recordOk ? "mod" : "refused",
             recordWhy ? recordWhy : "unresolved",
             g_patchWrites, g_restoreWrites, g_recordRewrites, g_refusals);
    g_installed = false;
    g_stopped = true;
}

void NotifySessionChanged() {
    if (!g_installed || g_stopped) return;
    ++g_notifications;
    const LssSessionStateV1* state = 0;
    LssSessionStateV1 local;
    const char* why = 0;
    if (!ReadProductSession(&local, &why)) {
        ++g_refusals;
        g_lastReason = why;
        LVOI_LOG("VANILLA_IDENTITY refused=%s (identity kept)", why);
        return;
    }
    state = &local;
    const char* applied = 0;
    if (!ApplyForSession(*state, &applied)) {
        ++g_refusals;
        g_lastReason = applied ? applied : "unresolved";
        LVOI_LOG("VANILLA_IDENTITY refused=%s (no byte contract was taken; the next publication "
                 "retries)", g_lastReason);
        return;
    }
    g_lastReason = applied ? applied : "unresolved";
}

void NotifySearchDispatch(unsigned dispatchMode) {
    if (!g_installed || g_stopped) return;
    ++g_dispatches;
    const bool vanillaDispatch = dispatchMode <= 1u;
    LssSessionStateV1 state;
    memset(&state, 0, sizeof(state));
    const char* why = 0;
    bool engaged = false;
    bool applied = false;
    if (!ReadProductSession(&state, &why)) {
        ++g_refusals;
        g_lastReason = why;
    } else {
        applied = ApplyForState(state, vanillaDispatch, &why, &engaged);
        if (!applied) ++g_refusals;
        g_lastReason = why ? why : "unresolved";
    }
    if (engaged) ++g_engagedDispatches;
    LVOI_LOG("VANILLA_GATE source=dispatch mode=%u phase=%u start_kind=%u global_mode=%u "
             "vanilla=%u engaged=%u reason=%s",
             dispatchMode, state.phase, state.start_kind, state.global_mode,
             vanillaDispatch ? 1u : 0u, engaged ? 1u : 0u,
             g_lastReason ? g_lastReason : "unresolved");
}

bool g_lastSelectionEngaged = false;

void NotifyModeSelection(unsigned globalMode) {
    if (!g_installed || g_stopped) return;
    LssSessionStateV1 state;
    memset(&state, 0, sizeof(state));
    const char* why = 0;
    bool engaged = false;
    if (!ReadProductSession(&state, &why)) {
        ++g_refusals;
        g_lastReason = why;
        return;
    }
    const bool vanillaSelection = globalMode == (unsigned)LSS_MODE_VANILLA &&
        state.phase == LSS_SESSION_EDITABLE;
    if (!ApplyForState(state, vanillaSelection, &why, &engaged)) {
        ++g_refusals;
        g_lastReason = why ? why : "unresolved";
        return;
    }
    g_lastReason = why ? why : "unresolved";
    if (engaged != g_lastSelectionEngaged) {
        g_lastSelectionEngaged = engaged;
        LVOI_LOG("VANILLA_SELECT mode=%u phase=%u start_kind=%u global_mode=%u engaged=%u reason=%s",
                 globalMode, state.phase, state.start_kind, state.global_mode,
                 engaged ? 1u : 0u, g_lastReason);
    }
}

// ===========================================================================
// 9. the optional read-only record-identity probe (compiled out by default)
// ===========================================================================
#if defined(LVOI_ENABLE_IDENTITY_PROBE)

unsigned g_probeRefusals = 0u;
const char* g_probeReason = "not_installed";
bool g_probeInstalled = false;
void* g_probeStub = 0;
unsigned char g_probeSaved[kProbeSteal];

int ProbeSignatureFirstMismatch(unsigned siteVa) {
    for (unsigned i = 0; i < kProbeSteal; ++i) {
        unsigned char b = 0;
        if (!ReadU8At(siteVa + i, &b) || b != kProbeOriginal[i]) return (int)i;
    }
    return -1;
}

bool ProbeSignatureMatches(unsigned siteVa, const char** why) {
    const int bad = ProbeSignatureFirstMismatch(siteVa);
    if (bad < 0) { if (why) *why = "probe_signature_matches"; return true; }
    wsprintfA(g_siteReason, "probe_signature_byte_%02d", bad);
    if (why) *why = g_siteReason;
    return false;
}

bool ProbeDescribeString(const unsigned char* record, unsigned offset, char* out, unsigned cap) {
    if (!record || !out || cap < 3u) return false;
    out[0] = '\0';
    unsigned ptr = 0, capacity = 0, length = 0;
    const unsigned at = (unsigned)(ULONG_PTR)record + offset;
    if (!ReadU32At(at + 0x00u, &ptr) || !ReadU32At(at + 0x04u, &capacity) ||
        !ReadU32At(at + 0x08u, &length)) return false;
    (void)capacity;
    if (length > kMaxRecordString) { ++g_probeRefusals; g_probeReason = "probe_string_too_long"; return false; }
    const unsigned n = (length < cap - 1u) ? length : cap - 1u;
    if (length != 0u) {
        if (!ptr) { ++g_probeRefusals; g_probeReason = "probe_string_null"; return false; }
        if (!PageState(ptr, n + 1u, false)) {
            ++g_probeRefusals;
            g_probeReason = "probe_string_unreadable";
            return false;
        }
        for (unsigned i = 0; i < n; ++i) {
            const unsigned char b = *(const volatile unsigned char*)(ptr + i);
            out[i] = (b >= 0x20u && b < 0x7Fu) ? (char)b : '.';
        }
    }
    out[n] = '\0';
    return true;
}

bool ProbeDescribeRecord(const unsigned char* source, char* out, unsigned cap) {
    if (!source || !out || cap < 64u) return false;
    if (!PageState((unsigned)(ULONG_PTR)source, kRecordSize, false)) {
        ++g_probeRefusals;
        g_probeReason = "probe_source_unreadable";
        return false;
    }
    char name[65], version[65], dllFile[65];
    if (!ProbeDescribeString(source, kModNameOffset, name, sizeof(name))) return false;
    if (!ProbeDescribeString(source, kModVersionOffset, version, sizeof(version))) return false;
    if (!ProbeDescribeString(source, kModDllFileOffset, dllFile, sizeof(dllFile))) return false;
    unsigned dataCrc = 0, appBinCrc = 0, modDllCrc = 0;
    unsigned char cheats = 0;
    if (!ReadU32At((unsigned)(ULONG_PTR)source + kDataCrcOffset, &dataCrc) ||
        !ReadU32At((unsigned)(ULONG_PTR)source + kAppBinCrcOffset, &appBinCrc) ||
        !ReadU32At((unsigned)(ULONG_PTR)source + kModDllCrcOffset, &modDllCrc) ||
        !ReadU8At((unsigned)(ULONG_PTR)source + kCheatsOffset, &cheats)) {
        ++g_probeRefusals;
        g_probeReason = "probe_scalars_unreadable";
        return false;
    }
    _snprintf(out, cap,
              "IDENTITY_PROBE modName=\"%s\" modVersion=\"%s\" modDLLFile=\"%s\" "
              "dataCRC=0x%08X appBinCRC=0x%08X modDllCRC=0x%08X cheatsEnabled=%u",
              name, version, dllFile, dataCrc, appBinCrc, modDllCrc, cheats);
    out[cap - 1u] = '\0';
    return true;
}

extern "C" void LvoiProbeRecordCopied(const unsigned char* frame);

extern "C" void LvoiProbeRecordCopied(const unsigned char* frame) {
    if (!frame) { ++g_probeRefusals; g_probeReason = "probe_frame_null"; return; }
    unsigned sourceVa = 0;
    if (!ReadU32At((unsigned)(ULONG_PTR)frame + kProbeFrameSrcOff, &sourceVa)) {
        ++g_probeRefusals;
        g_probeReason = "probe_frame_unreadable";
        return;
    }
    const unsigned char* source = (const unsigned char*)(ULONG_PTR)sourceVa;
    char line[512];
    if (!ProbeDescribeRecord(source, line, sizeof(line))) {
        LVOI_LOG("IDENTITY_PROBE refused=%s", g_probeReason);
        return;
    }
    LVOI_LOG("%s", line);
}

unsigned BuildProbeStub(unsigned char* out, unsigned stubVa) {
    if (!out) return 0u;
    unsigned n = 0;
    out[n++] = 0x9C;
    out[n++] = 0x60;
    out[n++] = 0x89; out[n++] = 0xE0;
    out[n++] = 0x50;
    out[n++] = 0xB8;
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&LvoiProbeRecordCopied; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;
    out[n++] = 0x61;
    out[n++] = 0x9D;
    out[n++] = 0x6A; out[n++] = 0xFF;
    out[n++] = 0x64; out[n++] = 0xA1;
    out[n++] = 0x00; out[n++] = 0x00; out[n++] = 0x00; out[n++] = 0x00;
    out[n++] = 0xE9;
    { const int rel = (int)(kProbeResumeVa - (stubVa + n + 4u)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

bool ProbeStubConsistent(const unsigned char* s, unsigned stubVa, unsigned len) {
    if (!s || len != kProbeStubLength) return false;
    unsigned char expected[kProbeStubLength];
    if (BuildProbeStub(expected, stubVa) != len) return false;
    for (unsigned i = 0; i < kProbeStubLength; ++i)
        if (s[i] != expected[i]) return false;
    return true;
}

bool InstallProbe(const char** why) {
    if (why) *why = "probe_unresolved";
    if (g_probeInstalled) { if (why) *why = "probe_already_installed"; return true; }
    if (!EngineIdentityOk(why)) return false;
    if (!VerifyProducerContext(why)) return false;
    if (!ProbeSignatureMatches(kProbeSiteVa, why)) return false;
    unsigned char* stub = (unsigned char*)VirtualAlloc(0, 0x1000u, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!stub) { if (why) *why = "probe_stub_alloc_failed"; return false; }
    const unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    const unsigned len = BuildProbeStub(stub, stubVa);
    if (!ProbeStubConsistent(stub, stubVa, len)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        if (why) *why = "probe_stub_verify_failed";
        return false;
    }
    for (unsigned i = 0; i < kProbeSteal; ++i) g_probeSaved[i] = *(const unsigned char*)(kProbeSiteVa + i);
    unsigned char patch[kProbeSteal];
    memset(patch, 0x90, sizeof(patch));
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)(stubVa - (kProbeSiteVa + 5u));
    if (!WriteCode((void*)kProbeSiteVa, patch, 5u)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        if (why) *why = "probe_write_failed";
        return false;
    }
    unsigned char back[5];
    for (unsigned i = 0; i < 5u; ++i) back[i] = *(const unsigned char*)(kProbeSiteVa + i);
    if (back[0] != 0xE9 || memcmp(back, patch, 5u) != 0) {
        WriteCode((void*)kProbeSiteVa, g_probeSaved, kProbeSteal);
        VirtualFree(stub, 0, MEM_RELEASE);
        if (why) *why = "probe_readback_mismatch";
        return false;
    }
    g_probeStub = stub;
    g_probeInstalled = true;
    if (why) *why = "probe_installed";
    return true;
}

void UninstallProbe() {
    if (!g_probeInstalled) return;
    WriteCode((void*)kProbeSiteVa, g_probeSaved, kProbeSteal);
    if (g_probeStub) VirtualFree(g_probeStub, 0, MEM_RELEASE);
    g_probeStub = 0;
    g_probeInstalled = false;
}

#else

void UninstallProbe() {}

#endif

bool ProbeInstalled() {
#if defined(LVOI_ENABLE_IDENTITY_PROBE)
    return g_probeInstalled;
#else
    return false;
#endif
}

// ===========================================================================
// 10. self-test: synthetic identity page, synthetic record and policy checks
// ===========================================================================
namespace {

unsigned g_selfTestChecks = 0u;
unsigned g_selfTestFail = 0u;

void Check(bool ok, unsigned code) {
    ++g_selfTestChecks;
    if (!ok && g_selfTestFail == 0u) g_selfTestFail = code;
}

void PutU16(unsigned va, unsigned value) { *(unsigned short*)(ULONG_PTR)va = (unsigned short)value; }
void PutU32(unsigned va, unsigned value) { *(unsigned*)(ULONG_PTR)va = value; }

void PutRecordString(unsigned record, unsigned offset, unsigned ptr, unsigned length) {
    PutU32(record + offset + 0x00u, ptr);
    PutU32(record + offset + 0x04u, kMaxRecordString + 1u);
    PutU32(record + offset + 0x08u, length);
}

unsigned g_fakeAssignCalls = 0u;

bool FakeAssign(void* context, void* stringObject, const char* text) {
    (void)context;
    if (!stringObject || !text) return false;
    unsigned* s = (unsigned*)stringObject;
    s[0] = (unsigned)(ULONG_PTR)text;
    s[1] = kMaxRecordString + 1u;
    s[2] = (unsigned)lstrlenA(text);
    ++g_fakeAssignCalls;
    return true;
}

void FillRecord(unsigned record, unsigned namePtr, unsigned nameLen,
                unsigned versionPtr, unsigned versionLen) {
    memset((void*)(ULONG_PTR)record, 0, kRecordSize);
    PutRecordString(record, kModNameOffset, namePtr, nameLen);
    PutRecordString(record, kModVersionOffset, versionPtr, versionLen);
    PutRecordString(record, kModDllFileOffset, 0u, 0u);
    PutU32(record + kDataCrcOffset, 0u);
    PutU32(record + kAppBinCrcOffset, 0x13u);
    PutU32(record + kModDllCrcOffset, 0u);
    *(unsigned char*)(ULONG_PTR)(record + kCheatsOffset) = 0u;
}

} // namespace

unsigned SelfTest(char* detail, unsigned cap) {
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x8000u, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) {
        if (detail && cap) wsprintfA(detail, "fail[allocate]");
        return 1u;
    }

    const unsigned savedSiteVa = g_siteVa;
    const unsigned savedGlobalVa = g_serviceGlobalVa;
    const bool savedSynthetic = g_selfTestSyntheticImage;
    const bool savedInstalled = g_installed;
    const bool savedStopped = g_stopped;
    const bool savedPatch = g_patchInstalled;
    const unsigned savedPatchWrites = g_patchWrites;
    const unsigned savedRestoreWrites = g_restoreWrites;
    const unsigned savedPatchRefusals = g_patchRefusals;
    const unsigned savedRestoreRefusals = g_restoreRefusals;
    const unsigned savedAssignCalls = g_assignCalls;
    const unsigned savedRewrites = g_recordRewrites;
    const unsigned savedNotifications = g_notifications;
    const unsigned savedDispatches = g_dispatches;
    const unsigned savedEngagedDispatches = g_engagedDispatches;
    const bool savedSelectionEngaged = g_lastSelectionEngaged;
    const unsigned savedRefusals = g_refusals;
    const char* savedLastReason = g_lastReason;
    const char* savedInstallRefusal = g_installRefusal;
    const LssSessionStateV1 savedTestSession = g_testSession;
    const unsigned savedTestAnswer = g_testSessionAnswer;
    const lss::network::OnlineCompatibilityPolicy savedPolicy = CurrentPolicy();
    char savedSourceBuf[32], savedTargetBuf[32], savedVerBuf[16];
    memcpy(savedSourceBuf, g_sourceModStorage, sizeof(savedSourceBuf));
    memcpy(savedTargetBuf, g_targetModStorage, sizeof(savedTargetBuf));
    memcpy(savedVerBuf, g_expectedVersionStorage, sizeof(savedVerBuf));
    unsigned char savedSavedSite[kSiteLength];
    memcpy(savedSavedSite, g_savedSite, sizeof(savedSavedSite));

    (void)lss::network::ConfigureOnlineCompatibilityPolicy(
        lss::network::DefaultOnlineCompatibilityPolicy(lss::version::kProductLss));

    g_selfTestChecks = 0u;
    g_selfTestFail = 0u;
    g_siteVa = (unsigned)(ULONG_PTR)page + 0x100u;
    g_serviceGlobalVa = (unsigned)(ULONG_PTR)page + 0x200u;
    const unsigned serviceVa = (unsigned)(ULONG_PTR)page + 0x300u;
    const unsigned recordVa = serviceVa + kRecordOffset;
    const unsigned nameLssVa = (unsigned)(ULONG_PTR)page + 0x2000u;
    const unsigned versionVa = (unsigned)(ULONG_PTR)page + 0x2100u;
    const unsigned nameDow2Va = (unsigned)(ULONG_PTR)page + 0x2200u;
    lstrcpyA((char*)(ULONG_PTR)nameLssVa, "LSS");
    lstrcpyA((char*)(ULONG_PTR)versionVa, "3.19");
    lstrcpyA((char*)(ULONG_PTR)nameDow2Va, "DOW2");
    PutU32(g_serviceGlobalVa, serviceVa);

    g_selfTestSyntheticImage = true;
    g_patchInstalled = false;
    g_installed = true;
    g_stopped = false;
    g_patchWrites = 0u;
    g_restoreWrites = 0u;
    g_patchRefusals = 0u;
    g_restoreRefusals = 0u;
    g_assignCalls = 0u;
    g_recordRewrites = 0u;
    g_notifications = 0u;
    g_refusals = 0u;
    memset(g_savedSite, 0, sizeof(g_savedSite));
    memset(g_savedModName, 0, sizeof(g_savedModName));
    g_testRecordOps.assign = &FakeAssign;
    g_testRecordOps.context = 0;

    const char* why = 0;

    // --- identity fields -----------------------------------------------------
    {
        const unsigned identityVa = (unsigned)(ULONG_PTR)page + 0x1000u;
        *(unsigned char*)(ULONG_PTR)identityVa = 'M';
        *(unsigned char*)(ULONG_PTR)(identityVa + 1u) = 'Z';
        PutU32(identityVa + 0x3Cu, 0x80u);
        *(unsigned char*)(ULONG_PTR)(identityVa + 0x80u) = 'P';
        *(unsigned char*)(ULONG_PTR)(identityVa + 0x81u) = 'E';
        *(unsigned char*)(ULONG_PTR)(identityVa + 0x82u) = 0u;
        *(unsigned char*)(ULONG_PTR)(identityVa + 0x83u) = 0u;
        PutU16(identityVa + 0x84u, kMachine);
        PutU32(identityVa + 0x88u, kTimeDateStamp);
        PutU32(identityVa + 0x80u + 0x18u + 0x38u, kSizeOfImage);
        EngineIdentity got;
        Check(ReadEngineIdentity(identityVa, &got, &why) && lstrcmpA(why, "engine_identity_readable") == 0, 2u);
        const EngineIdentity want = { identityVa, kTimeDateStamp, kSizeOfImage, kMachine };
        Check(IdentityFieldsMatch(got, want, &why) && lstrcmpA(why, "engine_identity_matches") == 0, 3u);
        Check(!IdentityFieldsMatch(got, kExpectedEngine, &why) &&
              lstrcmpA(why, "engine_base_mismatch") == 0, 4u);
        EngineIdentity wrong = want;
        wrong.timeDateStamp ^= 1u;
        Check(!IdentityFieldsMatch(got, wrong, &why) &&
              lstrcmpA(why, "engine_time_date_stamp_mismatch") == 0, 5u);
        wrong = want;
        wrong.sizeOfImage ^= 1u;
        Check(!IdentityFieldsMatch(got, wrong, &why) &&
              lstrcmpA(why, "engine_size_of_image_mismatch") == 0, 6u);
        wrong = want;
        wrong.machine ^= 1u;
        Check(!IdentityFieldsMatch(got, wrong, &why) &&
              lstrcmpA(why, "engine_machine_mismatch") == 0, 7u);
        Check(!ReadEngineIdentity(0x10u, &got, &why) && lstrcmpA(why, "engine_base_unreadable") == 0, 8u);
#if !defined(LSS_UNIFIED_RUNTIME)
        Check(!EngineIdentityOk(&why) && lstrcmpA(why, "engine_identity_unproven") == 0, 9u);
#else
        ++g_selfTestChecks;
#endif
    }

    // --- signature: the real bytes, then every single-byte mutation ---------
    memcpy((void*)(ULONG_PTR)g_siteVa, kSiteSignature, kSiteLength);
    Check(SignatureMatches(g_siteVa, &why) && lstrcmpA(why, "site_signature_matches") == 0, 10u);
    for (unsigned i = 0; i < kSiteLength; ++i) {
        unsigned char saved = *(unsigned char*)(ULONG_PTR)(g_siteVa + i);
        *(unsigned char*)(ULONG_PTR)(g_siteVa + i) = (unsigned char)(saved ^ 0x5Au);
        const bool refused = !SignatureMatches(g_siteVa, &why) && SignatureFirstMismatch(g_siteVa) == (int)i;
        *(unsigned char*)(ULONG_PTR)(g_siteVa + i) = saved;
        Check(refused, 11u + i);
    }
    Check(SignatureFirstMismatch(g_siteVa) < 0, 18u);

    // --- LSS fast-path patch and restore are exact ---------------------------
    Check(PatchSite(&why) && lstrcmpA(why, "site_patched") == 0 && g_patchInstalled, 20u);
    Check(g_patchWrites == 1u, 21u);
    Check(*(unsigned char*)(ULONG_PTR)g_siteVa == kSitePatch[0] &&
          *(unsigned char*)(ULONG_PTR)(g_siteVa + 1u) == kSitePatch[1], 22u);
    {
        bool tail = true;
        for (unsigned i = 2u; i < kSiteLength; ++i)
            if (*(unsigned char*)(ULONG_PTR)(g_siteVa + i) != kSiteSignature[i]) tail = false;
        Check(tail, 23u);
    }
    Check(SignatureFirstMismatch(g_siteVa) >= 0, 24u);
    Check(RestoreSite(&why) && lstrcmpA(why, "site_restored") == 0 && !g_patchInstalled, 25u);
    Check(g_restoreWrites == 1u, 26u);
    {
        bool exact = true;
        for (unsigned i = 0; i < kSiteLength; ++i)
            if (*(unsigned char*)(ULONG_PTR)(g_siteVa + i) != kSiteSignature[i]) exact = false;
        Check(exact, 27u);
    }
    {
        const unsigned writesBefore = g_restoreWrites;
        Check(RestoreSite(&why) && lstrcmpA(why, "site_already_original") == 0 &&
              g_restoreWrites == writesBefore, 28u);
    }

    // --- unified DOW2 identity across SOLO/AI/EDITABLE/VANILLA and restore on unrecognized phase ---
    {
        LssSessionStateV1 state;
        memset(&state, 0, sizeof(state));
        state.abi_version = LSS_SESSION_STATE_ABI_V1;
        state.struct_size = sizeof(state);
        state.phase = 99u;
        state.start_kind = LSS_START_LOCAL;
        state.global_mode = LSS_MODE_SOLO;
        const unsigned patchBefore = g_patchWrites;
        const unsigned restoreBefore = g_restoreWrites;
        Check(ApplyForSession(state, &why) && lstrcmpA(why, "phase_unrecognized") == 0, 29u);
        Check(g_patchWrites == patchBefore && g_restoreWrites == restoreBefore &&
              SignatureFirstMismatch(g_siteVa) < 0, 30u);

        state.phase = LSS_SESSION_FROZEN;
        state.global_mode = LSS_MODE_SOLO;
        state.generation = 5u;
        state.freeze_generation = 5u;
        Check(ApplyForSession(state, &why) && lstrcmpA(why, "vanilla_stock_identity") == 0, 31u);
        Check(g_patchInstalled && *(unsigned char*)(ULONG_PTR)g_siteVa == kSitePatch[0], 32u);

        state.global_mode = LSS_MODE_AI;
        Check(ApplyForSession(state, &why) && lstrcmpA(why, "vanilla_stock_identity") == 0 && g_patchInstalled, 33u);

        state.phase = LSS_SESSION_EDITABLE;
        state.start_kind = LSS_START_NONE;
        Check(ApplyForSession(state, &why) && lstrcmpA(why, "vanilla_stock_identity") == 0 && g_patchInstalled, 34u);
    }

    // --- VANILLA + restore on unrecognized phase/mode -------------------------
    FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
    {
        LssSessionStateV1 state;
        memset(&state, 0, sizeof(state));
        state.abi_version = LSS_SESSION_STATE_ABI_V1;
        state.struct_size = sizeof(state);
        state.phase = LSS_SESSION_FROZEN;
        state.start_kind = LSS_START_VANILLA_SEARCH;
        state.global_mode = LSS_MODE_VANILLA;
        state.generation = 6u;
        state.freeze_generation = 6u;
        Check(ApplyForSession(state, &why) && lstrcmpA(why, "vanilla_stock_identity") == 0, 35u);
        Check(g_patchInstalled, 36u);
        Check(*(unsigned char*)(ULONG_PTR)g_siteVa == kSitePatch[0] &&
              *(unsigned char*)(ULONG_PTR)(g_siteVa + 1u) == kSitePatch[1], 37u);
        char name[32];
        Check(ReadRecordString(recordVa, kModNameOffset, name, sizeof(name), &why) &&
              lstrcmpA(name, "DOW2") == 0, 38u);
        Check(g_recordRewrites == 1u, 39u);
        state.phase = LSS_SESSION_FROZEN;
        state.start_kind = LSS_START_LOCAL;
        state.global_mode = 99u;
        state.generation = 7u;
        state.freeze_generation = 7u;
        Check(ApplyForSession(state, &why) && lstrcmpA(why, "frozen_mode_unrecognized") == 0, 40u);
        bool exact = true;
        for (unsigned i = 0; i < kSiteLength; ++i)
            if (*(unsigned char*)(ULONG_PTR)(g_siteVa + i) != kSiteSignature[i]) exact = false;
        Check(exact && !g_patchInstalled, 41u);
        Check(ReadRecordString(recordVa, kModNameOffset, name, sizeof(name), &why) &&
              lstrcmpA(name, "LSS") == 0, 72u);
    }

    // --- the session reader's own refusals ----------------------------------
    {
        g_testSession = LssSessionStateV1();
        g_testSession.abi_version = LSS_SESSION_STATE_ABI_V1;
        g_testSession.struct_size = sizeof(g_testSession);
        g_testSession.phase = LSS_SESSION_FROZEN;
        g_testSession.start_kind = LSS_START_VANILLA_SEARCH;
        g_testSession.global_mode = LSS_MODE_VANILLA;
        g_testSession.generation = 8u;
        g_testSession.freeze_generation = 9u;
        LssSessionStateV1 read;
        Check(!ReadProductSession(&read, &why) && lstrcmpA(why, "generation_mismatch") == 0, 42u);
        g_testSession.freeze_generation = 8u;
        g_testSessionAnswer = 0u;
        Check(!ReadProductSession(&read, &why) && lstrcmpA(why, "provider_query_failed") == 0, 43u);
        g_testSessionAnswer = 1u;
        Check(ReadProductSession(&read, &why) && lstrcmpA(why, "snapshot_valid") == 0, 44u);
    }

    // --- the belt's refusals and success ------------------------------------
    {
        FillRecord(recordVa, 0u, 0u, 0u, 0u);
        RecordOps ops;
        ops.assign = &FakeAssign;
        ops.context = 0;
        const unsigned before = g_fakeAssignCalls;
        PutU32(g_serviceGlobalVa, 0u);
        Check(!RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_service_null") == 0 &&
              g_fakeAssignCalls == before, 45u);
        PutU32(g_serviceGlobalVa, serviceVa);
        PutRecordString(recordVa, kModVersionOffset, nameLssVa, 3u);
        Check(!RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_version_mismatch") == 0, 46u);
        lstrcpyA((char*)(ULONG_PTR)nameLssVa, "INVALID");
        PutRecordString(recordVa, kModVersionOffset, nameLssVa, 7u);
        Check(!RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_not_populated") == 0, 47u);
        FillRecord(recordVa, nameDow2Va, 4u, versionVa, 4u);
        const unsigned beforeStock = g_fakeAssignCalls;
        Check(RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_already_stock") == 0 &&
              g_fakeAssignCalls == beforeStock, 48u);
        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
        lstrcpyA((char*)(ULONG_PTR)nameLssVa, "LSS");
        Check(RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_stock") == 0, 49u);
        char name[32];
        Check(ReadRecordString(recordVa, kModNameOffset, name, sizeof(name), &why) &&
              lstrcmpA(name, "DOW2") == 0 && g_fakeAssignCalls == beforeStock + 1u, 50u);
        Check(RecordRestoreWith(ops, &why) && lstrcmpA(why, "record_restored") == 0, 73u);
        Check(ReadRecordString(recordVa, kModNameOffset, name, sizeof(name), &why) &&
              lstrcmpA(name, "LSS") == 0, 74u);
        FillRecord(recordVa, nameLssVa, kMaxRecordString + 1u, versionVa, 4u);
        Check(!RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_string_too_long") == 0, 51u);
        FillRecord(recordVa, 0u, 1u, versionVa, 4u);
        Check(!RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_string_null") == 0, 52u);
        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
    }

    // --- install refuses without the runtime SHA-256 proof ------------------
    {
        g_selfTestSyntheticImage = false;
        g_installed = false;
        const unsigned writesBefore = g_patchWrites;
        if (!EngineIdentityOk(&why)) {
            Check(!Install(), 53u);
            Check(lstrcmpA(g_installRefusal, "engine_identity_unproven") == 0 ||
                  lstrcmpA(g_installRefusal, "engine_module_mismatch") == 0, 54u);
            Check(!PatchSite(&why) &&
                  (lstrcmpA(why, "engine_identity_unproven") == 0 ||
                   lstrcmpA(why, "engine_module_mismatch") == 0) &&
                  g_patchWrites == writesBefore, 55u);
        } else {
            g_selfTestChecks += 3u;
        }
        g_installed = true;
        g_selfTestSyntheticImage = true;
    }

    // --- dispatch and mode selection ----------------------------------------
    {
        LssSessionStateV1 editable;
        memset(&editable, 0, sizeof(editable));
        editable.abi_version = LSS_SESSION_STATE_ABI_V1;
        editable.struct_size = (LssU32)sizeof(editable);
        editable.phase = LSS_SESSION_EDITABLE;
        editable.start_kind = LSS_START_NONE;
        editable.global_mode = LSS_MODE_VANILLA;
        editable.generation = 12u;
        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
        lstrcpyA((char*)(ULONG_PTR)nameLssVa, "LSS");
        bool engaged = false;
        const unsigned patchBefore = g_patchWrites;
        Check(ApplyForState(editable, false, &why, &engaged) && engaged &&
              lstrcmpA(why, "vanilla_stock_identity") == 0 && g_patchInstalled, 56u);
        char dispatchName[32];
        Check(ReadRecordString(recordVa, kModNameOffset, dispatchName, sizeof(dispatchName), &why) &&
              lstrcmpA(dispatchName, "DOW2") == 0, 57u);
        const unsigned patches = g_patchWrites;
        const unsigned rewrites = g_recordRewrites;
        Check(ApplyForState(editable, true, &why, &engaged) && engaged &&
              g_patchWrites == patches && g_recordRewrites == rewrites, 58u);
        editable.global_mode = 99u;
        const unsigned restores = g_restoreWrites;
        Check(ApplyForState(editable, false, &why, &engaged) && !engaged &&
              lstrcmpA(why, "editable_mode_unrecognized") == 0 &&
              g_restoreWrites == restores + 1u && !g_patchInstalled &&
              SignatureFirstMismatch(g_siteVa) < 0, 59u);
        Check(g_patchWrites >= patchBefore, 60u);

        editable.global_mode = LSS_MODE_VANILLA;
        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
        lstrcpyA((char*)(ULONG_PTR)nameLssVa, "LSS");
        g_testSession = editable;
        g_testSessionAnswer = 1u;
        g_patchWrites = 0u;
        g_recordRewrites = 0u;
        g_restoreWrites = 0u;
        g_dispatches = 0u;
        g_engagedDispatches = 0u;
        NotifySearchDispatch(0u);
        Check(g_dispatches == 1u && g_engagedDispatches == 1u && g_patchInstalled &&
              g_patchWrites == 1u, 61u);
        Check(ReadRecordString(recordVa, kModNameOffset, dispatchName, sizeof(dispatchName), &why) &&
              lstrcmpA(dispatchName, "DOW2") == 0 && g_recordRewrites == 1u, 62u);
        LssSessionStateV1 ai = editable;
        ai.global_mode = LSS_MODE_AI;
        g_testSession = ai;
        NotifySearchDispatch(2u);
        Check(g_dispatches == 2u && g_engagedDispatches == 2u && g_patchInstalled &&
              g_patchWrites == 1u && g_restoreWrites == 0u, 63u);

        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
        lstrcpyA((char*)(ULONG_PTR)nameLssVa, "LSS");
        g_testSession = editable;
        (void)RestoreSite(&why);
        g_patchWrites = 0u;
        g_recordRewrites = 0u;
        g_restoreWrites = 0u;
        g_lastSelectionEngaged = false;
        NotifyModeSelection((unsigned)LSS_MODE_VANILLA);
        Check(g_patchInstalled && g_patchWrites == 1u && g_recordRewrites == 1u, 64u);
        g_testSession = ai;
        g_lastSelectionEngaged = true;
        NotifyModeSelection((unsigned)LSS_MODE_AI);
        Check(g_patchInstalled && g_restoreWrites == 0u && g_patchWrites == 1u, 65u);
    }

    // --- LSSFS PinnedModAlias ("finalstand" / dynamic descriptor version) -----
    {
        Check(RestoreSite(&why), 75u);
        RecordOps ops = { &FakeAssign, 0 };
        (void)RecordRestoreWith(ops, &why);
        memset(g_savedModName, 0, sizeof(g_savedModName));

        const lss::network::OnlineCompatibilityPolicy fsPolicy =
            lss::network::DefaultOnlineCompatibilityPolicy(lss::version::kProductLssFs, LSS_PINNED_FINAL_STAND_VERSION);
        Check(lss::network::ConfigureOnlineCompatibilityPolicy(fsPolicy), 76u);

        memcpy((void*)(ULONG_PTR)g_siteVa, kSiteSignature, kSiteLength);
        g_patchInstalled = false;
        Check(PatchSite(&why) && lstrcmpA(why, "site_patched") == 0 && g_patchInstalled, 77u);
        const unsigned targetVa = static_cast<unsigned>(reinterpret_cast<uintptr_t>(g_targetModStorage));
        Check(*(unsigned char*)(ULONG_PTR)(g_siteVa + 0u) == 0xEBu &&
              *(unsigned char*)(ULONG_PTR)(g_siteVa + 1u) == 0x00u &&
              *(unsigned char*)(ULONG_PTR)(g_siteVa + 2u) == 0xB8u &&
              *(unsigned*)(ULONG_PTR)(g_siteVa + 3u) == targetVa, 78u);
        Check(lstrcmpA((const char*)(ULONG_PTR)targetVa, "finalstand") == 0, 79u);
        Check(PatchSite(&why) && lstrcmpA(why, "site_already_patched") == 0, 80u);

        const unsigned fsNameVa = (unsigned)(ULONG_PTR)page + 0x2400u;
        const unsigned fsVerVa = (unsigned)(ULONG_PTR)page + 0x2500u;
        lstrcpyA((char*)(ULONG_PTR)fsNameVa, "LSSFS");
        lstrcpyA((char*)(ULONG_PTR)fsVerVa, LSS_PINNED_FINAL_STAND_VERSION);
        FillRecord(recordVa, fsNameVa, 5u, fsVerVa,
                   static_cast<unsigned>(lstrlenA(LSS_PINNED_FINAL_STAND_VERSION)));
        Check(RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_stock") == 0, 81u);
        char recName[32];
        Check(ReadRecordString(recordVa, kModNameOffset, recName, sizeof(recName), &why) &&
              lstrcmpA(recName, "finalstand") == 0, 82u);
        Check(RecordRestoreWith(ops, &why) && lstrcmpA(why, "record_restored") == 0, 83u);
        Check(ReadRecordString(recordVa, kModNameOffset, recName, sizeof(recName), &why) &&
              lstrcmpA(recName, "LSSFS") == 0, 84u);

        lstrcpyA((char*)(ULONG_PTR)fsVerVa, "0.9");
        Check(!RecordRewriteWith(ops, &why) && lstrcmpA(why, "record_version_mismatch") == 0, 85u);

        Check(RestoreSite(&why) && lstrcmpA(why, "site_restored") == 0 && !g_patchInstalled, 86u);
        Check(SignatureFirstMismatch(g_siteVa) < 0, 87u);
    }

#if defined(LVOI_ENABLE_IDENTITY_PROBE)
    {
        unsigned char stub[64];
        const unsigned stubVa = (unsigned)(ULONG_PTR)page + 0x3000u;
        const unsigned len = BuildProbeStub(stub, stubVa);
        Check(len == kProbeStubLength, 66u);
        Check(ProbeStubConsistent(stub, stubVa, len), 67u);
        memcpy((void*)(ULONG_PTR)(g_siteVa + 0x40u), kProbeOriginal, kProbeSteal);
        Check(ProbeSignatureMatches(g_siteVa + 0x40u, &why), 68u);
        *(unsigned char*)(ULONG_PTR)(g_siteVa + 0x40u + 3u) ^= 0x11u;
        Check(!ProbeSignatureMatches(g_siteVa + 0x40u, &why), 69u);
        memcpy((void*)(ULONG_PTR)(g_siteVa + 0x40u), kProbeOriginal, kProbeSteal);
        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
        char line[512];
        Check(ProbeDescribeRecord((const unsigned char*)(ULONG_PTR)recordVa, line, sizeof(line)) &&
              strstr(line, "modName=\"LSS\"") != 0 && strstr(line, "modVersion=\"3.19\"") != 0,
              70u);
        FillRecord(recordVa, nameLssVa, kMaxRecordString + 1u, versionVa, 4u);
        Check(!ProbeDescribeRecord((const unsigned char*)(ULONG_PTR)recordVa, line, sizeof(line)),
              71u);
        FillRecord(recordVa, nameLssVa, 3u, versionVa, 4u);
    }
#endif

    // Restore everything the self-test touched.
    g_siteVa = savedSiteVa;
    g_serviceGlobalVa = savedGlobalVa;
    g_selfTestSyntheticImage = savedSynthetic;
    g_installed = savedInstalled;
    g_stopped = savedStopped;
    g_patchInstalled = savedPatch;
    g_patchWrites = savedPatchWrites;
    g_restoreWrites = savedRestoreWrites;
    g_patchRefusals = savedPatchRefusals;
    g_restoreRefusals = savedRestoreRefusals;
    g_assignCalls = savedAssignCalls;
    g_recordRewrites = savedRewrites;
    g_savedModName[0] = '\0';
    g_notifications = savedNotifications;
    g_dispatches = savedDispatches;
    g_engagedDispatches = savedEngagedDispatches;
    g_lastSelectionEngaged = savedSelectionEngaged;
    g_refusals = savedRefusals;
    g_lastReason = savedLastReason;
    g_installRefusal = savedInstallRefusal;
    g_testSession = savedTestSession;
    g_testSessionAnswer = savedTestAnswer;
    g_policyMode = savedPolicy.mode;
    g_useStockFastPath = savedPolicy.useStockDow2LiteralFastPath;
    memcpy(g_sourceModStorage, savedSourceBuf, sizeof(g_sourceModStorage));
    memcpy(g_targetModStorage, savedTargetBuf, sizeof(g_targetModStorage));
    memcpy(g_expectedVersionStorage, savedVerBuf, sizeof(g_expectedVersionStorage));
    g_testRecordOps.assign = 0;
    g_testRecordOps.context = 0;
    memcpy(g_savedSite, savedSavedSite, sizeof(g_savedSite));
    VirtualFree(page, 0, MEM_RELEASE);

    if (detail && cap) {
        if (g_selfTestFail)
            wsprintfA(detail, "fail[%u] checks=%u", g_selfTestFail, g_selfTestChecks);
        else
            wsprintfA(detail, "ok checks=%u", g_selfTestChecks);
    }
    return g_selfTestFail;
}

// ===========================================================================
// 11. exports (observability for a self-test host and a later live run)
// ===========================================================================
extern "C" __declspec(dllexport) int LvoiSelfTest(char* detail, unsigned cap) {
    return (int)SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int LvoiInstall() { return Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void LvoiUninstall() { Uninstall(); }
extern "C" __declspec(dllexport) void LvoiNotifySessionChanged() { NotifySessionChanged(); }
extern "C" __declspec(dllexport) void LvoiNotifySearchDispatch(unsigned dispatchMode) {
    NotifySearchDispatch(dispatchMode);
}
extern "C" __declspec(dllexport) void LvoiNotifyModeSelection(unsigned globalMode) {
    NotifyModeSelection(globalMode);
}
extern "C" __declspec(dllexport) int LvoiInstalled() { return g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) int LvoiPatched() { return g_patchInstalled ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned LvoiPatchWrites() { return g_patchWrites; }
extern "C" __declspec(dllexport) unsigned LvoiRestoreWrites() { return g_restoreWrites; }
extern "C" __declspec(dllexport) unsigned LvoiRecordRewrites() { return g_recordRewrites; }
extern "C" __declspec(dllexport) unsigned LvoiNotifications() { return g_notifications; }
extern "C" __declspec(dllexport) unsigned LvoiDispatches() { return g_dispatches; }
extern "C" __declspec(dllexport) unsigned LvoiEngagedDispatches() { return g_engagedDispatches; }
extern "C" __declspec(dllexport) unsigned LvoiRefusals() { return g_refusals; }
extern "C" __declspec(dllexport) const char* LvoiLastReason() { return g_lastReason; }
extern "C" __declspec(dllexport) const char* LvoiInstallRefusal() { return g_installRefusal; }
extern "C" __declspec(dllexport) unsigned LvoiSiteVa() { return g_siteVa; }
extern "C" __declspec(dllexport) unsigned LvoiRecordOffset() { return kRecordOffset; }

#if defined(LVOI_ENABLE_IDENTITY_PROBE)
extern "C" __declspec(dllexport) unsigned LvoiBuildProbeStub(unsigned char* out, unsigned stubVa) {
    return BuildProbeStub(out, stubVa);
}
extern "C" __declspec(dllexport) unsigned LvoiProbeRefusals() { return g_probeRefusals; }
#endif

} // namespace lvoi

// ===========================================================================
// 12. generalized policy API and runtime component entry
// ===========================================================================
namespace lss::network {

OnlineCompatibilityPolicy DefaultOnlineCompatibilityPolicy(unsigned productId,
                                                         const char* expectedVersion) {
    if (productId == lss::version::kProductLss) {
        return {
            CompatibilityIdentityMode::UnifiedDow2,
            "LSS",
            "DOW2",
            (expectedVersion && expectedVersion[0]) ? expectedVersion : "3.19",
            true,
        };
    }
    if (productId == lss::version::kProductLssFs) {
        return {
            CompatibilityIdentityMode::PinnedModAlias,
            "LSSFS",
            "finalstand",
            (expectedVersion && expectedVersion[0]) ? expectedVersion : LSS_PINNED_FINAL_STAND_VERSION,
            false,
        };
    }
    return {
        CompatibilityIdentityMode::Disabled,
        "",
        "",
        "",
        false,
    };
}

bool ConfigureOnlineCompatibilityPolicy(const OnlineCompatibilityPolicy& policy) {
    if (policy.mode == CompatibilityIdentityMode::Disabled) {
        lvoi::g_policyMode = CompatibilityIdentityMode::Disabled;
        lvoi::g_useStockFastPath = false;
        lvoi::g_sourceModStorage[0] = '\0';
        lvoi::g_targetModStorage[0] = '\0';
        lvoi::g_expectedVersionStorage[0] = '\0';
        return true;
    }
    char src[32] = {}, dst[32] = {}, ver[16] = {};
    if (!lvoi::CopyBoundedPolicyString(policy.sourceModName, src, sizeof(src)) ||
        !lvoi::CopyBoundedPolicyString(policy.targetModName, dst, sizeof(dst)) ||
        !lvoi::CopyBoundedPolicyString(policy.expectedVersion, ver, sizeof(ver))) {
        return false;
    }
    lvoi::g_policyMode = policy.mode;
    lvoi::g_useStockFastPath = policy.useStockDow2LiteralFastPath;
    memcpy(lvoi::g_sourceModStorage, src, sizeof(lvoi::g_sourceModStorage));
    memcpy(lvoi::g_targetModStorage, dst, sizeof(lvoi::g_targetModStorage));
    memcpy(lvoi::g_expectedVersionStorage, ver, sizeof(lvoi::g_expectedVersionStorage));
    return true;
}

OnlineCompatibilityPolicy ActiveOnlineCompatibilityPolicy() {
    return lvoi::CurrentPolicy();
}

bool BuildCompatSitePatch(const OnlineCompatibilityPolicy& policy,
                          unsigned targetLiteralVa,
                          unsigned char* outPatch,
                          unsigned outCap,
                          unsigned* patchLenOut,
                          const char** why) {
    if (patchLenOut) *patchLenOut = 0u;
    if (why) *why = "compat_patch_invalid";
    if (policy.mode == CompatibilityIdentityMode::Disabled) {
        if (why) *why = "compat_policy_disabled";
        return false;
    }
    if (!policy.targetModName || !policy.targetModName[0] || strlen(policy.targetModName) > 31u ||
        !outPatch) {
        return false;
    }
    if (policy.useStockDow2LiteralFastPath) {
        if (outCap < 2u) {
            if (why) *why = "compat_patch_buffer_small";
            return false;
        }
        outPatch[0] = 0xEBu;
        outPatch[1] = 0x00u;
        if (patchLenOut) *patchLenOut = 2u;
        if (why) *why = "compat_patch_built";
        return true;
    }
    if (outCap < lvoi::kSiteLength) {
        if (why) *why = "compat_patch_buffer_small";
        return false;
    }
    if (targetLiteralVa == 0u) {
        if (why) *why = "compat_target_literal_null";
        return false;
    }
    outPatch[0] = 0xEBu;
    outPatch[1] = 0x00u;
    outPatch[2] = 0xB8u;
    outPatch[3] = static_cast<unsigned char>(targetLiteralVa & 0xFFu);
    outPatch[4] = static_cast<unsigned char>((targetLiteralVa >> 8u) & 0xFFu);
    outPatch[5] = static_cast<unsigned char>((targetLiteralVa >> 16u) & 0xFFu);
    outPatch[6] = static_cast<unsigned char>((targetLiteralVa >> 24u) & 0xFFu);
    if (patchLenOut) *patchLenOut = lvoi::kSiteLength;
    if (why) *why = "compat_patch_built";
    return true;
}

unsigned RunOnlineCompatibilityIdentitySelfTest(char* detail, unsigned cap) {
    return lvoi::SelfTest(detail, cap);
}

bool IsOnlineCompatibilityIdentityActive() {
    return lvoi::g_installed && !lvoi::g_stopped && lvoi::g_patchInstalled;
}

} // namespace lss::network

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss {
namespace runtime {

ComponentStatus StartOnlineCompatibilityIdentity(
    const RuntimeContext& context,
    const lss::network::OnlineCompatibilityPolicy& policy) {
    const bool allowNullSettings =
        policy.mode == lss::network::CompatibilityIdentityMode::PinnedModAlias;
    if (!context.runtime_module || (!context.startup_settings && !allowNullSettings))
        return { ComponentState::Failed, "vanilla_online_identity_context_missing" };
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartOnlineCompatibilityIdentity, &self) || self != context.runtime_module)
        return { ComponentState::Failed, "vanilla_online_identity_module_mismatch" };
    if (!lss::network::ConfigureOnlineCompatibilityPolicy(policy))
        return { ComponentState::Failed, "vanilla_online_identity_policy_invalid" };
    if (policy.mode == lss::network::CompatibilityIdentityMode::Disabled)
        return { ComponentState::Stopped, "vanilla_online_identity_disabled" };
    if (!lvoi::Install())
        return { ComponentState::Failed, "vanilla_online_identity_install_refused" };
    const char* patchWhy = 0;
    if (!lvoi::PatchSite(&patchWhy))
        return { ComponentState::Failed, patchWhy ? patchWhy : "vanilla_online_identity_patch_refused" };
    const char* recordWhy = 0;
    (void)lvoi::RecordRewrite(&recordWhy);
#if defined(LVOI_ENABLE_IDENTITY_PROBE)
    if (context.diagnostics.developer_probes) {
        const char* probeWhy = 0;
        if (!lvoi::InstallProbe(&probeWhy))
            LVOI_LOG("VANILLA_IDENTITY probe refused=%s (the product identity is unaffected)",
                     probeWhy ? probeWhy : "unresolved");
        else
            LVOI_LOG("VANILLA_IDENTITY probe installed at 0x%08X (read-only, development profile)",
                     lvoi::kProbeSiteVa);
    }
#endif
    return { ComponentState::Ready, "vanilla_online_identity_ready" };
}

ComponentStatus StopOnlineCompatibilityIdentity() {
    lvoi::UninstallProbe();
    lvoi::Uninstall();
    if (lvoi::g_patchInstalled || lvoi::ProbeInstalled())
        return { ComponentState::Failed, "vanilla_online_identity_quiescence_unproven" };
    return { ComponentState::Stopped, "vanilla_online_identity_stopped" };
}

ComponentStatus StartVanillaOnlineIdentity(const RuntimeContext& context) {
    return StartOnlineCompatibilityIdentity(
        context,
        lss::network::DefaultOnlineCompatibilityPolicy(lss::version::kLocalProductId));
}

ComponentStatus StopVanillaOnlineIdentity() {
    return StopOnlineCompatibilityIdentity();
}

} // namespace runtime
} // namespace lss
#elif !defined(LSS_TESTING)
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    (void)module;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LVOI_SELFTEST", flag, sizeof(flag)) > 0) return TRUE;
        lvoi::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        lvoi::Uninstall();
    }
    return TRUE;
}
#endif
