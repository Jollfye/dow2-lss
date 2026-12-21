#include "hook_support.h"
#include "build_profile.h"
#include "jsonbuf.h"
#include "logger.h"
#include "safe_mem.h"
#include "../runtime/game_image/last_stand_game_build_identity.h"

#include <windows.h>

namespace lss::game_state {

namespace {

bool          g_site_installed[SITE_COUNT];
unsigned char g_site_original[SITE_COUNT][32];
volatile LONG g_site_original_len[SITE_COUNT];

int HexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

void RecordSiteOriginal(int site_id, const unsigned char* observed, unsigned len) {
    if (site_id < 0 || site_id >= (int)SITE_COUNT || !observed) return;
    if (len == 0 || len > sizeof(g_site_original[0])) return;
    for (unsigned i = 0; i < len; ++i) g_site_original[site_id][i] = observed[i];
    InterlockedExchange(&g_site_original_len[site_id], (LONG)len);
}

unsigned SiteOriginalBytes(int site_id, unsigned char* out, unsigned cap) {
    if (site_id < 0 || site_id >= (int)SITE_COUNT || !out) return 0;
    const LONG len = InterlockedCompareExchange(&g_site_original_len[site_id], 0, 0);
    if (len <= 0 || (unsigned)len > cap || (unsigned)len > sizeof(g_site_original[0])) return 0;
    for (unsigned i = 0; i < (unsigned)len; ++i) out[i] = g_site_original[site_id][i];
    return (unsigned)len;
}

void FormatHexBytes(const unsigned char* bytes, unsigned n, char* out, unsigned cap) {
    static const char* d = "0123456789abcdef";
    unsigned o = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (i && o + 1 < cap) out[o++] = ' ';
        if (o + 2 < cap) { out[o++] = d[(bytes[i] >> 4) & 0xf]; out[o++] = d[bytes[i] & 0xf]; }
    }
    if (cap) out[o < cap ? o : cap - 1u] = '\0';
}

bool WriteCode(unsigned long va, const unsigned char* bytes, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect((LPVOID)(ULONG_PTR)va, len, PAGE_EXECUTE_READWRITE, &old))
        return false;
    volatile unsigned char* p = (volatile unsigned char*)(ULONG_PTR)va;
    for (unsigned i = 0; i < len; ++i) p[i] = bytes[i];
    DWORD tmp = 0;
    VirtualProtect((LPVOID)(ULONG_PTR)va, len, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), (LPCVOID)(ULONG_PTR)va, len);
    return true;
}

bool FitsRel32(unsigned long from_next, unsigned long target) {
    long long d = (long long)target - (long long)from_next;
    return d >= -2147483647LL && d <= 2147483647LL;
}

unsigned char* StubAlloc(unsigned size) {
    return (unsigned char*)VirtualAlloc(0, size, MEM_COMMIT | MEM_RESERVE,
                                        PAGE_EXECUTE_READWRITE);
}

unsigned char* StubAllocNear(unsigned long anchor, unsigned size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned long gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    if (gran < 0x1000u) gran = 0x1000u;

    const unsigned long kMaxDelta = 0x40000000ul;
    for (unsigned long delta = gran; delta < kMaxDelta; delta += gran) {
        unsigned long cand[2];
        cand[0] = (anchor > delta) ? (anchor - delta) : 0;
        cand[1] = (anchor + delta > anchor) ? (anchor + delta) : 0;
        for (int k = 0; k < 2; ++k) {
            unsigned long c = cand[k];
            if (c < 0x10000ul) continue;
            c -= c % gran;
            if (!FitsRel32(anchor, c)) continue;

            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((LPCVOID)(ULONG_PTR)c, &mbi, sizeof(mbi)) != sizeof(mbi)) continue;
            if (mbi.State != MEM_FREE) continue;

            void* p = VirtualAlloc((LPVOID)(ULONG_PTR)c, size,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (p) return (unsigned char*)p;
        }
    }
    return 0;
}

unsigned long ResolveEntryJumpTarget(unsigned long entry_next_va, unsigned long detour_va,
                                     int* used_bridge_out, const char** reason_out) {
    if (used_bridge_out) *used_bridge_out = 0;
    if (detour_va == 0) {
        if (reason_out) *reason_out = "detour_address_is_null";
        return 0;
    }
    if (FitsRel32(entry_next_va, detour_va)) return detour_va;

    unsigned char* bridge = StubAllocNear(entry_next_va, 16);
    if (!bridge) {
        if (reason_out) *reason_out = "no_executable_memory_within_rel32_of_entry";
        return 0;
    }
    unsigned long bva = (unsigned long)(ULONG_PTR)bridge;
    if (!FitsRel32(bva + 5, detour_va)) {
        if (reason_out) *reason_out = "bridge_cannot_reach_detour";
        return 0;
    }
    EmitRel32(bridge, 0xE9, bva + 5, detour_va);
    FlushInstructionCache(GetCurrentProcess(), bridge, 5);

    if (used_bridge_out) *used_bridge_out = 1;
    if (reason_out) *reason_out = "bridge_emitted";
    return bva;
}

