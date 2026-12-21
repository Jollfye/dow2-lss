#ifndef LSS_NATIVE_HOST_PROFILE_IDENTITY_H
#define LSS_NATIVE_HOST_PROFILE_IDENTITY_H

namespace lss { namespace dow2 {

constexpr unsigned kHostCardType7MaxPages = 64u;

struct HostCardType7PageSample {
    unsigned pageIndex;
    unsigned pageKey;
};

struct HostCardType7Diagnostics {
    unsigned group;
    unsigned pageBegin;
    unsigned pageEnd;
    unsigned pageCount;
    unsigned pageKeysRead;
    unsigned matches;
    unsigned sampleCount;
    unsigned samplesOmitted;
    HostCardType7PageSample samples[kHostCardType7MaxPages];
};

// Call on the game's UI thread with the verified main image and a current native
// hero PBG pointer. The caller owns the lifetime of the native selection.
// Outputs are written only after finding one stable matching loading page.
bool ResolveNativeType7HeroId(unsigned verifiedImageBase, unsigned nativePbg,
                              unsigned* hero, unsigned* pageCount,
                              HostCardType7Diagnostics* diagnostics = nullptr,
                              const char** reason = nullptr);

// Borrow the squad blueprint of a current native loading page on the UI thread.
unsigned ReadNativeType7HeroPbg(unsigned verifiedImageBase, unsigned heroId);

// Copy the current loading catalogue in portrait order on its owning UI thread.
bool CopyNativeType7HeroPages(unsigned image, unsigned (&keys)[kHostCardType7MaxPages], unsigned* count);

// Loading data may span several readable regions.
bool LoadingRangeReadable(unsigned address, unsigned length);

} } // namespace lss::dow2

namespace lp {
// Resolve a current native SBP key using the loading screen's unique type-7
// page adapter. The caller remains responsible for ownership and lifetime.
bool ResolveNativeType7HeroId(unsigned key, unsigned* hero, unsigned* pageCount);
}

#endif
