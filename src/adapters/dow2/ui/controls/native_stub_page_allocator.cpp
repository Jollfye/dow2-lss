#include "native_stub_page_allocator.h"
#include <windows.h>
#include <stdio.h>

namespace lss::ui {

// The interface owns diagnostics; this port preserves its release gating.
void Log(const char* fmt, ...);

bool FitsRel32(unsigned from, unsigned to) {
    const long long d = (long long)to - ((long long)from + 4LL);
    return d >= -2147483647LL && d <= 2147483647LL;
}

unsigned BuildStubFor(unsigned char* out, unsigned stubVa, unsigned callTarget,
                      const unsigned char* replay, unsigned replayLen, unsigned resumeVa) {
    if (!out || !stubVa || !callTarget || !resumeVa ||
        stubVa > 0xFFFFFFFFu - kStubLength) return 0u;
    // THE REPLAY SLOT IS SIX BYTES: [kStubOffResume-1-6, kStubOffResume-1).  The visible site fills
    // it with six engine bytes (`push eax; push <format>`); the tick fills it with its one 5-byte
    // `mov eax,imm32` plus a NOP.  A caller asking for any other size is refused rather than padded
    // silently, because padding a replay the engine did not execute is exactly the class of
    // assumption this module refuses everywhere else.
    const unsigned kReplayLen = 6u;
    const unsigned replayAt = kStubOffResume - 1u - kReplayLen;
    if (!replay || replayLen != kReplayLen) return 0u;
    for (unsigned i = 0; i < kStubLength; ++i) out[i] = 0xCC;
    unsigned n = 0;
    out[n++] = 0x9C;                                     // pushfd
    out[n++] = 0x60;                                     // pushad
    out[n++] = 0x8B; out[n++] = 0xCC;                    // mov ecx, esp  (the frame)
    out[n++] = 0x51;                                     // push ecx
    out[n++] = 0xE8;                                     // call <handler>
    const unsigned callDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;   // add esp, 4
    out[n++] = 0x61;                                     // popad
    out[n++] = 0x9D;                                     // popfd
    for (unsigned i = 0; i < kReplayLen; ++i) out[n++] = replay[i];   // THE STOLEN BYTES, VERBATIM
    out[n++] = 0xE9;                                     // jmp <resume>
    const unsigned resumeDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    if (n != kStubLength) return 0u;
    if (replayAt != 15u) return 0u;                      // the layout the offsets below assume
    if (callDispAt != kStubOffCallDisp || resumeDispAt != kStubOffResume) return 0u;
    if (!FitsRel32(stubVa + callDispAt, callTarget)) return 0u;
    if (!FitsRel32(stubVa + resumeDispAt, resumeVa)) return 0u;
    const unsigned c = (unsigned)(int)((long long)callTarget - (long long)(stubVa + callDispAt + 4));
    const unsigned r = (unsigned)(int)((long long)resumeVa - (long long)(stubVa + resumeDispAt + 4));
    for (unsigned i = 0; i < 4u; ++i) {
        out[callDispAt + i] = (unsigned char)((c >> (8u * i)) & 0xFFu);
        out[resumeDispAt + i] = (unsigned char)((r >> (8u * i)) & 0xFFu);
    }
    return kStubLength;
}

unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned callTarget, unsigned resumeVa) {
    return BuildStubFor(out, stubVa, callTarget, kSiteBytes, kSiteSteal, resumeVa);
}

// The fixed-band mutation models an allocation search unrelated to the hook site.
StubStats g_stubStats;

const char* const kStubFieldSite   = "site";
const char* const kStubFieldCall   = "call";
const char* const kStubFieldResume = "resume";

void StubStatsReset() {
    g_stubStats.candidates = 0u; g_stubStats.inReach = 0u; g_stubStats.freeSeen = 0u;
    g_stubStats.occupied = 0u; g_stubStats.allocFailed = 0u;
    g_stubStats.rejectSite = 0u; g_stubStats.rejectCall = 0u; g_stubStats.rejectResume = 0u;
    g_stubStats.delta = 0u; g_stubStats.side = 0u;
}

