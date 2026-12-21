#ifndef LSS_NATIVE_STUB_PAGE_ALLOCATOR_H
#define LSS_NATIVE_STUB_PAGE_ALLOCATOR_H

namespace lss::ui {

// Pinned visibility-hook window and emitted detour layout.
const unsigned kSiteVa = 0x004798A6u;
const unsigned kSiteSteal = 6u;
const unsigned char kSiteBytes[kSiteSteal] = { 0x50, 0x68, 0x48, 0x51, 0x09, 0x01 };
const unsigned kResumeVa = 0x004798ACu;
const unsigned kStubLength = 26u;
const unsigned kStubOffCallDisp = 6u;
const unsigned kStubOffResume = 22u;

// Search bounds, page size, and the diagnostic label used by the interface.
const unsigned kStubWalkSpan = 0x7FFE0000u;
const unsigned kStubLowestVa = 0x00010000u;
const unsigned kStubPageBytes = 0x2000u;
const unsigned kLegacyBandBase = 0x10000000u;
const unsigned kLegacyBandGranules = 4096u;
const char kStubPageGuard[] = "stub_page";

struct StubStats {
    unsigned candidates;
    unsigned inReach;
    unsigned freeSeen;
    unsigned occupied;
    unsigned allocFailed;
    unsigned rejectSite, rejectCall, rejectResume;
    unsigned delta;
    unsigned side;
};

extern StubStats g_stubStats;
extern const char* const kStubFieldSite;
extern const char* const kStubFieldCall;
extern const char* const kStubFieldResume;

bool FitsRel32(unsigned from, unsigned to);
unsigned BuildStubFor(unsigned char* out, unsigned stubVa, unsigned callTarget,
                      const unsigned char* replay, unsigned replayLen, unsigned resumeVa);
unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned callTarget, unsigned resumeVa);
const char* StubFieldReject(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa);
bool StubReachOk(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa);
bool StubPageFree(unsigned va, unsigned size);
bool StubPageOurs(unsigned va, unsigned size);
const char* StubSideName(unsigned side);
void* AllocStubPageFor(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                       char* detail, unsigned cap);

}  // namespace lss::ui
#endif
