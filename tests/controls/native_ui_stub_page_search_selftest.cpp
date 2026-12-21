#include "native_ui_stub_page_search_selftest.h"
#include <windows.h>

namespace lss::ui {

int RunStubPageSearchSelfTest(char* detail, unsigned cap,
                              char (&searchNote)[320], unsigned& bits) {
    const StubSearchPinsForTest pins = ReadStubSearchPinsForTest();
    const unsigned kSiteVa = pins.siteVa, kResumeVa = pins.resumeVa;
    const unsigned kStubWalkSpan = pins.walkSpan, kStubLowestVa = pins.lowestVa;
    const unsigned kStubPageBytes = pins.pageBytes, kStubLength = pins.stubLength;
    const unsigned kStubOffCallDisp = pins.callDispOffset, kStubOffResume = pins.resumeOffset;
    const unsigned kLegacyBandBase = pins.legacyBandBase, kLegacyBandGranules = pins.legacyBandGranules;
    const unsigned kLogLineBytes = pins.logLineBytes;
    char d[1024];

    // Check predicate and emitters against independent arithmetic; reserve the
    // fixed band and require search beyond it; skip a free but unreachable base;
    // then require a counted refusal when no candidate remains.
    const unsigned searchHandler = pins.handlerVa;
    SYSTEM_INFO searchSi;
    GetSystemInfo(&searchSi);
    const unsigned searchGran = searchSi.dwAllocationGranularity ? searchSi.dwAllocationGranularity
                                                                 : 0x10000u;

    // ---- 110. the walk's bound, the page, and the three fields ----
    {
        if (kStubWalkSpan + 0x10000u + (kStubOffResume + 4u) > 0x7FFFFFFFu) {
            SetDetail(detail, cap, "search: the walk's bound plus one granule of alignment plus the "
                                   "resume field's end does not fit the rel32 window");
            return 110;
        }
        if (kStubWalkSpan < 0x70000000u) {
            SetDetail(detail, cap, "search: the walk's bound is smaller than the proven modules' "
                                   "0x70000000 - a hand-picked window that is too small IS the defect");
            return 111;
        }
        if (kStubPageBytes < kStubLength) {
            SetDetail(detail, cap, "search: the searched page cannot hold the stub");
            return 112;
        }
        bits |= 2048u;
    }

    // ---- 120. THE THREE FIELDS, AND THE EMITTERS THAT MUST AGREE ----
    // A widened walk is only safe if the search certifies EVERY field the install will emit: the
    // fixed band never reached a window edge, a walk that spans the window does.  This check writes
    // the three LINEAR windows out INDEPENDENTLY (64-bit differences of the zero-extended 32-bit
    // values, which is exactly the arithmetic `FitsRel32` uses) and requires the module's answer to
    // name the FIRST field that is out of reach and to agree with `BuildStub`, entry by entry.
    //
    // MEASURED, AND RECORDED HERE BECAUSE IT IS NOT OBVIOUS: for THIS site/resume pair the SITE
    // field is IMPLIED by the resume field on the up side.  `resume` is six bytes above `site` and
    // its rel32 field ENDS 21 bytes higher (offset 22 + 4 against the site's 1 + 4), so walking
    // upward the resume is always the first of the two to refuse: the resume's bound is
    // `kResumeVa + 0x7FFFFFFF - 26` = 0x80479891 against the site field's
    // `kSiteVa + 5 + 0x7FFFFFFF` = 0x804798AA.  The site field is kept in the predicate (it is the
    // patch at the engine site, and it names that field first for the wrapped candidates near the
    // top of the address space), but no mutation is claimed for it, because a mutation that cannot
    // change an answer proves nothing.  The independent field is the RESUME one:
    // `-DLSS_UI_MUTATION_NO_RESUME_FIELD` disagrees HERE.
    {
        const unsigned site = kSiteVa;
        const unsigned resume = kResumeVa;
        const unsigned callEnd = kStubOffCallDisp + 4u;
        const unsigned resumeEnd = kStubOffResume + 4u;
        const unsigned table[11] = {
            site + 0x00010000u,      // an ordinary candidate above the site
            site - 0x00010000u,      // ... and below it
            site + 0x70000000u,      // the proven modules' own span
            site - 0x70000000u,      // ... on the wrapping side: the site field is out of reach here
            site + 0x80000005u,      // the SITE field's exact linear antipode (the resume's is lower,
                                     // so both are out of reach here and the SITE one is named)
            resume - 0x80000000u - resumeEnd,   // the RESUME field's exact linear antipode: the site
                                     // and call fields FIT here and the stub's `jmp` does not - the
                                     // entry the incomplete certification fails on
            searchHandler + 0x00010000u,        // a page at the MODULE's own base
            0x10000000u,             // A fixed-band candidate within rel32 reach.
            0x35740000u,             // A candidate near other module pages.
            0xFFC40000u,             // Modulo-near, but linearly out of rel32 reach.
            resume - 0x80000000u - resumeEnd  // The same edge with the actual handler address.
        };
        unsigned char scratch[64];
        for (unsigned i = 0; i < 11u; ++i) {
            const unsigned b = table[i];
            // At the resume edge the actual handler can itself be out of reach,
            // depending on where the test host or DLL is loaded.  Use a known
            // in-reach handler for the independent resume rejection; the last
            // entry checks the same edge with the actual handler as well.
            const unsigned handler = i == 5u ? resume : searchHandler;
            const long long ds = (long long)b - (long long)(site + 1u + 4u);
            const long long dc = (long long)handler - (long long)(b + callEnd);
            const long long dr = (long long)resume - (long long)(b + resumeEnd);
            const bool siteFits = (ds >= -2147483647LL && ds <= 2147483647LL);
            const bool callFits = (dc >= -2147483647LL && dc <= 2147483647LL);
            const bool resumeFits = (dr >= -2147483647LL && dr <= 2147483647LL);
            const char* want = !siteFits ? "site" : (!callFits ? "call" : (!resumeFits ? "resume" : "-"));
            const char* why = StubFieldReject(b, site, handler, resume);
            const char* whyName = why ? why : "-";
            if (lstrcmpA(whyName, want) != 0) {
                wsprintfA(d, "search: the field the search refuses is not the first field that is "
                             "out of reach at candidate %u (it says %s, the arithmetic says %s)",
                          i, whyName, want);
                SetDetail(detail, cap, d);
                return 120;
            }
            const bool searchSaysReach = (why == 0);
            const bool emitterFits = (BuildStub(scratch, b, handler, resume) == kStubLength);
            if (searchSaysReach != (emitterFits && siteFits)) {
                wsprintfA(d, "search: the search's reach test and the emitters disagree about "
                             "candidate %u: the search certifies a page the site's own E9 (or the "
                             "stub) cannot reach, or refuses one it can", i);
                SetDetail(detail, cap, d);
                return 121;
            }
            if (i == 4u && !(lstrcmpA(whyName, "site") == 0 && !siteFits)) {
                SetDetail(detail, cap, "search: the site field's own antipode is not refused by name "
                                       "as the site field");
                return 122;
            }
            if (i == 5u && !(lstrcmpA(whyName, "resume") == 0 && !emitterFits && siteFits && callFits)) {
                SetDetail(detail, cap, "search: the resume field's own antipode is no longer the case "
                                       "this check exists for: the site and call fields must fit "
                                       "there and the stub must refuse it");
                return 123;
            }
        }
        bits |= 4096u;
    }

    // 130. Reserve the fixed band and require the search to find a page
    // outside it. LSS_UI_MUTATION_FIXED_BAND must fail this check.
    {
        const unsigned bandLo = kLegacyBandBase;
        const unsigned bandHi = kLegacyBandBase + kLegacyBandGranules * searchGran;
        unsigned reserved[64];
        unsigned nres = 0u;
        unsigned freeRegions = 0u;
        for (unsigned addr = bandLo; addr < bandHi; ) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((const void*)addr, &mbi, sizeof(mbi)) != sizeof(mbi)) break;
            const unsigned base = (unsigned)(ULONG_PTR)mbi.BaseAddress;
            const unsigned size = (unsigned)mbi.RegionSize;
            if (size == 0u) break;
            const unsigned next = base + size;
            if (mbi.State == MEM_FREE) {
                ++freeRegions;
                // A free region base may be unaligned. Start at its first
                // allocation-granularity boundary; VirtualAlloc rejects the sliver.
                const unsigned aligned = (base + searchGran - 1u) & ~(searchGran - 1u);
                const unsigned hi = (next < bandHi) ? next : bandHi;
                if (aligned < hi) {
                    void* p = VirtualAlloc((void*)aligned, hi - aligned, MEM_RESERVE, PAGE_NOACCESS);
                    if (p) {
                        if (nres < 64u) reserved[nres++] = (unsigned)(ULONG_PTR)p;
                        else VirtualFree(p, 0, MEM_RELEASE);
                    }
                }
            }
            if (next <= addr) break;
            addr = next;
        }
        if (freeRegions < 1u || nres < 1u || nres >= 64u) {
            for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
            SetDetail(detail, cap, "search: the band the live refusal measured had no free region to "
                                   "block in this process, so the condition this check exists for "
                                   "could not be constructed - nothing was proven");
            return 130;
        }
        // THE CONDITION ITSELF, MEASURED - not assumed: no granule-aligned candidate of the band is
        // in a free region any more.
        unsigned stillFree = 0u;
        for (unsigned c = bandLo; c < bandHi; c += searchGran) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((const void*)c, &mbi, sizeof(mbi)) != sizeof(mbi)) { ++stillFree; continue; }
            if (mbi.State == MEM_FREE) ++stillFree;
        }
        if (stillFree != 0u) {
            for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
            SetDetail(detail, cap, "search: the band the live refusal measured is still allocatable - "
                                   "the counterfactual is not in place, so this check would not "
                                   "catch a fixed-band search");
            return 131;
        }
        // ... and the OLD SHAPE'S OWN FIRST DEMAND is refused, in this process, right now
        void* legacyProbe = VirtualAlloc((void*)bandLo, searchGran, MEM_COMMIT | MEM_RESERVE,
                                         PAGE_EXECUTE_READWRITE);
        if (legacyProbe) {
            VirtualFree(legacyProbe, 0, MEM_RELEASE);
            for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
            SetDetail(detail, cap, "search: the old search's first candidate (0x10000000) still "
                                   "succeeds, so a fixed-band search would pass this check and the "
                                   "counterfactual is worthless");
            return 132;
        }
        // THE SEARCH MUST SUCCEED ANYWAY: outward from the SITE, where the free pages actually are.
        char sdet[512];
        sdet[0] = '\0';
        StubSearchStatsForTest stats = {};
        void* page = AllocateStubPageForTest(kSiteVa, searchHandler, kResumeVa, sdet, sizeof(sdet), &stats);
        const unsigned pageVa = (unsigned)(ULONG_PTR)page;
        const unsigned cands = stats.candidates;
        const unsigned inReach = stats.inReach;
        const unsigned frees = stats.freeSeen;
        const unsigned delta = stats.delta;
        const unsigned side = stats.side;
        if (!page) {
            for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
            SetDetail(detail, cap, "search: the walk found no page while the band the live refusal "
                                   "measured was unavailable - it is not anchored on the site (the "
                                   "walk's counts are in this check's detail line)");
            return 133;
        }
        if (pageVa >= bandLo && pageVa < bandHi) {
            VirtualFree(page, 0, MEM_RELEASE);
            for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
            SetDetail(detail, cap, "search: the walk returned a page from the band that was reserved "
                                   "- the pages it used were not free");
            return 134;
        }
        const bool ours = StubPageOurs(pageVa, kStubPageBytes);
        const bool reach = StubReachOk(pageVa, kSiteVa, searchHandler, kResumeVa);
        const unsigned fromSite = side ? (kSiteVa - delta) : (kSiteVa + delta);
        const bool reproduces = ((fromSite & ~(searchGran - 1u)) == pageVa);
        VirtualFree(page, 0, MEM_RELEASE);
        for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
        if (!ours || !reach) {
            SetDetail(detail, cap, "search: the page found past the blocked band is not a committed "
                                   "execute page in reach of all three rel32 fields");
            return 135;
        }
        if (cands < 1u || inReach < 1u || frees < 1u || !reproduces) {
            SetDetail(detail, cap, "search: the walk's accounting does not show the free, in-reach "
                                   "candidate it returned (delta and side must reproduce the page)");
            return 136;
        }
        wsprintfA(searchNote, "search band=[0x%08X,0x%08X) reserved=%u page=0x%08X delta=%u side=%s "
                             "candidates=%u in_reach=%u free=%u", bandLo, bandHi, nres, pageVa, delta,
                  StubSideName(side), cands, inReach, frees);
        SetDetail(detail, cap, searchNote);
        bits |= 8192u;
    }

    // 140. A free aligned page can still put a rel32 field out of reach.
    // Derive such a base, require the search to count and skip it, and verify
    // the next selected page is certified for the handler call.
    {
        unsigned firstFree = 0u;
        for (unsigned delta = searchGran; delta <= kStubWalkSpan && firstFree == 0u; delta += searchGran) {
            const unsigned ask = (kSiteVa + delta) & ~(searchGran - 1u);
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((const void*)ask, &mbi, sizeof(mbi)) != sizeof(mbi)) continue;
            if (mbi.State != MEM_FREE) continue;
            if ((unsigned char*)mbi.BaseAddress + mbi.RegionSize <
                (unsigned char*)ask + kStubPageBytes) continue;
            firstFree = ask;
        }
        if (firstFree == 0u) {
            SetDetail(detail, cap, "search: this process has no free granule above the site, so the "
                                   "free-but-uncertified case could not be constructed - nothing "
                                   "was proven");
            return 140;
        }
        const unsigned antiHandler = firstFree + kStubOffCallDisp + 4u + 0x80000000u;
        const char* why = StubFieldReject(firstFree, kSiteVa, antiHandler, kResumeVa);
        if (why == 0 || lstrcmpA(why, pins.callField) != 0) {
            wsprintfA(d, "search: the base derived as the call field's own antipode (0x%08X) is not "
                         "refused as the call field (it says %s)", firstFree, why ? why : "-");
            SetDetail(detail, cap, d);
            return 141;
        }
        unsigned char scratch[64];
        if (BuildStub(scratch, firstFree, antiHandler, kResumeVa) != 0u) {
            SetDetail(detail, cap, "search: the emitter accepted a base the search refuses");
            return 142;
        }
        char sdet[512];
        sdet[0] = '\0';
        StubSearchStatsForTest stats = {};
        void* page = AllocateStubPageForTest(kSiteVa, antiHandler, kResumeVa, sdet, sizeof(sdet), &stats);
        const unsigned pageVa = (unsigned)(ULONG_PTR)page;
        const unsigned rejCall = stats.rejectCall;
        if (!page) {
            SetDetail(detail, cap, "search: the walk found no page in a process with free memory - "
                                   "the free base it must refuse stopped it instead of being "
                                   "counted and skipped");
            return 143;
        }
        const bool ours = StubPageOurs(pageVa, kStubPageBytes);
        const bool reach = StubReachOk(pageVa, kSiteVa, antiHandler, kResumeVa);
        VirtualFree(page, 0, MEM_RELEASE);
        if (pageVa == firstFree) {
            SetDetail(detail, cap, "search: the walk returned the free base it must refuse - a page "
                                   "whose stub cannot reach the handler");
            return 144;
        }
        if (!ours || !reach) {
            SetDetail(detail, cap, "search: the page found past the refused base is not certified");
            return 145;
        }
        if (rejCall < 1u) {
            SetDetail(detail, cap, "search: the walk did not count the candidate it refused by field");
            return 146;
        }
        bits |= 16384u;
    }

    // 150. Reserve all free candidates, confirm none remains, and require a
    // refusal with counts. PARTIAL_OK and UNCOUNTED_REFUSAL must fail. Run this
    // last and release the reserved address space before returning.
    {
        static unsigned reserved[512];
        unsigned nres = 0u;
        unsigned nfail = 0u;
        for (unsigned addr = kStubLowestVa; ; ) {
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((const void*)addr, &mbi, sizeof(mbi)) != sizeof(mbi)) break;
            const unsigned base = (unsigned)(ULONG_PTR)mbi.BaseAddress;
            const unsigned size = (unsigned)mbi.RegionSize;
            if (size == 0u) break;
            const unsigned next = base + size;
            if (mbi.State == MEM_FREE) {
                // the same alignment rule as the band loop above: a free region's base is not always
                // granule aligned, and VirtualAlloc refuses such a base with ERROR_INVALID_ADDRESS
                const unsigned aligned = (base + searchGran - 1u) & ~(searchGran - 1u);
                if (aligned < next) {
                    void* p = VirtualAlloc((void*)aligned, next - aligned, MEM_RESERVE, PAGE_NOACCESS);
                    if (p) {
                        if (nres < 512u) reserved[nres++] = (unsigned)(ULONG_PTR)p;
                        else { VirtualFree(p, 0, MEM_RELEASE); ++nfail; }
                    }
                    else ++nfail;
                }
            }
            if (next <= addr) break;
            addr = next;
        }
        // MEASURED, over the SAME candidate set the walk visits: none of them is free any more.
        unsigned stillFree = 0u;
        unsigned visited = 0u;
        unsigned unqueryable = 0u;
        unsigned freeAt0 = 0u, freeAt1 = 0u;
        unsigned badAt0 = 0u;
        for (unsigned delta = searchGran; delta <= kStubWalkSpan; delta += searchGran) {
            for (unsigned side = 0u; side < 2u; ++side) {
                const unsigned want = side ? (kSiteVa - delta) : (kSiteVa + delta);
                const unsigned ask = want & ~(searchGran - 1u);
                if (ask < kStubLowestVa) continue;
                ++visited;
                MEMORY_BASIC_INFORMATION mbi;
                // a candidate `VirtualQuery` cannot describe is not free either - it is one of the
                // addresses above the process's own maximum application address, where the walk's
                // `StubPageFree` answers false and `VirtualAlloc` fails (both measured below)
                if (VirtualQuery((const void*)ask, &mbi, sizeof(mbi)) != sizeof(mbi)) {
                    if (unqueryable == 0u) badAt0 = ask;
                    ++unqueryable;
                    continue;
                }
                if (mbi.State == MEM_FREE) {
                    if (stillFree == 0u) freeAt0 = ask;
                    else if (stillFree == 1u) freeAt1 = ask;
                    ++stillFree;
                }
            }
        }
        void* badProbe = (unqueryable == 0u) ? 0 :
            VirtualAlloc((void*)badAt0, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                         PAGE_EXECUTE_READWRITE);
        const bool badAllocFails = badProbe == 0;
        if (badProbe) VirtualFree(badProbe, 0, MEM_RELEASE);
        if (nfail != 0u || stillFree != 0u || !badAllocFails || visited < 1u) {
            for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
            wsprintfA(d, "search: the no-page condition could not be constructed in this process "
                         "(%u free candidate(s) of %u remain: 0x%08X 0x%08X; unqueryable=%u at "
                         "0x%08X allocatable=%u; %u region(s) unreserved), so nothing was proven",
                      stillFree, visited, freeAt0, freeAt1, unqueryable, badAt0,
                      badAllocFails ? 0u : 1u, nfail);
            SetDetail(detail, cap, d);
            return 150;
        }
        if (unqueryable != 0u) {
            // the walk's own predicate must agree: those addresses are not pages it can take
            if (StubPageFree(badAt0, kStubPageBytes)) {
                for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
                SetDetail(detail, cap, "search: the walk's own availability check calls an address "
                                       "above the process's maximum application address free");
                return 151;
            }
        }
        char sdet[512];
        sdet[0] = '\0';
        StubSearchStatsForTest stats = {};
        void* page = AllocateStubPageForTest(kSiteVa, searchHandler, kResumeVa, sdet, sizeof(sdet), &stats);
        const unsigned pageVa = (unsigned)(ULONG_PTR)page;
        const unsigned cands = stats.candidates;
        const unsigned frees = stats.freeSeen;
        const unsigned occ = stats.occupied;
        const bool ours = page ? StubPageOurs(pageVa, kStubPageBytes) : false;
        if (ours) VirtualFree(page, 0, MEM_RELEASE);
        for (unsigned i = 0; i < nres; ++i) VirtualFree((void*)(ULONG_PTR)reserved[i], 0, MEM_RELEASE);
        if (page) {
            wsprintfA(d, "search: the walk reported a page (0x%08X) while every candidate it reaches "
                         "was unavailable - a partial install cannot look like a success", pageVa);
            SetDetail(detail, cap, d);
            return 153;
        }
        if (cands < 1u || frees != 0u || occ < 1u) {
            SetDetail(detail, cap, "search: the walk's own accounting does not show the occupied "
                                   "candidates it refused (candidates/in_reach/free/occupied)");
            return 154;
        }
        if (StrContains(sdet, "candidates=") != 1 || StrContains(sdet, "occupied=") != 1 ||
            StrContains(sdet, "rejected_by_field=") != 1 || StrContains(sdet, "site:") != 1) {
            SetDetail(detail, cap, "search: the refusal does not carry the walk's counts "
                                   "(candidates=/occupied=/rejected_by_field=) - the two facts the "
                                   "old message could not tell apart");
            return 155;
        }
        if (StrContains(sdet, "no free page in the rel32 window") != 1) {
            SetDetail(detail, cap, "search: the refusal does not name the mechanism (the walk and its "
                                   "window)");
            return 156;
        }
        if (lstrcmpA(pins.stubPageGuard, "stub_page") != 0) {
            SetDetail(detail, cap, "search: the guard the install raises for a failed walk is not "
                                   "named stub_page");
            return 157;
        }
        // ... AND IT FITS THE LOG LINE.  The line the case is read with is
        // `LSS_UI REFUSED guard=stub_page <this detail>`, written through `Log()`'s kLogLineBytes
        // buffer: a refusal whose text were truncated would lose exactly the counts this port exists
        // to print, and the reading would be silently half blind.
        if ((unsigned)lstrlenA(sdet) + 40u >= kLogLineBytes) {
            SetDetail(detail, cap, "search: the refusal text is longer than the log line buffer, so "
                                   "the counts this port prints could be truncated");
            return 158;
        }
        wsprintfA(d, "search no-page refused=%s candidates=%u occupied=%u", sdet, cands, occ);
        SetDetail(detail, cap, d);
        bits |= 32768u;
    }

    return 0;
}

}  // namespace lss::ui

extern "C" __declspec(dllexport) int __cdecl LssUiStubPageSearchSelfTest(char* detail, unsigned cap) {
    char searchNote[320] = {};
    unsigned bits = 0u;
    const int result = lss::ui::RunStubPageSearchSelfTest(detail, cap, searchNote, bits);
    if (result) return result;
    if ((bits & 0xF800u) != 0xF800u) {
        lss::ui::SetDetail(detail, cap, "search: one or more verification stages were not reached");
        return 159;
    }
    lss::ui::SetDetail(detail, cap, searchNote);
    return 0;
}