// WHICH FIELD a candidate fails, as a name for the record - 0 when every field fits.  Every test
// is this module's own `FitsRel32`, applied at the offset the emitter will write the field to.
//
// MEASURED, AND WHY THE SITE FIELD IS STILL HERE.  `FitsRel32` is a LINEAR window test (it
// subtracts the zero-extended 32-bit values in 64 bits, so it does not wrap).  For this site the
// RESUME field is the first of the three to refuse a candidate ABOVE the window - it is the field
// with the highest instruction end, `kResumeVa + 0x7FFFFFFF - (kStubOffResume + 4)` against the
// site field's `kSiteVa + 5 + 0x7FFFFFFF`, i.e. 0x80479891 against 0x804798AA, a 25-byte band the
// self-test drives by name - so `kStubFieldResume` is the independent one and
// `-DLSS_UI_MUTATION_NO_RESUME_FIELD` is the mutation that disagrees with it.  The SITE field is
// kept because it is the write that matters most (the patch AT the engine site), it names that
// field first when it does fail (the wrapped candidates near the top of the address space, where
// the walk's down side lands), and it becomes load-bearing the moment the policy stops being
// linear.
#ifdef LSS_UI_MUTATION_NO_RESUME_FIELD
// AN INCOMPLETE CERTIFICATION, COMPILED BACK IN: the predicate stops at the site and call fields,
// so a page from which the stub's own `jmp kResumeVa` cannot reach is certified - "the stub base
// is reachable" is not the same statement as "every field it must emit is".  The old fixed band
// could never reach that edge; a walk that spans the window can, and the self-test's field check
// is where this build must fail BY NAME.
const char* StubFieldReject(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa) {
    (void)resumeVa;
    if (!FitsRel32(siteVa + 1u, stubVa)) return kStubFieldSite;
    if (!FitsRel32(stubVa + kStubOffCallDisp, handlerVa)) return kStubFieldCall;
    return 0;
}
#else
const char* StubFieldReject(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa) {
    if (!FitsRel32(siteVa + 1u, stubVa)) return kStubFieldSite;
    if (!FitsRel32(stubVa + kStubOffCallDisp, handlerVa)) return kStubFieldCall;
    if (!FitsRel32(stubVa + kStubOffResume, resumeVa)) return kStubFieldResume;
    return 0;
}
#endif
bool StubReachOk(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa) {
    return StubFieldReject(stubVa, siteVa, handlerVa, resumeVa) == 0;
}
void StubCountReject(const char* field) {
    if (field == kStubFieldSite) ++g_stubStats.rejectSite;
    else if (field == kStubFieldCall) ++g_stubStats.rejectCall;
    else ++g_stubStats.rejectResume;
}

// MEM_FREE for the WHOLE span, the way the race lookup adapter's `StubPageFree` asks before allocating.
bool StubPageFree(unsigned va, unsigned size) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_FREE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

// ... and the page we actually GOT, the way the race lookup adapter's `JudgeStubBase` judges it: committed,
// PAGE_EXECUTE_READWRITE, and the whole stub inside one region.
bool StubPageOurs(unsigned va, unsigned size) {
    if (va == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & 0xFFu) != PAGE_EXECUTE_READWRITE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

const char* StubSideName(unsigned side) { return side ? "below" : "above"; }

#ifdef LSS_UI_MUTATION_FIXED_BAND
// This mutation uses a fixed address band to exercise the search refusal.
void* AllocStubPageFixedBandFor(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                                char* detail, unsigned cap) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    unsigned base = (siteVa > 0x20000000u) ? (siteVa - 0x1F000000u) : kLegacyBandBase;
    base &= ~(gran - 1u);
    for (unsigned i = 0; i < kLegacyBandGranules; ++i) {
        const unsigned cand = base + i * gran;
        ++g_stubStats.candidates;
        const char* bad = StubFieldReject(cand, siteVa, handlerVa, resumeVa);
        if (bad) { StubCountReject(bad); continue; }
        ++g_stubStats.inReach;
        if (!StubPageFree(cand, kStubPageBytes)) { ++g_stubStats.occupied; continue; }
        ++g_stubStats.freeSeen;
        void* p = VirtualAlloc((void*)cand, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                               PAGE_EXECUTE_READWRITE);
        if (!p) { ++g_stubStats.allocFailed; continue; }
        const unsigned got = (unsigned)(ULONG_PTR)p;
        g_stubStats.delta = (got > siteVa) ? (got - siteVa) : (siteVa - got);
        g_stubStats.side = (got > siteVa) ? 0u : 1u;
        return p;
    }
    if (detail && cap) {
        _snprintf(detail, cap - 1u, "no page in rel32 reach");
        detail[cap - 1u] = '\0';
    }
    return 0;
}
#endif

