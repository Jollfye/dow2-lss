// Native hook management: game image verification, byte-level site checks,
// and fail-closed detour installation.

#ifndef LSS_GAME_STATE_HOOK_SUPPORT_H
#define LSS_GAME_STATE_HOOK_SUPPORT_H

#include "build_profile.h"

namespace lss::game_state {

typedef unsigned int u32;

// Loaded module base of DOW2.exe (0 when unavailable).
unsigned long ModuleBase();
// module_base + (static_va - analysed_image_base)
unsigned long RuntimeAddr(unsigned long static_va);
bool          ModuleBaseExpected();
bool          ModuleBaseFoundByName();

// Verify the game image identity and install the Validate detour.
bool HooksInstall();

// Validate detour state and counters.
bool ValidateHookInstall();
unsigned ValidateCallCount();
unsigned StartGameValidateCount();
unsigned ValidateTruncatedLineCount();
bool ValidateHookEntryPatched();
bool ValidateHookDetourVerified();
bool ValidateHookTrampolineReady();

// Low-level patching and verification primitives.
void RecordSiteOriginal(int site_id, const unsigned char* observed, unsigned len);
unsigned SiteOriginalBytes(int site_id, unsigned char* out, unsigned cap);
void FormatHexBytes(const unsigned char* bytes, unsigned n, char* out, unsigned cap);

bool WriteCode(unsigned long va, const unsigned char* bytes, unsigned len);
bool FitsRel32(unsigned long from_next, unsigned long target);
unsigned char* StubAlloc(unsigned size);
unsigned char* StubAllocNear(unsigned long anchor, unsigned size);
void EmitRel32Operand(unsigned char* p, unsigned long next_va, unsigned long target);
void EmitRel32(unsigned char* p, unsigned char opcode, unsigned long next_va,
               unsigned long target);

bool VerifySite(const SiteDesc& s, unsigned char* observed);
bool SiteIsForbidden(unsigned va, unsigned steal);
unsigned long ResolveEntryJumpTarget(unsigned long entry_next_va, unsigned long detour_va,
                                     int* used_bridge_out, const char** reason_out);
bool VerifyEntryRoute(unsigned long entry_va, unsigned long detour_va,
                      unsigned long bridge_va, char* detail, unsigned cap,
                      unsigned char expect_opcode = 0xE9);

void LogInstallFailure(const SiteDesc& s, const char* reason,
                       const unsigned char* observed);
void LogInstallOk(const SiteDesc& s, unsigned long stub, unsigned steal);
void LogInstallRollback(const SiteDesc& s, bool restored);
void LogRouteCheck(const char* site, unsigned long entry_va, unsigned long target_va,
                   int used_bridge, bool verified, const char* detail);
bool RestoreSiteBytes(const SiteDesc& s, const unsigned char* original);

void MarkSiteInstalled(SiteId id);
void ClearSiteInstalled(SiteId id);
bool SiteInstalled(SiteId id);

} // namespace lss::game_state

#endif // LSS_GAME_STATE_HOOK_SUPPORT_H