bool VerifyEntryRoute(unsigned long entry_va, unsigned long detour_va,
                      unsigned long bridge_va, char* detail, unsigned cap,
                      unsigned char expect_opcode) {
    const char* msg = nullptr;
    unsigned char b[8];
    if (!ReadBytes(entry_va, b, 5)) {
        msg = "entry_unreadable";
    } else if (b[0] != expect_opcode) {
        msg = "entry_does_not_hold_the_expected_branch";
    } else {
        long rel = (long)(int)((unsigned)b[1] | ((unsigned)b[2] << 8) |
                               ((unsigned)b[3] << 16) | ((unsigned)b[4] << 24));
        unsigned long target = entry_va + 5 + (unsigned long)rel;
        if (target == detour_va) {
            msg = "entry -> detour (direct)";
            if (detail && cap) {
                unsigned n = 0;
                while (msg[n] && n + 1 < cap) { detail[n] = msg[n]; ++n; }
                detail[n] = '\0';
            }
            return true;
        }
        if (bridge_va && target == bridge_va) {
            unsigned char bb[8];
            if (!ReadBytes(bridge_va, bb, 5)) {
                msg = "bridge_unreadable";
            } else if (bb[0] != 0xE9) {
                msg = "bridge_is_not_a_rel32_jmp";
            } else {
                long r2 = (long)(int)((unsigned)bb[1] | ((unsigned)bb[2] << 8) |
                                      ((unsigned)bb[3] << 16) | ((unsigned)bb[4] << 24));
                unsigned long t2 = bridge_va + 5 + (unsigned long)r2;
                if (t2 == detour_va) {
                    msg = "entry -> bridge -> detour";
                    if (detail && cap) {
                        unsigned n = 0;
                        while (msg[n] && n + 1 < cap) { detail[n] = msg[n]; ++n; }
                        detail[n] = '\0';
                    }
                    return true;
                }
                msg = "bridge_does_not_reach_detour";
            }
        } else {
            msg = "entry_jmp_target_is_neither_detour_nor_bridge";
            if (detail && cap) {
                unsigned n = 0;
                const char* head = msg;
                while (head[n] && n + 1 < cap) { detail[n] = head[n]; ++n; }
                const char* tail = " (actual target 0x";
                for (unsigned i = 0; tail[i] && n + 1 < cap; ++i) detail[n++] = tail[i];
                for (int sh = 28; sh >= 0 && n + 1 < cap; sh -= 4) {
                    unsigned d = (unsigned)((target >> sh) & 0xF);
                    detail[n++] = (char)(d < 10 ? ('0' + d) : ('a' + (d - 10)));
                }
                const char* rd = ", expected 0x";
                for (unsigned i = 0; rd[i] && n + 1 < cap; ++i) detail[n++] = rd[i];
                for (int sh = 28; sh >= 0 && n + 1 < cap; sh -= 4) {
                    unsigned d = (unsigned)((detour_va >> sh) & 0xF);
                    detail[n++] = (char)(d < 10 ? ('0' + d) : ('a' + (d - 10)));
                }
                const char* by = ", bytes ";
                for (unsigned i = 0; by[i] && n + 1 < cap; ++i) detail[n++] = by[i];
                static const char* kHex = "0123456789abcdef";
                for (unsigned i = 0; i < 5 && n + 3 < cap; ++i) {
                    detail[n++] = kHex[(b[i] >> 4) & 0xF];
                    detail[n++] = kHex[b[i] & 0xF];
                    if (i + 1 < 5 && n + 1 < cap) detail[n++] = ' ';
                }
                if (n + 2 < cap) detail[n++] = ')';
                detail[n] = '\0';
            }
            return false;
        }
    }
    if (detail && cap) {
        unsigned n = 0;
        while (msg[n] && n + 1 < cap) { detail[n] = msg[n]; ++n; }
        detail[n] = '\0';
    }
    return false;
}

void LogRouteCheck(const char* site, unsigned long entry_va, unsigned long target_va,
                   int used_bridge, bool verified, const char* detail) {
    if (!LoggerTracingEnabled()) return;
    JsonBuf j;
    j.raw("{\"ev\":\"route_check\",");
    j.kvStr("site", site);
    j.kvHex("entry", entry_va);
    j.kvHex("jump_target", target_va);
    j.kvBool("via_bridge", used_bridge != 0);
    j.kvBool("verified", verified);
    j.kvStr("detail", detail ? detail : "");
    j.closeObject();
    LogLine(j.c_str());
}

void EmitRel32Operand(unsigned char* p, unsigned long next_va, unsigned long target) {
    long long d = (long long)target - (long long)next_va;
    unsigned long r = (unsigned long)(int)d;
    p[0] = (unsigned char)(r & 0xff);
    p[1] = (unsigned char)((r >> 8) & 0xff);
    p[2] = (unsigned char)((r >> 16) & 0xff);
    p[3] = (unsigned char)((r >> 24) & 0xff);
}