// THE SEARCH: outward from the SITE in BOTH directions, `VirtualQuery` first, every candidate
// certified against all three rel32 fields, and a recount of WHY the walk failed when it does.
// It takes its anchors as parameters so the self-test can drive the SAME function on this
// process's own addresses (the seam shape companion loadout display uses for the same reason).
void* AllocStubPageFor(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                       char* detail, unsigned cap) {
    if (detail && cap) detail[0] = '\0';
    StubStatsReset();
#ifdef LSS_UI_MUTATION_FIXED_BAND
    return AllocStubPageFixedBandFor(siteVa, handlerVa, resumeVa, detail, cap);
#else
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity;
    if (gran == 0u || (gran & (gran - 1u)) != 0u) gran = 0x10000u;
    for (unsigned delta = gran; delta <= kStubWalkSpan; delta += gran) {
        for (unsigned side = 0u; side < 2u; ++side) {
            // the DOWN side wraps through 0 and comes back at the top of the address space; that is
            // not an accident, it is the arithmetic the emitted rel32 field uses, and it is exactly
            // where sibling adapters found their pages in the live process.
            const unsigned want = side ? (siteVa - delta) : (siteVa + delta);
            const unsigned ask = want & ~(gran - 1u);
            if (ask < kStubLowestVa) continue;
            ++g_stubStats.candidates;
            const char* bad = StubFieldReject(ask, siteVa, handlerVa, resumeVa);
            if (bad) { StubCountReject(bad); continue; }
            ++g_stubStats.inReach;
            if (!StubPageFree(ask, kStubPageBytes)) { ++g_stubStats.occupied; continue; }
            ++g_stubStats.freeSeen;
            void* p = VirtualAlloc((void*)ask, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
            if (!p) { ++g_stubStats.allocFailed; continue; }
            const unsigned got = (unsigned)(ULONG_PTR)p;
            // The page must BE the page that was certified: the address that was asked for, ours,
            // and in reach of all three fields.  A per-candidate rejection is NOT an install
            // refusal - the walk continues, exactly as the race lookup adapter's `CANDIDATE_REJECT` does.
            if (got != ask || !StubPageOurs(got, kStubPageBytes) ||
                !StubReachOk(got, siteVa, handlerVa, resumeVa)) {
                Log("LSS_UI CANDIDATE_REJECT want=0x%08X got=0x%08X (released again and the walk "
                    "CONTINUES: a per-candidate rejection is not an install refusal)", ask, got);
                VirtualFree(p, 0, MEM_RELEASE);
                continue;
            }
            g_stubStats.delta = delta;
            g_stubStats.side = side;
            return p;
        }
    }
    // NO PAGE.  The refusal names the MECHANISM and carries the counts, so the next case can tell
    // "the address space had nothing free in reach" from "nothing was in reach at all" - the two
    // facts the old message ("no page in rel32 reach") could not tell apart.
#if defined(LSS_UI_MUTATION_UNCOUNTED_REFUSAL)
    // This mutation omits search counters to exercise diagnostic refusal.
    if (detail && cap) { _snprintf(detail, cap - 1u, "no page in rel32 reach"); detail[cap - 1u] = '\0'; }
    return 0;
#else
    if (detail && cap) {
        _snprintf(detail, cap - 1u,
                  "no free page in the rel32 window (walk: site=0x%08X span=0x%08X both directions, "
                  "candidates=%u in_reach=%u free=%u occupied=%u alloc_failed=%u "
                  "rejected_by_field=site:%u call:%u resume:%u)",
                  siteVa, kStubWalkSpan, g_stubStats.candidates, g_stubStats.inReach,
                  g_stubStats.freeSeen, g_stubStats.occupied, g_stubStats.allocFailed,
                  g_stubStats.rejectSite, g_stubStats.rejectCall, g_stubStats.rejectResume);
        detail[cap - 1u] = '\0';
    }
#ifdef LSS_UI_MUTATION_PARTIAL_OK
    // This mutation returns the site as if it were an allocated stub page.
    return (void*)(ULONG_PTR)siteVa;
#else
    return 0;
#endif
#endif
#endif
}

}  // namespace lss::ui
