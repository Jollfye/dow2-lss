#include "last_stand_game_build_identity.h"

#include "build_profile.h"
#include "../../game_state/safe_mem.h"

#include <windows.h>

namespace lss::game_state {
namespace {

unsigned long g_base = 0;
bool g_base_expected = false;
bool g_base_found_by_name = false;

} // namespace

unsigned long ModuleBase() { return g_base; }
bool ModuleBaseExpected() { return g_base_expected; }
bool ModuleBaseFoundByName() { return g_base_found_by_name; }
unsigned long RuntimeAddr(unsigned long static_va) {
    return g_base + (static_va - kAnalysedImageBase);
}

LastStandGameBuildIdentity InitializeLastStandGameBuildIdentity() {
    // A fallback main-module address is useful to explain a refusal, but a
    // coincidentally matching base from that fallback is not game identity.
    HMODULE named = GetModuleHandleA(kExpectedModuleName);
    g_base_found_by_name = (named != 0);
    g_base = (unsigned long)(ULONG_PTR)named;
    if (!g_base) g_base = (unsigned long)(ULONG_PTR)GetModuleHandleA(0);
    g_base_expected = g_base_found_by_name && (g_base == kAnalysedImageBase) && (g_base != 0);

    unsigned machine = 0, timedate = 0, soi = 0, magic = 0;
    if (g_base && IsReadableRange(g_base, 0x400)) {
        const unsigned char* p = (const unsigned char*)(ULONG_PTR)g_base;
        if (p[0] == 'M' && p[1] == 'Z') {
            unsigned lfanew = *(const unsigned*)(p + 0x3C);
            if (IsReadableRange(g_base + lfanew, 0x100)) {
                const unsigned char* pe = (const unsigned char*)(ULONG_PTR)(g_base + lfanew);
                if (pe[0] == 'P' && pe[1] == 'E') {
                    machine  = *(const unsigned short*)(pe + 4);
                    timedate = *(const unsigned*)(pe + 8);
                    const unsigned char* opt = pe + 24;
                    magic = *(const unsigned short*)opt;
                    soi   = *(const unsigned*)(opt + 56);
                }
            }
        }
    }
    const bool valid = machine == 0x014Cu && timedate == kExpectedTimeDate &&
                       soi == kExpectedSizeOfImage && g_base_expected;
    const LastStandGameBuildIdentity identity = {
        g_base, g_base_expected, g_base_found_by_name, machine, timedate, soi, magic, valid
    };
    return identity;
}

} // namespace lss::game_state
