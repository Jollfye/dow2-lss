#ifndef LSS_CORE_VERSION_PRODUCT_VERSION_H
#define LSS_CORE_VERSION_PRODUCT_VERSION_H

namespace lss::version {

inline constexpr unsigned kMajor = 1u;
inline constexpr unsigned kMinor = 0u;
inline constexpr unsigned kPatch = 0u;
inline constexpr char kSemVer[] = "1.0.0";

inline constexpr unsigned kProductLss = 1u;
inline constexpr unsigned kProductLssFs = 2u;
inline constexpr unsigned kProductThirdVariant = 3u;
inline constexpr unsigned kProductProtoV2 = 2u;
inline constexpr unsigned kProductProtoV3 = 3u;

#if defined(LSS_PRODUCT_ID)
inline constexpr unsigned kLocalProductId = static_cast<unsigned>(LSS_PRODUCT_ID);
#elif defined(LSS_FINAL_STAND_RUNTIME) || defined(LSS_LAUNCHER_FINAL_STAND)
inline constexpr unsigned kLocalProductId = kProductLssFs;
#else
inline constexpr unsigned kLocalProductId = kProductLss;
#endif

constexpr const char* ProductNameToken(unsigned productId) {
    switch (productId) {
    case kProductLss: return "LSS";
    case kProductLssFs: return "LSSFS";
#if defined(LSS_PRODUCT_NAME)
    case kProductThirdVariant: return LSS_PRODUCT_NAME;
#else
    case kProductThirdVariant: return "VARIANT3";
#endif
    default: return "UNKNOWN";
    }
}

} // namespace lss::version

#endif // LSS_CORE_VERSION_PRODUCT_VERSION_H