void EmitRel32(unsigned char* p, unsigned char opcode, unsigned long next_va,
               unsigned long target) {
    p[0] = opcode;
    EmitRel32Operand(p + 1, next_va, target);
}

bool VerifySite(const SiteDesc& s, unsigned char* observed) {
    if (!ReadBytes(RuntimeAddr(s.va), observed, s.steal)) return false;
    unsigned idx = 0;
    int acc = -1;
    for (const char* p = s.expected; *p; ++p) {
        int v = HexVal(*p);
        if (v < 0) continue;
        if (acc < 0) { acc = v; continue; }
        unsigned byte = (unsigned)((acc << 4) | v);
        acc = -1;
        if (idx >= s.steal) return false;
        if (observed[idx] != byte) return false;
        idx++;
    }
    return idx == s.steal;
}

bool SiteIsForbidden(unsigned va, unsigned steal) {
    for (unsigned i = 0; i < 2; ++i) {
        unsigned long f = kForbiddenVa[i];
        unsigned long a = va;
        if (a + steal + kForbiddenSlack > f && f + kForbiddenSlack > a) return true;
    }
    return false;
}

void LogInstallFailure(const SiteDesc& s, const char* reason,
                       const unsigned char* observed) {
    if (!LoggerTracingEnabled()) return;
    char got[3 * 32 + 1];
    if (observed) FormatHexBytes(observed, s.steal, got, sizeof(got));
    else got[0] = '\0';
    JsonBuf j;
    j.raw("{\"ev\":\"hook_install_failed\",");
    j.kvStr("site", s.name);
    j.kvHex("va", RuntimeAddr(s.va));
    j.kvStr("reason", reason);
    j.kvStr("expected", s.expected);
    j.kvStr("observed", got);
    j.closeObject();
    LogLine(j.c_str());
}

void LogInstallRollback(const SiteDesc& s, bool restored) {
    if (!LoggerTracingEnabled()) return;
    JsonBuf j;
    j.raw("{\"ev\":\"hook_install_rollback\",");
    j.kvStr("site", s.name);
    j.kvHex("va", RuntimeAddr(s.va));
    j.kvBool("restored", restored);
    j.closeObject();
    LogLine(j.c_str());
}

bool RestoreSiteBytes(const SiteDesc& s, const unsigned char* original) {
    if (!WriteCode(RuntimeAddr(s.va), original, s.steal)) return false;
    unsigned char now[32];
    if (!ReadBytes(RuntimeAddr(s.va), now, s.steal)) return false;
    for (unsigned i = 0; i < s.steal; ++i) {
        if (now[i] != original[i]) return false;
    }
    return true;
}

void LogInstallOk(const SiteDesc& s, unsigned long stub, unsigned steal) {
    if (!LoggerTracingEnabled()) return;
    JsonBuf j;
    j.raw("{\"ev\":\"hook_install\",");
    j.kvStr("site", s.name);
    j.kvHex("va", RuntimeAddr(s.va));
    j.kvHex("rva", (unsigned long)(s.va - kAnalysedImageBase));
    j.kvStr("expected", s.expected);
    j.kvDec("stolen_bytes", (long long)steal);
    j.kvHex("stub", stub);
    j.kvBool("ok", true);
    j.closeObject();
    LogLine(j.c_str());
}

void MarkSiteInstalled(SiteId id) {
    if (id >= 0 && id < SITE_COUNT) g_site_installed[id] = true;
}

bool SiteInstalled(SiteId id) {
    return (id >= 0 && id < SITE_COUNT) ? g_site_installed[id] : false;
}

void ClearSiteInstalled(SiteId id) {
    if (id >= 0 && id < SITE_COUNT) g_site_installed[id] = false;
}

bool HooksInstall() {
    const LastStandGameBuildIdentity identity = InitializeLastStandGameBuildIdentity();
    if (LoggerTracingEnabled()) {
        JsonBuf id;
        id.raw("{\"ev\":\"identity_check\",");
        id.kvHex("base", identity.base);
        id.kvBool("base_expected", identity.base_expected);
        id.kvBool("found_by_name", identity.found_by_name);
        id.kvHex("machine", identity.machine);
        id.kvHex("timedate", identity.timedate);
        id.kvHex("sizeofimage", identity.size_of_image);
        id.kvHex("optmagic", identity.optional_magic);
        id.kvBool("machine_ok", identity.machine == 0x014Cu);
        id.kvBool("timedate_ok", identity.timedate == kExpectedTimeDate);
        id.kvBool("sizeofimage_ok", identity.size_of_image == kExpectedSizeOfImage);
        id.kvStr("sha256_expected", kExpectedSha256);
        id.kvBool("identity_ok", identity.valid);
        id.closeObject();
        LogLine(id.c_str());
        if (!identity.valid) {
            JsonBuf ab;
            ab.raw("{\"ev\":\"game_state_abort\",");
            ab.kvStr("reason", "image_identity_mismatch");
            ab.kvHex("base", identity.base);
            ab.closeObject();
            LogLine(ab.c_str());
        }
    }
    if (!identity.valid) return false;
    return ValidateHookInstall();
}

} // namespace lss::game_state
