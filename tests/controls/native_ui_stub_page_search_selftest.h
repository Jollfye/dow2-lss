#ifndef LSS_NATIVE_UI_STUB_PAGE_SEARCH_SELFTEST_H
#define LSS_NATIVE_UI_STUB_PAGE_SEARCH_SELFTEST_H

namespace lss::ui {

// Values copied from the real interface for this synchronous self-test.
struct StubSearchPinsForTest {
    unsigned siteVa, resumeVa, handlerVa;
    unsigned walkSpan, lowestVa, pageBytes, stubLength;
    unsigned callDispOffset, resumeOffset, legacyBandBase, legacyBandGranules;
    unsigned logLineBytes;
    char callField[16];
    char stubPageGuard[32];
};

struct StubSearchStatsForTest {
    unsigned candidates, inReach, freeSeen, occupied, rejectCall, delta, side;
};

StubSearchPinsForTest ReadStubSearchPinsForTest();
void* AllocateStubPageForTest(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                              char* detail, unsigned cap, StubSearchStatsForTest* stats);
const char* StubFieldReject(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa);
unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned callTarget, unsigned resumeVa);
bool StubReachOk(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa);
bool StubPageFree(unsigned va, unsigned size);
bool StubPageOurs(unsigned va, unsigned size);
const char* StubSideName(unsigned side);
void SetDetail(char* detail, unsigned cap, const char* text);
bool StrContains(const char* s, const char* needle);

int RunStubPageSearchSelfTest(char* detail, unsigned cap,
                              char (&searchNote)[320], unsigned& bits);

}  // namespace lss::ui
#endif
