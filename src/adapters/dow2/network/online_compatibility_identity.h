// Shared online compatibility identity adapter for Retribution (DOW2 3.19)
// and Final Stand, generalizing compatibility record rewrite
// and executable site patch/restore across variants.
#ifndef LSS_ADAPTERS_DOW2_NETWORK_ONLINE_COMPATIBILITY_IDENTITY_H
#define LSS_ADAPTERS_DOW2_NETWORK_ONLINE_COMPATIBILITY_IDENTITY_H

#include "../../../core/version/product_version.h"

namespace lss::network {

enum class CompatibilityIdentityMode : unsigned {
    Disabled = 0u,
    UnifiedDow2 = 1u,     // LSS: 2-byte fast-path to stock "DOW2" ("3.19")
    PinnedModAlias = 2u,  // LSSFS: 7-byte alias patch to "finalstand" (pinned or descriptor version)
};

struct OnlineCompatibilityPolicy {
    CompatibilityIdentityMode mode;
    const char* sourceModName;      // e.g. "LSS" or "LSSFS"
    const char* targetModName;      // e.g. "DOW2" or "finalstand"
    const char* expectedVersion;    // e.g. "3.19" or dynamically read Final Stand version
    bool useStockDow2LiteralFastPath;
};

OnlineCompatibilityPolicy DefaultOnlineCompatibilityPolicy(
    unsigned productId = lss::version::kLocalProductId,
    const char* expectedVersion = nullptr);
bool ConfigureOnlineCompatibilityPolicy(const OnlineCompatibilityPolicy& policy);
OnlineCompatibilityPolicy ActiveOnlineCompatibilityPolicy();
bool BuildCompatSitePatch(const OnlineCompatibilityPolicy& policy,
                          unsigned targetLiteralVa,
                          unsigned char* outPatch,
                          unsigned outCap,
                          unsigned* patchLenOut,
                          const char** why);
unsigned RunOnlineCompatibilityIdentitySelfTest(char* detail, unsigned cap);
bool IsOnlineCompatibilityIdentityActive();

} // namespace lss::network

namespace lvoi {

// The only inputs the product UI calls. All byte-check/patch state lives in
// online_compatibility_identity.cpp; callers cannot forge a VANILLA state.
void NotifySessionChanged();
void NotifySearchDispatch(unsigned dispatchMode);
void NotifyModeSelection(unsigned globalMode);

} // namespace lvoi

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss {
namespace runtime {
struct RuntimeContext;
struct ComponentStatus;
ComponentStatus StartOnlineCompatibilityIdentity(const RuntimeContext& context,
                                                 const lss::network::OnlineCompatibilityPolicy& policy);
ComponentStatus StopOnlineCompatibilityIdentity();
ComponentStatus StartVanillaOnlineIdentity(const RuntimeContext& context);
ComponentStatus StopVanillaOnlineIdentity();
} // namespace runtime
} // namespace lss
#endif

#endif // LSS_ADAPTERS_DOW2_NETWORK_ONLINE_COMPATIBILITY_IDENTITY_H
