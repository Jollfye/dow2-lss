#include "companion_profile.h"
#include "hero_identity.h"
#include <windows.h>

namespace lss::ui {
bool SessionCustomHeroTokenValid(const char* token) {
    if (!token || !token[0]) return false;
    for (unsigned i = 0; i < lss::kHeroCount; ++i) {
        if (lstrcmpiA(token, lss::HeroToken(i)) == 0) return true;
    }
    return false;
}
} // namespace lss::ui
