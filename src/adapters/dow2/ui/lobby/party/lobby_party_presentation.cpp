// Last Stand lobby party presentation.
//
// The engine builds a vector of 0xB8-byte row objects and publishes it to the
// party panel. This adapter updates eligible existing companion rows in place;
// it does not fabricate, append or take ownership of engine rows. String changes
// use the engine's own assignment routines so the row destructor retains valid
// ownership of its buffers. Native host presentation remains the host's own.
//
// The seven-byte window at 0x004900DC is after the producer at 0x004900D7 and
// before the publisher at 0x004900E3. The replayed lea eax,[ebp-0x18] names the
// frame-local vector, whose lifetime ends in the destructor at 0x004900F0. The
// byte window and the producer/publisher/destructor relationships are verified
// before patching; the relevant call sites are rechecked during updates.
//
// The row name at +0x00 is assigned by FUN_00419E80 (ESI = wide source,
// [esp+4] = destination, ret 4); portrait +0x14 uses FUN_00410078 (ECX = narrow
// source, [esp+4] = destination, ret 4). The +0x0C Localizer object is not
// rewritten. The optional legacy kind-byte path writes +0x30/+0x31 only for
// rows it owns and only when explicitly enabled.
//
// Validate the game image, hook bytes, descriptor bounds, row kinds, writable
// destinations and participant consistency before any update. An absent census
// is distinct from an inconsistent one. Reentry and out-of-range rows refuse;
// plan the complete update first so any refusal leaves every row untouched.
// A neutral placeholder is not a concrete hero identity and may be shared;
// conflicting concrete portrait identities are refused.

#include <windows.h>
#include <stddef.h>
#include <stdio.h>
#include <wincrypt.h>
#include "../../../../../core/session/session_state.h"
#include "../../../../../core/model/heroes/hero_identity.h"
#include "../../../../../core/model/heroes/hero_rank_art.h"
#include "../../../../../core/model/rules/session_rules.h"
#include "../../../../../bootstrap/verification/supported_game.h"
#include "lobby_party_resources.h"
#include "host_lobby_profile_presentation.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../controls/native_last_stand_lobby.h"
#include "../../../runtime/game_image/component_contract.h"
#include "../../../runtime/game_image/verified_game_image.h"
#include "../../../runtime/services/diagnostics_sink.h"
#endif

// The x86 target uses platform CryptoAPI provider and algorithm constants
// that are not named by the configured Windows SDK target.
#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif
#ifndef PROV_RSA_AES
#define PROV_RSA_AES 24u
#endif

namespace vp {

// ===========================================================================
// 1. the pinned build, the site, and every constant the checks depend on
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachineI386   = 0x014Cu;

// Pin the supported DOW2.exe identity before applying native hooks.
const char* const kExeSha256 = LSS_SUPPORTED_GAME_SHA256;
const unsigned kSha256HexLen = 64u;

// --- THE PATCH WINDOW: SEVEN bytes at 0x004900DC, the publisher wrapper ----
//
//   0x004900DC  8D 45 E8        lea eax,[ebp-0x18]      ; the row DESCRIPTOR's address
//   0x004900DF  50              push eax                ; ... as the publisher's arg2
//   0x004900E0  FF 75 08        push dword ptr [ebp+8]  ; ... and the panel as its arg1
//   0x004900E3  E8 21 FE FF FF  call 0x0048FF09         ; THE PUBLISHER (the continuation)
//
// The descriptor this module writes into is therefore the WRAPPER'S OWN FRAME-LOCAL
// VECTOR at [ebp-0x18], and that is provable from the instructions alone - the module
// decodes and re-checks all four hands the same address passes through at install time
// (see kDescriptorProof... below and Install()):
//
//   0x004900C2  89 45 E8 (+EC, +F0)   the vector is ZEROED: {begin,end,cap} = {0,0,0}
//   0x004900D0  8D 45 E8   lea eax,[ebp-0x18]   -> the PRODUCER (the dispatcher)
//   0x004900D7  E8 27 00 00 00  call 0x00490103   ... which runs the two fillers, which
//                                                 run the renderer, which APPENDS the rows
//   0x004900DC  8D 45 E8   lea eax,[ebp-0x18]   <- THIS MODULE'S WINDOW: the same object
//                                                 goes to the PUBLISHER, one instruction later
//   0x004900E3  E8 21 FE FF FF  call 0x0048FF09   the publisher READS the rows
//   0x004900EC  8D 45 E8   lea eax,[ebp-0x18]
//   0x004900F0  E8 67 04 00 00  call 0x0049055C   the vector's destructor FREES the rows
//
// So a hook in this window runs AFTER the rows exist (the producer call is the previous
// instruction but three) and BEFORE the publisher reads them (the very next instruction),
// once per panel update - all three call sites of 0x004900B3 go through it. The address
// is derived arithmetically as `EBP - kWrapDescDisp`, which is what the replayed `lea`
// itself says, and `kSiteBytes` below is the only place that displacement is spelled.
const unsigned kSiteVa    = 0x004900DCu;   // lea eax,[ebp-0x18]
const unsigned kSiteSteal = 7u;
const unsigned char kSiteBytes[kSiteSteal] = { 0x8D, 0x45, 0xE8, 0x50, 0xFF, 0x75, 0x08 };
const unsigned kResumeVa  = 0x004900E3u;   // the publisher call - the engine's own next instruction
const unsigned char kResumeBytes[5] = { 0xE8, 0x21, 0xFE, 0xFF, 0xFF };

// The wrapper 0x004900B3, the publisher it hands the rows to, and the producer it ran
// just before this window: the three addresses the derivation hangs on.
const unsigned kWrapVa            = 0x004900B3u;
const unsigned kPublisherVa       = 0x0048FF09u;
const unsigned kDispatcherVa      = 0x00490103u;
const unsigned kWrapDtorVa        = 0x0049055Cu;
const unsigned kWrapZeroVa        = 0x004900C2u;   // mov [ebp-0x18],eax (then -0x14, -0x10)
const unsigned char kWrapZeroBytes[6] = { 0x89, 0x45, 0xE8, 0x89, 0x45, 0xEC };
const unsigned kWrapLeaDispatcherVa = 0x004900D0u; // lea eax,[ebp-0x18] -> the dispatcher
const unsigned char kWrapLeaBytes[3] = { 0x8D, 0x45, 0xE8 };
const unsigned kWrapDispatcherCallVa = 0x004900D7u;
const unsigned kWrapLeaDtorVa       = 0x004900ECu; // lea eax,[ebp-0x18] -> the destructor
const unsigned kWrapDtorCallVa      = 0x004900F0u;

// THE DESCRIPTOR'S LOCATION AT THIS SITE, from the instruction's own bytes:
// `8D 45 E8` is `lea eax,[ebp+disp8]` - modrm 0x45 is mod=01 reg=EAX rm=EBP, so the base
// is EBP and the displacement is the signed byte 0xE8 = -24. Nothing here is assumed:
// kSiteBytes carries the displacement, and Install() decodes it back and refuses if the
// modrm/register/displacement ever disagree with these two constants.
const unsigned kWrapDescDisp      = 0x18u;   // the descriptor = EBP - 0x18
const unsigned char kWrapDescDispByte = 0xE8u;  // ... and the disp8 the instruction carries
const unsigned char kWrapLeaModRm = 0x45u;   // mod=01, reg=EAX, rm=EBP: `[ebp+disp8]`
const unsigned kWrapArg1Disp     = 0x08u;   // the second push reads [ebp+8] (the panel)
const unsigned kFrameArg1Offset  = 0x08u;   // ... the same offset, named for the synthetic frame
const unsigned char kWrapPushArg1Bytes[3] = { 0xFF, 0x75, 0x08 };

// Classify the game-state-owned tail as original or game-state-patched. This
// module's own patch window must remain disjoint.
const unsigned kGameStateTailVa    = 0x0048FD18u;
const unsigned kGameStateTailSteal = 5u;
const unsigned char kGameStateTailBytes[5] = { 0x8B, 0x4D, 0xF4, 0x5F, 0x5E };

// The renderer whose appends feed the descriptor, kept as pinned FACTS: the entry bytes,
// the two append sites and the appender. They are what makes "the rows already exist"
// checkable from the image, and they are the two windows the game-state telemetry's own tail probe
// brackets. The ENTRY is one of the game-state telemetry's own windows (see kGameStateWindows below), so it is
// CLASSIFIED rather than pinned; the two APPEND sites are not game-state telemetry sites and keep their pins.
const unsigned kRendererEntryVa  = 0x0048F78Du;
const unsigned char kRendererEntryBytes[5] = { 0xB8, 0x79, 0x7D, 0xF0, 0x00 };
const unsigned kAppendDataRowVa  = 0x0048FC9Fu;
const unsigned kAppendPadRowVa   = 0x0048FD00u;
const unsigned kAppenderVa       = 0x00490592u;

// ---------------------------------------------------------------------------
// THE GAME-STATE-OWNED WINDOWS, AS A TABLE.
//
// GameState-owned windows can contain original engine bytes or an game-state telemetry
// jump. Classify both valid states instead of requiring original bytes.
//
// The renderer entry and tail are game-state-owned. Other pinned windows
// must remain disjoint from game-state telemetry hooks.
//
// The two legitimate states are the ones the process can actually be in:
//   * ORIGINAL - the engine's own bytes are still at the window: the game-state telemetry is absent, refused
//     or failed closed. Allowed, and logged as such; nothing here needs it present.
//   * DETACHED - a 5-byte `E9 rel32` whose target is a COMMITTED, READABLE and EXECUTABLE page
//     (the game-state telemetry's own stub). Allowed, and logged with the target.
// Everything else - a different patch, a short or garbage jump, a target that is not a
// committed/readable/executable page - is FOREIGN and refuses under `site_signature`, naming the
// window, the bytes it read and the bytes it wanted.
const unsigned kGameStateWindowSteal  = 5u;   // `E9 rel32`: the game-state telemetry's own patch, in bytes
const unsigned kGameStateWindowMaxLen = 5u;   // the widest game-state-owned window this module pins
struct GameStateWindow {
    unsigned va;
    const unsigned char* original;   // the engine's own bytes: the ABSENT state, not the required one
    unsigned len;
};
const GameStateWindow kGameStateWindows[] = {
    // GameState-owned renderer entry, five bytes.
    { kRendererEntryVa, kRendererEntryBytes, sizeof(kRendererEntryBytes) },
    // GameState-owned renderer tail, five bytes.
    { kGameStateTailVa, kGameStateTailBytes, kGameStateTailSteal },
};
const unsigned kGameStateWindowCount = sizeof(kGameStateWindows) / sizeof(kGameStateWindows[0]);

// --- the row DTO --------------------------------------
const unsigned kRowStride     = 0xB8u;
const unsigned kRowNameOff    = 0x00u;   // basic_string<wchar_t> {begin,end,cap}
const unsigned kRowLocOff     = 0x0Cu;   // Localizer::LocString {vptr, imp}  (NOT written)
const unsigned kRowImageOff   = 0x14u;   // basic_string<char>     {begin,end,cap}
const unsigned kRowLevelOff   = 0x20u;   // basic_string<wchar_t> ("Level N")  (NOT written)
const unsigned kRowWord2COff  = 0x2Cu;   // int (NOT written)
// The DATA row contains level gem and badge paths assigned by the native
// narrow-string writer.
const unsigned kRowGemOff     = 0x88u;   // basic_string<char> (the level gem)
const unsigned kRowBadgeOff   = 0x94u;   // basic_string<char> (the level badge)
// DTO +0xA0 is eliteLevel from payload +0x14; the hero index is at +0xB0.
const unsigned kRowWordA0Off  = 0xA0u;   // int (eliteLevel)
// THE SEVEN WARGEAR CELLS: `+0x34 + k*0x0C` (k = 0..6), each a narrow `img://`-prefixed
// image path built from one u16 item id of the member's hero payload (the cell loop
// 0x0048F9C6-0x0048FA28; an id that resolves to no object leaves its cell EMPTY, so a
// captured cell may legitimately be absent).
const unsigned kRowWargearBase = 0x34u;
const unsigned kRowWargearStride = 0x0Cu;
const unsigned kWargearCells   = 7u;
// The READABLE span of one row's identity, in one check: from the level text at +0x00
// of this span through the last byte of the elite-level int. `ReadOnlySpan`/`WritableSpan`
// are used only to PROVE that span before a single field of it is read or written - the
// module never reads or writes the LocString at +0x0C and never writes a data row.
const unsigned kRowIdentSpanOff  = kRowLevelOff;
const unsigned kRowIdentSpanSize = (kRowWordA0Off + 4u) - kRowLevelOff;
// Text bounds for the captured identity. BOTH are the module's own ceilings and a longer
// value is REFUSED rather than truncated (the field is then simply not captured).
const unsigned kMaxIdentChars     = 128u;   // the gem/badge/cell `img://` paths
const unsigned kMaxLevelTextUnits = 64u;    // "Level N", engine-formatted
const unsigned kRowByte30Off  = 0x30u;   // the uid-lookup bool (written ONLY by `kindbytes`)
const unsigned kRowByte31Off  = 0x31u;   // the row KIND (written ONLY by `kindbytes`)
// The native empty-row setter supplies these values.
const unsigned kEmptyRowByte30 = 0u;
const unsigned kEmptyRowByte31 = 1u;
const unsigned kDataRowByte31  = 0u;
// A DATA row uses +0x30 for the UID-lookup result and +0x31 for row kind.
// The optional kindbytes path changes this pair only on owned rows.
const unsigned kDataRowByte30  = 1u;

// --- the descriptor: an STLPort {begin, end, cap} vector --------------------
const unsigned kDescBeginOff  = 0x00u;
const unsigned kDescEndOff    = 0x04u;
const unsigned kDescCapOff    = 0x08u;
const unsigned kDescWordsSize = 12u;

// --- string objects and the bounds this module enforces on them ------------
const unsigned kStrWordsSize   = 12u;    // {begin, end, cap}
const unsigned kMaxNameUnits   = 64u;    // a participant name, bounded
const unsigned kMaxPortraitChars = 128u; // the engine's own portrait path, bounded

// --- the engine's own writers, and their entry bytes -----------------------
const unsigned kWideAssignVa   = 0x00419E80u;   // ESI = src, [esp+4] = dest, ret 4
const unsigned char kWideAssignBytes[6] = { 0x56, 0xFF, 0x15, 0x74, 0x7F, 0xF8 };
const unsigned kNarrowAssignVa = 0x00410078u;   // ECX = src, [esp+4] = dest, ret 4
const unsigned char kNarrowAssignBytes[6] = { 0x8B, 0xC1, 0x56, 0x8D, 0x70, 0x01 };
// The same wide string's copy-assign (ECX = dest, EAX = src, plain `ret`), kept as a
// pinned FACT because it is the engine's own write to the row's +0x00 at 0x0048F842.
// This module does not call it: FUN_00419E80 is the writer this project has already
// proved live with this very source object.
const unsigned kWideCopyAssignVa = 0x00410098u;
const unsigned char kWideCopyAssignBytes[6] = { 0x56, 0x8B, 0xF1, 0x3B, 0xC6, 0x74 };
const unsigned kEngineNameAssignVa = 0x0048F842u;  // call 0x00410098, engine's own +0x00
// The publisher reads +0x00/+0x20 as wide strings and portrait, badge and
// wargear fields as narrow strings.
const unsigned kPublisherRow0x00Va   = 0x0048FF63u;
const unsigned char kPublisherNameBytes[6] = { 0xFF, 0x36, 0xE8, 0x28, 0x7A, 0x1F };
const unsigned kPublisherRowLocVa    = 0x0048FF6Eu;   // lea ecx,[esi+0xC] / call [0xF874C8]
const unsigned char kPublisherLocBytes[8] = { 0x8D, 0x4E, 0x0C, 0xFF, 0x15, 0xC8, 0x74, 0xF8 };
const unsigned kPublisherRowImageVa  = 0x0048FF8Bu;   // mov eax,[esi+0x14] / the empty test
const unsigned char kPublisherImageBytes[6] = { 0x8B, 0x46, 0x14, 0x3B, 0x46, 0x18 };
// Pin the Localizer import slots used by the row object.
const unsigned kLocCStrSlotVa  = 0x00F874C8u;   // ?c_str@LocString@@QBEPB_WXZ
const unsigned kLocAssignSlotVa = 0x00F874C0u;  // ??4LocString@@QAEAAV0@ABV0@@Z
const unsigned kLocGetStringSlotVa = 0x00F874CCu; // ?GetString@Localizer@@SG?AVLocString@@H@Z

// The refused LocString routine, pinned so a reviewer can re-read it:
//   Localizer.dll image base 0x10000000
//   ??4LocString@@QAEAAV0@ABV0@@Z        0x10006000   AddRef(src.imp) ; Release(old.imp)
//   ?GetString@Localizer@@SG?AVLocString@@H@Z  0x10001A80  SEH prologue, sub esp,0x40C,
//                                                        the return buffer as the hidden
//                                                        first stack argument
// The first is safe in isolation and is NOT the problem; the second is the one this
// module refuses to call, and the reason is in the header (section 3, +0x0C).
const unsigned kLocStringDllBaseVa = 0x10000000u;
const unsigned kLocAssignExportVa  = 0x10006000u;
const unsigned kLocGetStringExportVa = 0x10001A80u;

// GameInfo is at manager +0x118; its slot base/count are +0x810/+0x814.
// The census may be absent during lobby construction but must be consistent
// and readable when present.
const unsigned kGiRootGlobalVa = 0x01335A78u;
const unsigned kGiRootOffset   = 0x118u;
const unsigned kGiSlotsPtr     = 0x810u;
const unsigned kGiSlotCount    = 0x814u;

// Read the persistent session count at MatchInternal +0x1E0; MatchInternal
// is embedded at network manager +0x1908. This route does not write state.
const unsigned kSessionGlobalVa         = 0x01335030u;
const unsigned kSessionMatchInternalOff = 0x1908u;
const unsigned kSessionTableBaseOffset  = 0x1D8u;
const unsigned kSessionTableCountOffset = 0x1E0u;   // ... == kSessionTableBaseOffset + 8
const unsigned kShapeSessionCount       = 0u;       // the count a LOCAL session reads
const unsigned kSlotStride     = 0xA8u;
const unsigned kSlotType       = 0x00u;
const unsigned kSlotWideName   = 0x04u;
const unsigned kSlotRaceName   = 0x10u;
const unsigned kSlotUidLo      = 0x60u;         // pinned layout FACTS: the fill path does not
const unsigned kSlotUidHi      = 0x64u;         // read a slot's uid any more (see row mapping guard)
const unsigned kNoUid          = 0xFFFFFFFFu;   // the engine's no-player uid word
const unsigned kSlotCountMax   = 8u;            // the engine's own slot-table capacity
// The engine's own HUMAN player types, pinned as FACTS about the slot layout
// (`Misc_IsHumanPlayer` 0x00440400 is exactly "playerType in {0,3}"). The fill path no longer
// reads a slot's type either: it does not need the slot table at all - see row mapping guard.
const unsigned kTypeHumanLocal  = 0u;
const unsigned kTypeHumanRemote = 3u;

// --- THE TRACKED VISIBLE-PARTY TABLE: the companions' display names AND portraits -----
//
// Map eligible empty presentation rows to companion entries in vector order.
// Keep engine DATA rows unchanged and do not use the not-yet-built match slot
// table as the source of lobby presentation identity.
//
// The engine writer copies module-owned wide literals into its destination
// string object. The host DATA row is read and never written.
const wchar_t kCompanionName0[] = L"AI Companion 1";
const wchar_t kCompanionName1[] = L"AI Companion 2";
const char    kCompanionAscii0[] = "AI Companion 1";
const char    kCompanionAscii1[] = "AI Companion 2";
//
// --- THE COMPANIONS' OWN PORTRAITS: the neutral AI_RANDOM avatar, from real archive art ---
//
// DTO +0x14 is the movie heroFileName; native placeholder rows leave it empty.
//
// Concrete companion identities must have distinct portraits. The two
// neutral random-hero rows may share the engine's neutral art.
//
// Both neutral companion rows use the engine's random-hero art.
//
// RANDOM lobby presentation uses a neutral portrait until match identity is
// resolved. A concrete configured portrait belongs to CUSTOM presentation.
//
// Use the native neutral random-hero portrait without claiming a race or hero.
//
// Portraits use a texture-root-relative path without img://DATA: or .dds.
// Badge and gear fields use their own native path forms.
//
// THIS IS A PRESENTATION CHOICE, NOT GAME STATE, and it changes nothing else: no `GameInfo`
// write, no slot, no race, no census, no participant field, and no in-match hero. What the
// table carries is now: entry k's portrait is row k's own value, and two entries may share
// ONE - and only one - value: this neutral member (see `CompanionTableCheck` and the scoped
// distinctness guard below).
constexpr const char* kNeutralPortraitAsset = lss::lobby::kNeutralHeroPortraitPath;
const char* const kCompanionPortrait0 = kNeutralPortraitAsset;
const char* const kCompanionPortrait1 = kNeutralPortraitAsset;
struct CompanionName {
    const wchar_t* text;
    unsigned units;
    const char* ascii;
    const char* portrait;      // this row's OWN `+0x14` art, a real archive member
};
// THE TABLE IS MUTABLE ON PURPOSE, and the reason is the self-test: the one way to prove the
// `portrait_table_duplicate` refusal is real is to PUT a duplicated portrait into the table and
// watch the fill refuse by name (`FillSelfTest` case 24b restores the entry immediately). A
// `const` table would be placed in a read-only section and that proof could only be written by
// casting the constness away - which is exactly the kind of thing this module refuses to do
// elsewhere. Nothing on the production path ever writes a table entry: it is read in exactly two
// places (`RowIdentity` and `CompanionTableCheck`).
CompanionName kCompanionTable[2] = {
    { kCompanionName0, (unsigned)(sizeof(kCompanionName0) / sizeof(wchar_t)) - 1u, kCompanionAscii0,
      kCompanionPortrait0 },
    { kCompanionName1, (unsigned)(sizeof(kCompanionName1) / sizeof(wchar_t)) - 1u, kCompanionAscii1,
      kCompanionPortrait1 },
};
const unsigned kCompanionPortraitCount = 2u;   // the entries whose art must be distinct unless neutral

// --- THE HOST'S OWN ART: an operator choice, compiled to "leave the engine's value alone" ----
//
// A legacy explicit host-art override is optional; absent or invalid values
// leave the engine host portrait unchanged. Companion identity remains separate.
//
// WHAT THE KEY DOES. `[lobby_party] hosthero=<token>` makes this module write ONE declared art into
// the row the module itself resolved as the HOST's own place - the engine's own DATA row, or, on
// the adapter's all-placeholder publish, the host's published place - through the engine's own
// narrow writer FUN_00410078, planned, checked and counted exactly like every other write.
// `hosthero=none` (and an absent key, a malformed value, and an unknown token) leaves that row
// EXACTLY as the engine wrote it: nothing is read differently, nothing is written.
//
// THE HONEST LIMIT, and it is the reason this is a key an operator sets rather than a default:
// with a token set, the host's portrait is a DECLARED PRESENTATION CHOICE, NOT the engine's own
// selection - the module is overriding a value the engine computed, and the value it writes is
// this module's, not the game's. It changes nothing else (one `+0x14` string inside the engine's
// own row DTO: no `GameInfo` write, no slot, no race, no census, no participant field, and no
// in-match hero), and it is reversible (set `none` and the engine's own value is back). The
// CORRECT long-term route is fixing the SOURCE value the DATA arm reads
// (`FUN_00479700` / `0x0048A55D`), not overriding its result here - the same discipline the
// companions' arts follow while the race/hero identity task is still open.
//
// Portrait table entries use the native relative, extensionless path form.
const char* const kHostHeroPortrait0 = lss::HeroPortrait(lss::HERO_FARSEER);
const char* const kHostHeroPortrait1 = lss::HeroPortrait(lss::HERO_CHAOS_SORCERER);
const char kHostHeroPortrait2[] = "generic\\fe\\game_setup\\heroes\\hero_xs_eldar_warlock";
const char kHostHeroPortrait3[] = "generic\\fe\\game_setup\\heroes\\hero_xs_eldar_spyder";
const char kHostHeroPortrait4[] = "generic\\fe\\game_setup\\heroes\\hero_xs_sm_fcommander";
const char kHostHeroPortrait5[] = "generic\\fe\\game_setup\\heroes\\hero_xs_ork_warboss";
const char* const kHostHeroPortrait6 = lss::HeroPortrait(lss::HERO_LORD_GENERAL);
const char kHostHeroPortrait7[] = "generic\\fe\\game_setup\\heroes\\hero_xs_tyranid_lictor";
// The token an operator writes -> the art this module then declares for the host's row.
struct HostHeroChoice { const char* key; const char* portrait; };
const HostHeroChoice kHostHeroTable[] = {
    { "farseer",        kHostHeroPortrait0 },
    { "sorceror",       kHostHeroPortrait1 },
    { "warlock",        kHostHeroPortrait2 },
    { "spyder",         kHostHeroPortrait3 },
    { "sm_fcommander",  kHostHeroPortrait4 },
    { "ork_warboss",    kHostHeroPortrait5 },
    { "ig_commander",   kHostHeroPortrait6 },
    { "tyranid_lictor", kHostHeroPortrait7 },
};
const unsigned kHostHeroCount = (unsigned)(sizeof(kHostHeroTable) / sizeof(kHostHeroTable[0]));
// THE COMPILED DEFAULT is "no entry at all", i.e. the engine's own value is left alone. `none` is
// a VALUE the operator may write and it means exactly the same thing, so a file that spells the
// default out cannot be mistaken for a malformed one - and a token that matches NOTHING is never
// silently mapped to entry 0.
const int    kHostHeroNone = -1;
const char* const kHostHeroNoneToken = "none";
// The `image_row=[...]` / `imgSrcKind` label of a row whose art THIS MODULE declared: it is what
// makes "the module chose this value" a fact in the log rather than an inference from the config.
const char* const kHostArtKindChosen = "host_chosen";
// ... and the label of a row whose art is the CONFIGURED AI_CUSTOM hero's (`aicustom`): the other
// value this module chooses rather than reads, and the one `image_row=[...]` must be able to tell
// apart from the neutral `table` avatar and from the host's own values.
const char* const kAiCustomArtKind = "ai_custom";
const unsigned kHostHeroTokenMax = 31u;   // the raw value the log may quote, bounded

// The token -> index lookup. `kHostHeroNone` covers both "the operator wrote none" and "no entry
// matches", which is why the PARSER asks `kHostHeroNoneToken` separately before it accepts a
// value: an unknown token must be reported as unknown instead of being read as `none`.
int HostHeroByName(const char* token) {
    if (!token || !token[0]) return kHostHeroNone;
    if (lstrcmpiA(token, kHostHeroNoneToken) == 0) return kHostHeroNone;
    for (unsigned i = 0; i < kHostHeroCount; ++i) {
        if (lstrcmpiA(token, kHostHeroTable[i].key) == 0) return (int)i;
    }
    return kHostHeroNone;
}

const char* HostHeroPath(int index) {
    if (index < 0 || (unsigned)index >= kHostHeroCount) return 0;
    return kHostHeroTable[index].portrait;
}

// The token a configured entry came from, for the log and for the collision's own name.
const char* HostHeroToken(int index) {
    if (index < 0 || (unsigned)index >= kHostHeroCount) return kHostHeroNoneToken;
    return kHostHeroTable[index].key;
}

// The declared art's length, measured with the module's own ceiling and never with strlen: a
// literal that is not NUL-terminated inside `kMaxPortraitChars` is reported as unusable (0)
// rather than read past. 0 therefore means "there is no value to write", which is exactly what
// the plan's `imgSrcChars` is tested against.
unsigned HostHeroChars(int index) {
    const char* p = HostHeroPath(index);
    if (!p) return 0u;
    unsigned n = 0;
    while (p[n]) {
        if (n >= kMaxPortraitChars) return 0u;
        ++n;
    }
    return n;
}

// THE SAME MEASUREMENT FOR A PATH THAT IS ALREADY IN HAND, and it exists for the second identity
// table: `HostHeroChars` reaches its literal THROUGH `kHostHeroTable`, which is exactly what an
// AI companion's art must NOT do. One bound, one rule, two tables - so a path either of them
// carries is measured the same way and 0 keeps meaning "there is no value to write".
unsigned HostHeroCharsForPath(const char* p) {
    if (!p) return 0u;
    unsigned n = 0;
    while (p[n]) {
        if (n >= kMaxPortraitChars) return 0u;
        ++n;
    }
    return n;
}

// Validate portrait paths as relative and extensionless; reject img://DATA:
// and a trailing .dds for this field.
const char* const kHostHeroPathPrefix = "generic\\fe\\game_setup\\heroes\\hero_xs_";
bool HostHeroPathFormOk(const char* p) {
    if (!p) return false;
    for (unsigned i = 0; kHostHeroPathPrefix[i]; ++i) {
        if (p[i] != kHostHeroPathPrefix[i]) return false;
    }
    for (unsigned i = 0; p[i]; ++i) {
        if (p[i] == ':') return false;
        if (p[i] == '.' && p[i + 1u] == 'd' && p[i + 2u] == 'd' && p[i + 3u] == 's') return false;
    }
    return true;
}

// THE TABLE'S OWN INVARIANT, in one function (declared here, AFTER the helpers it calls, so the
// self-test's constant chain stays a chain - a helper above its dependencies would not compile):
// every entry carries a non-empty token and a real, bounded, engine-form path; no two entries share
// a token and no two share a path; and the lookup rules the PARSER depends on hold - `none` and an
// unknown token both mean "no art", and neither of them has a path or a length. Returns 0 when the
// table is usable, or the NAME of the verdict when it is not.
const char* HostHeroTableWhy() {
    for (unsigned i = 0; i < kHostHeroCount; ++i) {
        const char* p = kHostHeroTable[i].portrait;
        if (!p || !kHostHeroTable[i].key[0]) return "hosthero_entry_empty";
        if (!HostHeroPathFormOk(p)) return "hosthero_path_form_wrong";
        if (HostHeroChars((int)i) == 0u) return "hosthero_path_unbounded";
        for (unsigned j = 0; j < i; ++j) {
            if (lstrcmpA(kHostHeroTable[j].portrait, p) == 0) return "hosthero_path_duplicate";
            if (lstrcmpA(kHostHeroTable[j].key, kHostHeroTable[i].key) == 0)
                return "hosthero_token_duplicate";
        }
    }
    if (HostHeroByName("farseer") != 0) return "hosthero_lookup_wrong";
    if (HostHeroByName("sorceror") != 1) return "hosthero_lookup_wrong";
    if (HostHeroByName(kHostHeroNoneToken) != kHostHeroNone) return "hosthero_none_lookup_wrong";
    if (HostHeroByName("no_such_hero") != kHostHeroNone) return "hosthero_unknown_guessed";
    if (HostHeroByName("") != kHostHeroNone) return "hosthero_empty_guessed";
    if (HostHeroPath(kHostHeroNone) != 0) return "hosthero_none_has_a_path";
    if (lstrcmpA(HostHeroToken(kHostHeroNone), kHostHeroNoneToken) != 0)
        return "hosthero_none_token_name_wrong";
    if (HostHeroChars(kHostHeroNone) != 0u) return "hosthero_none_has_a_length";
    return 0;
}

// Every concrete portrait path must be bounded, NUL-terminated, and distinct
// by string value. Report missing or duplicate paths before resolving rows.
//
// THE ONE EXEMPT VALUE IS THE NEUTRAL MEMBER, and the exemption is IDENTITY, not pattern: a row
// whose art IS `kNeutralPortraitAsset` (compared as that one constant's string) is not an
// identity, so two `AI_RANDOM` companions legitimately share it. Every CONCRETE repetition is
// refused exactly as before. See `PortraitIsNeutral` below, which the whole-update guard uses
// for the same reason.
unsigned CompanionPortraitChars(const CompanionName& c) {
    if (!c.portrait) return 0u;
    unsigned n = 0;
    while (c.portrait[n]) {
        if (n >= kMaxPortraitChars) return kMaxPortraitChars + 1u;   // over-long: NOT usable
        ++n;
    }
    return n;
}

// The check's own verdicts, named by ID: it runs before the guard codes and the log exist, and
// a name is resolved on demand instead - so it costs nothing on the happy path.
const int kTableOk        = 0;
const int kTableMissing   = 1;
const int kTableTooLong   = 2;
const int kTableDuplicate = 3;

// THE NEUTRAL TEST, in ONE place and by STRING IDENTITY against the ONE constant that names the
// member: this module has no other way to say "this art is the generic AI_RANDOM avatar rather
// than an identity". It is deliberately NOT a pattern, NOT a list of hero names, and NOT an
// `lstrcmpi` - a row carrying a spelled-differently variant of the member is still a value this
// module did not put there, so it gets no exemption. Both the table's own check and the
// whole-update distinctness guard call THIS function, so the two can never disagree.
bool PortraitIsNeutral(const char* portrait) {
    return portrait != 0 && lstrcmpA(portrait, kNeutralPortraitAsset) == 0;
}

// Returns 1 when the table is usable, 0 when it is not, with the reason in `whyOut`.
int CompanionTableCheck(int* whyOut) {
    if (whyOut) *whyOut = kTableOk;
    for (unsigned k = 0; k < kCompanionPortraitCount; ++k) {
        const unsigned chars = CompanionPortraitChars(kCompanionTable[k]);
        if (chars == 0u) {
            if (whyOut) *whyOut = kTableMissing;
            return 0;
        }
        if (chars > kMaxPortraitChars) {
            if (whyOut) *whyOut = kTableTooLong;
            return 0;
        }
        if (kCompanionTable[k].units == 0u || kCompanionTable[k].text == 0 ||
            kCompanionTable[k].ascii == 0) {
            if (whyOut) *whyOut = kTableMissing;
            return 0;
        }
        for (unsigned j = 0; j < k; ++j) {
            if (lstrcmpA(kCompanionTable[j].portrait, kCompanionTable[k].portrait) == 0) {
                // THE NEUTRAL EXEMPTION: two `AI_RANDOM` companions share ONE neutral avatar on
                // purpose - a placeholder is not an identity - so the shared value is ACCEPTED
                // here and every CONCRETE repetition still refuses.
                if (PortraitIsNeutral(kCompanionTable[k].portrait)) continue;
                if (whyOut) *whyOut = kTableDuplicate;
                return 0;
            }
        }
    }
    return 1;
}

const char* CompanionTableWhyName(int why) {
    switch (why) {
    case kTableMissing:   return "portrait_table_missing";
    case kTableTooLong:   return "portrait_table_too_long";
    case kTableDuplicate: return "portrait_table_duplicate";
    default:              return "portrait_table_ok";
    }
}

// --- the reach of the distinctness rule: which rows may share a portrait ----------------
// The acceptance property is "no two OCCUPIED rows carry the same portrait STRING", and the
// rows it ranges over are decided in one place: `RowPortraitOccupied`, defined with the row
// plan in section 9. A row this update FILLS is occupied, and so is the engine's own DATA row
// (the host's); a row whose `+0x14` is left EMPTY is not - it keeps the engine's own
// placeholder, which is what vanilla draws and which carries no portrait.

// --- IS THIS PATH A RACE- OR HERO-SPECIFIC ONE? -------------------------------------------
// A bounded, case-insensitive substring scan over the archive's own race and hero vocabulary.
// It is the self-test's guard against a "neutral" constant that drifted into a concrete art or an
// item icon: an AI_RANDOM lobby row may carry neither (17.4/17.5), so the ONE neutral avatar and
// the ONE neutral gear member this module ships are both checked against it. The list names RACES
// and HEROES, not UI words: `generic`, `heroes` and `hero_xs_random` are the neutral member's own
// words and are deliberately NOT tokens.
const char* const kRaceHeroTokens[] = {
    "eldar", "chaos", "csm", "sorceror", "warlock", "spyder", "farseer", "space_marine", "sm_",
    "ork", "warboss", "imperial_guard", "ig_", "tyranid", "lictor",
    "icon_wargear", "runes_", "gems\\",
};
const unsigned kRaceHeroTokenCount =
    (unsigned)(sizeof(kRaceHeroTokens) / sizeof(kRaceHeroTokens[0]));

char LowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

bool ContainsRaceOrHeroToken(const char* s) {
    if (!s) return false;
    for (unsigned t = 0; t < kRaceHeroTokenCount; ++t) {
        const char* needle = kRaceHeroTokens[t];
        for (unsigned i = 0u; s[i]; ++i) {
            unsigned j = 0u;
            while (needle[j] && s[i + j] && LowerAscii(s[i + j]) == needle[j]) ++j;
            if (!needle[j]) return true;
        }
    }
    return false;
}

const unsigned kCompanionRows = 2u;   // two AI companions
// Empty rows in one published vector may never outnumber the tracked table,
// or two companion rows would share a name (or a name would have to be invented). The panel
// publishes at most three rows and exactly one of them can be the host's data row, so two is
// both the table's size and the panel's own ceiling for companion rows.
const unsigned kCompanionSlotsMax = 2u;
// The `name_source=` value the fill line prints: the companions' rows are the only rows this
// module writes, and every one of them comes from the table above.
const char* const kNameSourceTable = "table";
const char* const kNameSourceNone  = "none";
// The row map: `data@<i>="<name>"` / `host@<i>="<name>"` / `empty@<i>=<companion>` per row,
// bounded.
const unsigned kRowMapMax = 240u;
// The AI presentation's own row map: `<row>:<companion>` per companion row, bounded. Three rows
// of at most `2 + 1 + 10` characters each, so 64 is generous and a truncation is impossible.
const unsigned kAiRowMapMax = 64u;
// Record at most two skipped rows with their companion and declared kind.
const unsigned kAiSkipMapMax = 48u;

// The game-mode handle at 0x01335678 points through +4 to the object holding
// records at +0x0C/+0x10/+0x14 and elements at +0x320/+0x324/+0x328.
const unsigned kGmHandleVa        = 0x01335678u;
const unsigned kGmPtrOff          = 0x04u;
const unsigned kRecordsFirstOff   = 0x0Cu;
const unsigned kRecordsCountOff   = 0x10u;
const unsigned kRecordsCapOff     = 0x14u;
const unsigned kElementsFirstOff  = 0x320u;
const unsigned kElementsCountOff  = 0x324u;
const unsigned kElementsCapOff    = 0x328u;
// THE ENGINE'S OWN EIGHT-ROW TABLE. This is a CAPACITY, not a count: the measured lobby
// renders the panel with BOTH counts still ZERO (the same run's scenario census reads
// `records_count=0 ... elements_count=0` at the participant-table build, which happens at
// `Match Started`, ~22 s after the last lobby panel update), and the counts only become
// eight once the engine has built the table. participant guard therefore pins the two layers to each
// other and to this capacity - see the guard's own comment.
const unsigned kParticipantRows   = 8u;

// --- the never-touch regions (this module writes no byte inside any of them) --
struct ForbiddenRegion { unsigned va; unsigned len; const char* name; };
const ForbiddenRegion kNeverWrite[] = {
    { 0x01335014u, 4u,     "session_object" },
    { 0x012BD840u, 8u,     "uid_pair" },
    { 0x0133567Cu, 4u,     "manager_singleton_and_its_gate_byte" },
    { 0x004486EEu, 0x100u, "the_gate" },
    { 0x00449056u, 0x100u, "setup_arbitrator_ctor" },
    { 0x0044917Au, 0x100u, "the_arbiter_tick" },
    { 0x00449386u, 0x100u, "the_start_population" },
    { 0x0044742Au, 0x100u, "the_start_dispatcher" },
    { 0x00475EE3u, 0x100u, "the_start_handler" },
    { 0x00476358u, 0x100u, "on_click_start" },
};
const unsigned kNeverWriteCount = (unsigned)(sizeof(kNeverWrite) / sizeof(kNeverWrite[0]));

// At this point the producer frames have returned. Inspect DATA and EMPTY
// kinds in the published vector; two or more DATA rows refuse local filling.
const unsigned kDataRowMax  = 1u;   // the engine's own data rows: at most one
const unsigned kEmptyRowMin = 1u;   // ... and at least one empty row to fill, or there is
                                    // nothing this module could do anyway

// --- the emitted stub ------------------------------------------------------
const unsigned kStubLength        = 27u;
const unsigned kStubOffPushEbp    = 2u;
const unsigned kStubOffHandlerOp  = 3u;    // the `B8` opcode itself
const unsigned kStubOffHandler    = 4u;    // ... and its imm32 operand. The executed-stub
                                           // Retarget only the instruction operand; preserve the opcode.
const unsigned kStubOffCall       = 8u;
const unsigned kStubOffAddEsp     = 10u;
const unsigned kStubOffPopad      = 13u;
const unsigned kStubOffPopfd      = 14u;
const unsigned kStubOffReplay     = 15u;
const unsigned kStubOffJmp        = 22u;
const unsigned kStubOffJmpField   = 23u;
const unsigned kStubRelFieldSize  = 4u;

// --- the opt-in switches (BOTH compiled OFF) --------------------------------
const unsigned kEnableDefault = 0u;    // OFF: no presentation writes
// When explicitly enabled, kindbytes applies the native DATA-row +0x30/+0x31
// pair to owned rows. The default leaves both engine-written bytes unchanged.
const unsigned kKindBytesDefault = 0u;
// THE HOST'S OWN ART (see `kHostHeroTable` for the whole contract). Its own key and its own
// compiled default - `none`, i.e. the engine's own `+0x14` on the host's row is left alone -
// and its value is a NAME from that table rather than a switch. A malformed or unknown value
// leaves the row untouched and NAMES its refusal in the log, and like `kindbytes` it never
// disarms `enable`.
// Self-tests use an isolated configuration fixture. The operator's carrier
// remains read-only, including when the test stops before completion.
const char*    kConfigFixtureDirLeaf = "lss\\lobby_party_selftest";

// ===========================================================================
// 3c. Companion identity settings.
// Legacy settings keep per-companion level and CUSTOM hero/loadout values
// separate from mode switches. HUMAN identity remains native player state.
// RANDOM uses a persisted level without persisting a rolled hero; the current
// match identity is resolved separately. The runtime reads these settings and
// does not write a random match result back to the legacy store.
const char*    kAiConfigRelPath  = "lss\\ai_identity_config.ini";
const char*    kAiConfigSection  = "ai";
const char*    kAiTestConfigLeaf = "ai_identity_test_config.ini";
// Self-tests write only an isolated identity fixture; the persisted settings
// remain read-only, including on an interrupted test.
const char*    kAiFixtureDirLeaf = "lss\\lobby_party_selftest";
const char*    kAiFixtureLeaf    = "ai_identity_config.ini";
// One level, CUSTOM hero and CUSTOM loadout key set belongs to each companion.
struct AiKeySet { const char* level; const char* customHero; const char* customWargear; };
const AiKeySet kAiKeys[kCompanionRows] = {
    { "ai1.level", "ai1.custom.hero", "ai1.custom.wargear" },
    { "ai2.level", "ai2.custom.hero", "ai2.custom.wargear" },
};
// --- THE MATCH-SIDE IDENTITY KEY, AND THE COHERENCE RULE THAT BINDS THE TWO -----------------
//
// The lobby token ai<N>.custom.hero and match roster ID ai<N>.hero must name
// the same hero index. Refuse the configured portrait on disagreement.
//
// Compare the lobby token and match roster ID from the same configuration
// read; this module does not write the match identity.
//
// The match and lobby share the canonical hero IDs. Unset and auto do not
// identify a concrete hero for a configured portrait.
const char* const kAiHeroKeys[kCompanionRows] = { "ai1.hero", "ai2.hero" };
const char* const kAiHeroIdAutoToken = "auto";
const int kAiHeroIdUnset   = -1;    // `none`, or the key absent: the match writes no hero id
const int kAiHeroIdAuto    = -2;    // `auto`: the match draws one id from the engine's own roster
const int kAiHeroIdInvalid = -3;    // present, but neither `none`, `auto` nor a decimal 0..7
// ... and the bounded copy of the raw value the log quotes: the FILE'S OWN text, so a reader sees
// what the store said rather than only what this module made of it.
const unsigned kAiHeroIdRawMax = 32u;
// `none` | `auto` | a decimal 0..7, and nothing else. The two tokens are matched
// case-insensitively, this module's idiom for a value; that direction can only ever make the LOBBY
// refuse (`none` and `auto` are both refusals below) and can never make it AGREE with a match that
// read the text differently, because the accepted id form is DIGITS and no two different digit
// strings name one id.
// --- THE SLOT'S OWN KIND (`ai<N>.kind`): THE MODE IS A PROPERTY OF ONE SLOT -------------------
//
// aicustom enables configured portraits; ai<N>.kind independently declares
// each companion slot, allowing mixed AI, HUMAN, and OPEN rows.
//
// WHAT `aicustom` BECOMES. It stays exactly what it always was in the bytes it controls - the
// FEATURE ENABLER ("may this build synthesize a companion's configured portrait at all") - and it
// stops being the model: it selects no slot and no hero and never implies AI_CUSTOM. A portrait is
// drawn only when BOTH hold: THIS slot's effective kind is AI_CUSTOM, and the enabler is ON. With
// the enabler OFF on a declared AI_CUSTOM slot the row keeps the neutral avatar and the update
// names `ai_custom_enabler_off`; it never degrades the declaration and never silently re-labels it.
//
// A readable kind declaration decides its slot; aicustom only enables art.
// When kind is absent, derive AI_CUSTOM only if enabled, concrete, and
// coherent with the match hero ID; otherwise use neutral AI_RANDOM.
// An unreadable kind is INERT and refuses instead of falling back.
//
// `SOLO` IS NOT A SLOT VALUE and is refused by its own name (`config_kind_not_slot`): it is the
// PRESET `OPEN`+`OPEN` (`PRODUCT_REQUIREMENTS.md` 580-586), so reading it as a slot's kind would
// silently widen one declaration into the whole party.
const char* const kAiKindKeys[kCompanionRows] = { "ai1.kind", "ai2.kind" };
// THE VALUE SPACE. The four kinds are the module's own mode vocabulary (`AiSlotMode`), so this key
// and the resolvers below share ONE number space and cannot drift into two: the self-test asserts
// the four equalities.
const int kAiKindOpen   = 0;            // == kAiSlotOpen:   no AI occupant (an empty, inviteable row)
const int kAiKindHuman  = 1;            // == kAiSlotHuman:  a real player's place; vanilla owns it
const int kAiKindCustom = 2;            // == kAiSlotCustom: a CONCRETE configured identity
const int kAiKindRandom = 3;            // == kAiSlotRandom: the engine's own roll
// ... and the three states a PRESENT key can resolve to. `Absent` is not an error: it is the state
// every shipped store is in, and the only one that takes the legacy derivation.
const int kAiKindAbsent         = -1;   // the key is not in the file  -> derive (2)
const int kAiKindInertUnknown   = -2;   // an unknown value            -> `config_kind_unknown`
const int kAiKindInertSolo      = -3;   // the preset `SOLO`           -> `config_kind_not_slot`
const int kAiKindInertMalformed = -4;   // empty / over-long          -> `config_malformed`
// THE BOUND, mirrored from the MATCH's own reader (`scenario.cpp` `kAiValMax`): a value longer than
// 31 bytes is one `scenario` skips ENTIRELY, so a kind this module accepted could be invisible to
// the module that steers the match - a divergence, not a setting.
const unsigned kAiKindTokenMax = 31u;
// ... and the bounded copy of the raw text the log quotes, the module's own `heroIdRaw` discipline:
// a reader sees what the STORE said, not only what this module made of it.
const unsigned kAiKindRawMax = 32u;
const char* const kAiKindSoloToken = "SOLO";
// The KIND a PRESENT value names, or one of the three INERT states. Never a default: an
// unrecognised value is a state of its own, which is what makes (3) implementable at all.
int ParseAiKind(const char* v) {
    if (!v || !v[0]) return kAiKindInertMalformed;
    if (lstrlenA(v) > (int)kAiKindTokenMax) return kAiKindInertMalformed;
    if (lstrcmpiA(v, "OPEN") == 0)        return kAiKindOpen;
    if (lstrcmpiA(v, "HUMAN") == 0)       return kAiKindHuman;
    if (lstrcmpiA(v, "AI_CUSTOM") == 0)   return kAiKindCustom;
    if (lstrcmpiA(v, "AI_RANDOM") == 0)   return kAiKindRandom;
    if (lstrcmpiA(v, kAiKindSoloToken) == 0) return kAiKindInertSolo;
    return kAiKindInertUnknown;
}
// The refusal a PRESENT but unreadable value is reported as. One name per state, so a log says WHAT
// was wrong (`SOLO` is a real thing this game has - a preset - and refusing it as "unknown" would
// hide the fact an operator has to see).
const char* AiKindRefusalName(int kind) {
    if (kind == kAiKindInertSolo) return "config_kind_not_slot";
    if (kind == kAiKindInertMalformed) return "config_malformed";
    return "config_kind_unknown";
}
// ... and what "INERT" means, as ONE predicate rather than three comparisons at every call site.
bool AiKindIsInert(int kind) {
    return kind == kAiKindInertUnknown || kind == kAiKindInertSolo || kind == kAiKindInertMalformed;
}
// ... and what "an AI companion" means, in the same one place: the two kinds this module owns (the
// module answers for exactly these two - `AiModeIsMine`). A caller that wants "is this slot mine"
// asks THIS, never `!= OPEN` (which would answer "yes" for a slot whose kind is unreadable).
bool AiKindIsAi(int kind) { return kind == kAiKindCustom || kind == kAiKindRandom; }
// The canonical spelling of a PARSEABLE kind, for the log. An absent or inert state has no spelling
// of its own and says so instead of borrowing one.
const char* AiKindToken(int kind) {
    if (kind == kAiKindOpen)   return "OPEN";
    if (kind == kAiKindHuman)  return "HUMAN";
    if (kind == kAiKindCustom) return "AI_CUSTOM";
    if (kind == kAiKindRandom) return "AI_RANDOM";
    if (kind == kAiKindAbsent) return "(absent)";
    return AiKindRefusalName(kind);
}

// THE LEVEL IS A REAL SETTING (directive 11.2): the valid range is 1..20 and the compiled default
// is 20. Only the canonical spellings are accepted (`1`..`9`, `10`..`20`): a sign, a space, a
// decimal point, a leading zero, an empty value and a value outside the range are each REFUSED by
// name, and a refusal leaves this key at its compiled default exactly as `kindbytes` and
// `hosthero` do - a typo in an identity key never disarms the fill and never aborts the file.
const unsigned kAiLevelMin       = 1u;
const unsigned kAiLevelMax       = 20u;
const unsigned kAiLevelDefault   = 20u;
const unsigned kAiLevelDigitsMax = 2u;
// Each of seven gear cells carries one u16 item ID; 0xFFFF means none.
// Store configured IDs in cell order and validate them through the rule owner.
const unsigned kAiWargearCells        = 7u;
const unsigned kAiWargearNoItem       = 0xFFFFu;
const unsigned kAiWargearDigitsMax    = 5u;
// THE NEUTRAL AVATAR, RESOLVED (directive 11.7): the AI_RANDOM lobby view shows a generic,
// non-race-specific avatar and NO concrete race/hero, and it is the SAME single source the
// companions' lobby rows carry (`kNeutralPortraitAsset`, the companion-table section) - one
// constant, so the row's art and this avatar can never disagree. It is a real VANILLA member
// (`000_data`), not an invented asset and not a placeholder path.
const char* const kAiRandomAvatarAsset = kNeutralPortraitAsset;

// Companion portraits use the canonical Last Stand roster. Host portrait
// override tokens have their own namespace.
constexpr unsigned kAiCustomHeroCount = lss::kHeroCount;
int g_synthMissingAiHeroPortrait = kHostHeroNone;
// The refusal a token gets when it names a HOST-selectable hero that has no `heroData` entry.
// It is a SEPARATE reason from `config_unknown_value`: the token is a real hero of this game,
// and refusing it as "unknown" would hide the namespace gap that is the whole point.
const char* const kAiHeroNotSteerableWhy = "config_not_steerable";
// ... and the token an unconfigured companion carries, in this namespace. It is the SAME
// spelling as the host table's `none` (`kHostHeroNoneToken`), because it is the same concept,
// and the two tables' lookups both answer "no entry" for it.
int AiCustomHeroByName(const char* token) {
    if (!token || !token[0]) return kHostHeroNone;
    if (lstrcmpiA(token, kHostHeroNoneToken) == 0) return kHostHeroNone;
    for (unsigned i = 0; i < kAiCustomHeroCount; ++i) {
        const char* expected = lss::HeroToken(i);
        if (expected && lstrcmpiA(token, expected) == 0) return (int)i;
    }
    return kHostHeroNone;
}
// ... and the OTHER lookup, which is what makes the refusal above possible: the token IS one of
// the host table's entries and is NOT one of ours. Both lookups are pure and call no engine
// function, so the parser can ask the second question only after the first one said no.
bool AiCustomHeroIsHostOnly(const char* token) {
    if (!token || !token[0]) return false;
    if (lstrcmpiA(token, kHostHeroNoneToken) == 0) return false;
    if (AiCustomHeroByName(token) != kHostHeroNone) return false;
    return HostHeroByName(token) != kHostHeroNone;
}
const char* AiCustomHeroPath(int index) {
    if (index == g_synthMissingAiHeroPortrait) return nullptr;
    return lss::HeroPortrait(static_cast<unsigned>(index));
}
const char* AiCustomHeroToken(int index) {
    const char* token = lss::HeroToken(static_cast<unsigned>(index));
    return token ? token : kHostHeroNoneToken;
}
// Validate catalogue entries for the lobby's native portrait field.
const char* AiCustomHeroTableWhy() {
    for (unsigned i = 0; i < kAiCustomHeroCount; ++i) {
        const char* p = lss::HeroPortrait(i);
        const char* key = lss::HeroToken(i);
        if (!p || !key || !key[0]) return "aihero_entry_empty";
        if (!HostHeroPathFormOk(p)) return "aihero_path_form_wrong";
        if (HostHeroCharsForPath(p) == 0u) return "aihero_path_unbounded";
        for (unsigned j = 0; j < i; ++j) {
            if (lstrcmpA(lss::HeroPortrait(j), p) == 0) return "aihero_path_duplicate";
            const char* previousKey = lss::HeroToken(j);
            if (!previousKey || lstrcmpA(previousKey, key) == 0)
                return "aihero_token_duplicate";
        }
        // ... and NO entry may name the NEUTRAL AI_RANDOM member: a concrete AI_CUSTOM hero that
        // drew the generic avatar would be a configured identity shown as "not chosen yet".
        if (lstrcmpA(p, kNeutralPortraitAsset) == 0) return "aihero_entry_is_neutral";
    }
    if (AiCustomHeroByName(lss::HeroToken(lss::HERO_FARSEER)) != lss::HERO_FARSEER)
        return "aihero_lookup_wrong";
    if (AiCustomHeroByName(lss::HeroToken(lss::HERO_OVERLORD)) != lss::HERO_OVERLORD)
        return "aihero_lookup_wrong";
    if (AiCustomHeroByName(kHostHeroNoneToken) != kHostHeroNone) return "aihero_none_lookup_wrong";
    if (AiCustomHeroByName("no_such_hero") != kHostHeroNone) return "aihero_unknown_guessed";
    if (AiCustomHeroByName("") != kHostHeroNone) return "aihero_empty_guessed";
    if (AiCustomHeroPath(kHostHeroNone) != 0) return "aihero_none_has_a_path";
    if (lstrcmpA(AiCustomHeroToken(kHostHeroNone), kHostHeroNoneToken) != 0)
        return "aihero_none_token_name_wrong";
    // ... and the namespace SPLIT is a property of this table too, not of the parser's memory:
    // the shared names resolve HERE, and the five host-only names do not resolve here at all.
    if (!AiCustomHeroIsHostOnly("warlock")) return "aihero_split_not_detected";
    if (!AiCustomHeroIsHostOnly("tyranid_lictor")) return "aihero_split_not_detected";
    if (AiCustomHeroIsHostOnly("farseer")) return "aihero_shared_name_misread";
    if (AiCustomHeroIsHostOnly("ig_commander")) return "aihero_shared_name_misread";
    if (AiCustomHeroIsHostOnly(kHostHeroNoneToken)) return "aihero_none_misread";
    return 0;
}

// When enabled, companion rows show their persisted level and seven neutral
// gear placeholders. The independent switch defaults off.
//
// WHAT IT MUST NEVER READ. No race, no hero, no roll. The level value comes from
// `g_ai[k].level` - the key this file is the persisted store for - and every gear cell takes ONE
// member constant; the schema has no `ai<N>.random.*` key at all, so the lobby row has no rolled
// value it could leak (17.4: "the roll has not happened yet"). The avatar stays the neutral one.
const char*    kAiKeyRowPresentation = "airow";
const unsigned kAiRowDefault  = 0u;
// --- THE COMPANION ROWS' CONFIGURED PORTRAIT - the AI_CUSTOM appearance of 15.1/17.3 ---------
// WHAT IT ADDS, AND WHY IT IS A KEY OF ITS OWN. With `airow` ON a companion row already carries
// its name, the persisted level and the seven neutral placeholders; this key adds the ONE field
// that is the AI_CUSTOM mode's own (`PRODUCT_REQUIREMENTS.md` 15.1: "the configured concrete
// vanilla hero/race portrait"): when the operator has CONFIGURED a hero for that companion
// (`ai<N>.custom.hero`), the row draws THAT hero's art instead of the neutral avatar.
//
// WHY IT IS NOT FOLDED INTO `airow`. The two keys answer two different modes. `airow` is the
// AI_RANDOM presentation (17.4: a neutral avatar, no concrete reveal) and is ON in every measured
// armed case; the portrait is AI_CUSTOM's own and must be opt-in separately, so that a run which
// turned `airow` on keeps exactly the bytes it had - the AI_RANDOM path is not a step on the way
// to this one. `aicustom=0` (the compiled default) is therefore a NO-OP: nothing below it runs,
// no table is consulted, no row is touched.
//
// WHAT IT MAY READ, AND WHAT IT MAY NEVER READ. `g_ai[k].customHero` - the configured identity,
// resolved through the canonical hero catalogue - and, since the coherence slice,
// `g_ai[k].heroId`: the MATCH's own `ai<N>.hero`, read from the SAME store in the SAME read for
// ONE purpose, the agreement test (`AiCustomCoherenceReason`). Nothing else: no race, no roll, no
// slot, no engine state and no other module's memory. The value it writes is that entry's own
// `hero_xs_*` archive art in the field's measured form, and a companion with NO configured hero
// keeps the neutral avatar: this module never turns "not configured" into a concrete identity, and
// never substitutes the neutral avatar INTO a configured one's place either (that direction is the
// refusal, not a fallback - see `ai_custom_hero_no_art`).
const char*    kAiKeyCustomPortrait = "aicustom";
const unsigned kAiCustomDefault  = 0u;
// Neutral companion gear uses a generic question-mark member when available,
// with a mounted neutral fallback when it is absent. Both are presentation
// placeholders: neither names a race, hero or configured item. The lookup is
// relative to the game root, and the selected path uses the engine's img://
// texture form. The movie and loadout adapter own the frame composition.
const char* const kAiNeutralGearAsset = "img://DATA:UI\\Textures\\generic\\icon_quick_tips\\wargear_unknown";
const char* const kAiNeutralGearFallback = lss::lobby::kNeutralWargearIconUri;
// The overlay file's own path, relative to the GAME's folder - the folder `DOW2.exe` sits in, which
// is what `DOW2.module`'s `folder.01 = GameAssets\Data` is resolved against. The member name is
// repeated here because the probe must ask about the exact file the engine would load.
const char kGearOverlayRel[] =
    "GameAssets\\Data\\ui\\textures\\generic\\icon_quick_tips\\wargear_unknown.dds";
// The two `gear_src=` values, so the resolution's own outcome is nameable in a log and assertable in
// the self-test (a string compare, not a branch ordinal).
const char* const kGearSrcOverlay  = "overlay_present";
const char* const kGearSrcFallback = "overlay_absent";
const char* const kGearSrcNone     = "none";
// --- THE LEVEL TEXT'S FORM, AND THE ENGINE'S OWN PRODUCER OF IT -----------------------------
// The DATA arm builds the wide `Level N` with ONE call (0x0048FB93-0x0048FBDB):
//     0048fb93  push esi                  ; the level VALUE
//     0048fb94  push 0x8b33ed             ; loc id 9122797 = "Level %1RANK%"
//     0048fb9f  push 0x100 / lea eax,[ebp-0x490] / push eax
//     0048fbab  call dword ptr [0x00F87524]   ; Localizer::FormatText(buf,0x100,9122797,level)
//     ...       wcslen + the engine's own wide assign into the DTO's +0x20
// The slot holds `?FormatText@Localizer@@SG_NPA_WIHH@Z` - a STATIC `__stdcall` with a bool return
// and `(wchar_t*, unsigned, int, int)`. This module therefore does NOT format a level text itself:
// it calls the engine's own formatter with the engine's own four arguments (its own loc id, its
// own 0x100 cap) into a buffer the MODULE owns, and hands the result to the engine's own wide
// assign. The word, its localisation and the digits are the engine's - nothing here invents a
// form, and a companion at level 7 shows exactly what the engine shows a human at level 7.
const unsigned kFormatTextCallVa = 0x0048FBABu;   // the DATA arm's own call instruction
const unsigned char kFormatTextCallBytes[6] = { 0xFF, 0x15, 0x24, 0x75, 0xF8, 0x00 };
const unsigned kFormatTextSlotVa = 0x00F87524u;   // ... and the import slot that call reads
const int      kLevelFormatLocId = 9122797;       // "Level %1RANK%" (the DATA arm's own id)
const unsigned kLevelFormatCap   = 0x100u;        // the DATA arm's own cap (0x0048FB9F)
// The three codes the level and wargear readers return, so a refusal can name WHICH kind it was
// (`config_malformed` = not a number at all, `config_out_of_range` = a number outside the range)
// instead of collapsing both into one reason.
const int kAiValueMalformed  = 0;
const int kAiValueOk         = 1;
const int kAiValueOutOfRange = -1;
// THE STATE, one record per companion, exactly as the file spells it: a level, the AI_CUSTOM
// identity, and the AI_CUSTOM loadout. Each field keeps its own source string, so the install log
// states which rule produced the effective value (the module's existing discipline).
struct AiCompanionState {
    unsigned    level;
    bool        levelSet;
    const char* levelSrc;
    int         customHero;          // an index into `kHostHeroTable`, or `kHostHeroNone`
    bool        customHeroSet;
    const char* customHeroSrc;
    unsigned short customWargear[kAiWargearCells];   // cell order; `kAiWargearNoItem` = no item
    unsigned    customWargearCount;                  // 0 = the vanilla/default compatible loadout
    bool        customWargearSet;
    const char* customWargearSrc;
    // THE MATCH-SIDE IDENTITY (`ai<N>.hero`), READ for the coherence rule and NEVER written by
    // this module. `heroId` is `kAiHeroIdUnset` / `kAiHeroIdAuto` / `kAiHeroIdInvalid` / an
    // explicit 0..7; `heroIdSet` says the value was one of the three accepted forms and `heroIdSaw`
    // says the key was present AT ALL, because "the key says `none`" and "the key is absent" are
    // the same ANSWER to the rule and two different FACTS in the log. `heroIdRaw` is the file's own
    // text, bounded, so the log quotes the store rather than a reformatting of it.
    int         heroId;
    bool        heroIdSet;
    bool        heroIdSaw;
    const char* heroIdSrc;
    char        heroIdRaw[kAiHeroIdRawMax];
    // THE SLOT'S OWN KIND (`ai<N>.kind`), the ONE per-slot mode declaration this store carries (see
    // `kAiKindKeys`). `kind` is `kAiKindAbsent`, one of the four kinds, or one of the three INERT
    // states; `kindSaw` says the key was present AT ALL, which is what separates "no declaration -
    // derive it" from "a declaration this build cannot read - refuse"; `kindSrc` names the rule that
    // produced the state; and `kindRaw` is the file's own text, bounded, for the log.
    int         kind;
    bool        kindSaw;
    const char* kindSrc;
    char        kindRaw[kAiKindRawMax];
};
AiCompanionState g_ai[kCompanionRows];
char g_aiPath[MAX_PATH];
bool g_aiPathOk = false;
char g_aiTestPath[MAX_PATH] = { 0 };
bool g_aiLogged = false;
// THE SELF-TEST'S WRITE SEAM. `AiFixturePath()` is the ONLY path a self-test fixture body
// may be written to or read back from: it is 0 until the self-test ARMS it, so a fixture write
// outside the self-test cannot reach a file at all (`WriteGearProbeFixture(0, ...)` fails, and the case
// that asked for it fails by name) - and while it is armed it names the scratch leaf above, never
// the operator's file. The production read path is untouched: `LoadAiConfig()` still resolves and
// reads `g_aiPath`, and nothing here writes it. The builder and the disarm live below, beside the
// identity file's own path resolver.
char g_aiFixturePath[MAX_PATH] = { 0 };
bool g_aiFixtureOn = false;
// The airow setting controls the companion presentation of persisted level;
// it is separate from the legacy mode and barrier switches.
unsigned    g_aiRow    = kAiRowDefault;
bool        g_aiRowSet = false;
const char* g_aiRowSrc = "unset";
// THE COMPANION ROWS' CONFIGURED PORTRAIT (`aicustom`), its own key, its own source string and
// its own compiled default - OFF. See `kAiKeyCustomPortrait` above for why it is not `airow`.
unsigned    g_aiCustom    = kAiCustomDefault;
bool        g_aiCustomSet = false;
const char* g_aiCustomSrc = "unset";
unsigned    g_productSessionRequired = 0u;
bool        g_productSessionConfigInvalid = false;
const char* g_productSessionConfigSrc = "default";
LssSessionStateV1 g_productSessionState;
bool        g_productSessionStateSeen = false;
bool        g_productSessionStateGood = false;
bool        g_productSessionPresentationAi = false;
bool        g_guestEditableStandDown = false;
unsigned    g_productSessionGeneration = 0u;
unsigned    g_productSessionFreezeGeneration = 0u;
const char* g_productSessionFailure = "not_required";
bool        g_productSessionTestSeam = false;
bool        g_productSessionTestProviderPresent = false;
bool        g_productSessionTestQueryOk = false;
LssSessionStateV1 g_productSessionTestState;

#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...);
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#else
void Log(const char* fmt, ...);
#endif

bool ProductSessionTokenTerminated(const char* value, unsigned cap) {
    for (unsigned i = 0; i < cap; ++i) if (value[i] == '\0') return true;
    return false;
}

int ProductSlotKind(unsigned kind) {
    if (kind == LSS_SLOT_EMPTY || kind == LSS_SLOT_OPEN) return kAiKindOpen;
    if (kind == LSS_SLOT_HUMAN) return kAiKindHuman;
    if (kind == LSS_SLOT_AI_RANDOM) return kAiKindRandom;
    if (kind == LSS_SLOT_AI_CUSTOM) return kAiKindCustom;
    return kAiKindInertUnknown;
}

bool ProductSessionShapeValid(const LssSessionStateV1* state, const char** why) {
    if (!state || state->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        state->struct_size < (LssU32)sizeof(LssSessionStateV1)) {
        *why = "provider_version_or_size";
        return false;
    }
    if (state->global_mode > LSS_MODE_AI ||
        (state->phase != LSS_SESSION_EDITABLE && state->phase != LSS_SESSION_FROZEN) ||
        state->start_kind > LSS_START_VANILLA_SEARCH) {
        *why = "provider_enum_invalid";
        return false;
    }
    if (!(state->validity & LSS_SNAPSHOT_SELECTION_VALID)) {
        *why = "selection_invalid";
        return false;
    }
    if ((state->phase == LSS_SESSION_EDITABLE && state->start_kind != LSS_START_NONE) ||
        (state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_NONE)) {
        *why = "phase_start_mismatch";
        return false;
    }
    if (state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
        !LssSessionAllowsLocalWritesV1(state)) {
        *why = "frozen_local_snapshot_invalid";
        return false;
    }

    bool hasCustom = false;
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        const LssSessionSlotV1* slot = &state->slots[c];
        if (!(slot->fields & LSS_SLOT_HAS_KIND) ||
            slot->kind < LSS_SLOT_EMPTY || slot->kind > LSS_SLOT_OPEN ||
            (slot->fields & ~(LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                              LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) != 0u ||
            slot->gear_count > kAiWargearCells ||
            !ProductSessionTokenTerminated(slot->hero, sizeof(slot->hero))) {
            *why = "slot_shape_invalid";
            return false;
        }
        if (!(slot->fields & LSS_SLOT_HAS_GEAR) && slot->gear_count != 0u) {
            *why = "slot_gear_fields_mismatch";
            return false;
        }
        if ((slot->fields & LSS_SLOT_HAS_LEVEL) &&
            (slot->level < kAiLevelMin || slot->level > kAiLevelMax)) {
            *why = "slot_level_invalid";
            return false;
        }
        if (slot->fields & LSS_SLOT_HAS_GEAR) {
            for (unsigned k = 0; k < slot->gear_count; ++k)
                if (slot->gear[k] >= kAiWargearNoItem) {
                    *why = "slot_gear_invalid";
                    return false;
                }
        }
        if (state->global_mode != LSS_MODE_AI) continue;
        if (slot->kind == LSS_SLOT_AI_CUSTOM) {
            hasCustom = true;
            if ((slot->fields & LSS_SLOT_HAS_HERO) &&
                AiCustomHeroByName(slot->hero) == kHostHeroNone) {
                *why = "slot_hero_invalid";
                return false;
            }
        } else if (slot->kind == LSS_SLOT_HUMAN) {
            if (state->phase != LSS_SESSION_FROZEN ||
                slot->fields != LSS_SLOT_HAS_KIND || slot->level != 0u ||
                slot->hero[0] != '\0' || slot->gear_count != 0u) {
                *why = "human_slot_invalid";
                return false;
            }
            for (unsigned k = 0u; k < sizeof(slot->hero); ++k)
                if (slot->hero[k] != 0) { *why = "human_slot_invalid"; return false; }
            for (unsigned k = 0u; k < 7u; ++k)
                if (slot->gear[k] != 0u) { *why = "human_slot_invalid"; return false; }
        } else if (lss::IsVacantCompanionKind(slot->kind)) {
            if (slot->kind == LSS_SLOT_OPEN &&
                (slot->fields != LSS_SLOT_HAS_KIND || slot->level != 0u ||
                 slot->hero[0] != '\0' || slot->gear_count != 0u)) {
                *why = "open_slot_tuple_invalid";
                return false;
            }
            if (slot->kind == LSS_SLOT_OPEN) {
                for (unsigned k = 0u; k < sizeof(slot->hero); ++k)
                    if (slot->hero[k] != 0) { *why = "open_slot_tuple_invalid"; return false; }
                for (unsigned k = 0u; k < 7u; ++k)
                    if (slot->gear[k] != 0u) { *why = "open_slot_tuple_invalid"; return false; }
            }
        } else if (slot->kind != LSS_SLOT_AI_RANDOM) {
            *why = "ai_selection_kind_invalid";
            return false;
        }
    }
    if (state->global_mode == LSS_MODE_AI) {
        const unsigned first = state->slots[0].kind, second = state->slots[1].kind;
        bool compositionValid = false;
        if (state->phase == LSS_SESSION_EDITABLE) {
            compositionValid = lss::AiLobbyCompositionValid(first, second);
        } else if (first == LSS_SLOT_HUMAN) {
            compositionValid = (second == LSS_SLOT_HUMAN)
                ? true
                : (lss::IsVacantCompanionKind(second) ? (second == LSS_SLOT_EMPTY)
                                                      : lss::IsAiCompanionKind(second));
        } else {
            compositionValid = lss::AiCompositionValid(first, second, 0);
        }
        if (!compositionValid) {
            *why = "ai_composition_invalid";
            return false;
        }
    }
    if (state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
        state->global_mode == LSS_MODE_AI && hasCustom &&
        !(state->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE)) {
        *why = "custom_snapshot_incomplete";
        return false;
    }
    return true;
}

void ProductSessionFailure(const char* why) {
    g_productSessionStateGood = false;
    g_productSessionPresentationAi = false;
    g_guestEditableStandDown = false;
    g_productSessionFailure = why ? why : "provider_failed";
}

bool RefreshProductSession() {
    if (g_productSessionRequired == 0u) return true;
    if (g_productSessionConfigInvalid) {
        ProductSessionFailure("product_switch_malformed");
        return false;
    }
    LssSessionStateV1 next;
    ZeroMemory(&next, sizeof(next));
    if (g_productSessionTestSeam) {
        if (!g_productSessionTestProviderPresent) {
            ProductSessionFailure("provider_missing");
            return false;
        }
        if (!g_productSessionTestQueryOk) {
            ProductSessionFailure("provider_query_failed");
            return false;
        }
        next = g_productSessionTestState;
    } else {
#if defined(LSS_UNIFIED_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease provider;
        if (!provider.available()) { ProductSessionFailure("provider_missing"); return false; }
        LssPollEditableSessionV1Fn poll = provider.providers().poll_editable;
#else
        HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
        if (!provider) { ProductSessionFailure("provider_missing"); return false; }
        LssPollEditableSessionV1Fn poll = (LssPollEditableSessionV1Fn)
            GetProcAddress(provider, "LssPollEditableSessionV1");
#endif
        if (!poll) { ProductSessionFailure("provider_poll_export_missing"); return false; }
        // Sample the live native dropdowns before reading the publisher's cached snapshot. A
        // guarded refusal leaves the last coherent snapshot queryable and a later publish retries.
        (void)poll();
#if defined(LSS_UNIFIED_RUNTIME)
        LssQuerySessionStateV1Fn query = provider.providers().query_session;
#else
        LssQuerySessionStateV1Fn query = (LssQuerySessionStateV1Fn)
            GetProcAddress(provider, "LssQuerySessionStateV1");
#endif
        if (!query) { ProductSessionFailure("provider_export_missing"); return false; }
        if (!query(&next, (LssU32)sizeof(next))) {
            ProductSessionFailure("provider_query_failed");
            return false;
        }
    }
    const char* why = "provider_state_invalid";
    if (!ProductSessionShapeValid(&next, &why)) {
        ProductSessionFailure(why);
        return false;
    }
    bool guestStandDown = false;
#if defined(LSS_UNIFIED_RUNTIME)
    if (!g_productSessionTestSeam && next.phase == LSS_SESSION_EDITABLE) {
        lss::runtime::VerifiedGameImage proof = {};
        const unsigned imgBase = (lss::runtime::GetVerifiedGameImage(&proof) && proof.image_base)
            ? proof.image_base : kImageBase;
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(imgBase, &party) &&
            party.hasParty && !party.localIsHost) {
            const bool guestMirroredAi = (next.global_mode == LSS_MODE_AI) &&
                ((next.slots[0].kind == LSS_SLOT_OPEN) != (next.slots[1].kind == LSS_SLOT_OPEN));
            guestStandDown = !guestMirroredAi;
        }
    }
#endif
    const bool changed = !g_productSessionStateSeen ||
        next.generation != g_productSessionGeneration ||
        next.freeze_generation != g_productSessionFreezeGeneration ||
        guestStandDown != g_guestEditableStandDown ||
        !g_productSessionStateGood;
    g_productSessionStateGood = true;
    g_guestEditableStandDown = guestStandDown;
    g_productSessionPresentationAi = (next.global_mode == LSS_MODE_AI) && !guestStandDown;
    g_productSessionFailure = "none";
    if (!changed) return true;
    g_productSessionState = next;
    g_productSessionStateSeen = true;
    g_productSessionGeneration = next.generation;
    g_productSessionFreezeGeneration = next.freeze_generation;
    if (!g_productSessionPresentationAi) {
        for (unsigned c = 0; c < kCompanionRows; ++c) {
            g_ai[c].kind = kAiKindOpen;
            g_ai[c].kindSaw = true;
            g_ai[c].kindSrc = "lss_session";
            lstrcpynA(g_ai[c].kindRaw, "OPEN", sizeof(g_ai[c].kindRaw));
        }
        g_aiRow = 0u;
        g_aiRowSet = true;
        g_aiRowSrc = "lss_session_mode_inactive";
        g_aiCustom = 0u;
        g_aiCustomSet = true;
        g_aiCustomSrc = "lss_session_mode_inactive";
    } else {
        bool anyCustom = false;
        unsigned origAiSlot = 1u;
        bool hasOrigAiSlot = false;
#if defined(LSS_UNIFIED_RUNTIME)
        if (!g_productSessionTestSeam && next.phase == LSS_SESSION_FROZEN &&
            next.slots[0].kind == LSS_SLOT_HUMAN) {
            lss::runtime::LastStandInterfaceProviderLease openLease;
            unsigned queriedSlot = 0xFFFFFFFFu;
            if (openLease.available() && openLease.providers().query_open_orig_ai_slot &&
                openLease.providers().query_open_orig_ai_slot(&queriedSlot) == 1 &&
                queriedSlot < kCompanionRows) {
                origAiSlot = queriedSlot;
                hasOrigAiSlot = true;
            }
        }
#endif
        const bool remapFrozenTwoHuman =
            (next.phase == LSS_SESSION_FROZEN && next.slots[0].kind == LSS_SLOT_HUMAN &&
             next.slots[1].kind != LSS_SLOT_HUMAN);
        for (unsigned c = 0; c < kCompanionRows; ++c) {
            const LssSessionSlotV1* slot = &next.slots[c];
            unsigned target = c;
            if (remapFrozenTwoHuman && hasOrigAiSlot && origAiSlot == 0u) {
                target = (c == 0u) ? 1u : 0u;
            }
            AiCompanionState* out = &g_ai[target];
            out->kind = ProductSlotKind(slot->kind);
            out->kindSaw = true;
            out->kindSrc = "lss_session";
            lstrcpynA(out->kindRaw, (slot->kind == LSS_SLOT_AI_CUSTOM) ? "AI_CUSTOM" :
                      (slot->kind == LSS_SLOT_AI_RANDOM) ? "AI_RANDOM" :
                      (slot->kind == LSS_SLOT_HUMAN) ? "HUMAN" :
                      (slot->kind == LSS_SLOT_OPEN) ? "OPEN" : "EMPTY",
                      sizeof(out->kindRaw));
            out->level = (slot->fields & LSS_SLOT_HAS_LEVEL) ? slot->level : kAiLevelDefault;
            out->levelSet = (slot->fields & LSS_SLOT_HAS_LEVEL) != 0u;
            out->levelSrc = out->levelSet ? "lss_session" : "lss_session_default";
            out->customHero = kHostHeroNone;
            out->customHeroSet = false;
            out->customHeroSrc = "lss_session_incomplete";
            if (slot->kind == LSS_SLOT_AI_CUSTOM && (slot->fields & LSS_SLOT_HAS_HERO)) {
                out->customHero = AiCustomHeroByName(slot->hero);
                out->customHeroSet = out->customHero != kHostHeroNone;
                out->customHeroSrc = out->customHeroSet ? "lss_session" : "lss_session_invalid";
                anyCustom = true;
            } else if (slot->kind == LSS_SLOT_AI_CUSTOM) anyCustom = true;
            out->heroId = (slot->kind == LSS_SLOT_AI_RANDOM) ? kAiHeroIdAuto : out->customHero;
            out->heroIdSet = slot->kind == LSS_SLOT_AI_RANDOM || out->customHeroSet;
            out->heroIdSaw = true;
            out->heroIdSrc = out->heroIdSet ? "lss_session" : "lss_session_incomplete";
            _snprintf(out->heroIdRaw, sizeof(out->heroIdRaw) - 1u, "%d", out->heroId);
            out->heroIdRaw[sizeof(out->heroIdRaw) - 1u] = '\0';
            out->customWargearCount = 0u;
            out->customWargearSet = false;
            out->customWargearSrc = "lss_session_incomplete";
            for (unsigned k = 0; k < kAiWargearCells; ++k) out->customWargear[k] = kAiWargearNoItem;
            if (slot->kind == LSS_SLOT_AI_CUSTOM && (slot->fields & LSS_SLOT_HAS_GEAR)) {
                out->customWargearCount = slot->gear_count;
                out->customWargearSet = true;
                out->customWargearSrc = "lss_session";
                for (unsigned k = 0; k < slot->gear_count; ++k)
                    out->customWargear[k] = (unsigned short)slot->gear[k];
            }
        }
        g_aiRow = 1u;
        g_aiRowSet = true;
        g_aiRowSrc = "lss_session";
        g_aiCustom = anyCustom ? 1u : 0u;
        g_aiCustomSet = true;
        g_aiCustomSrc = "lss_session";
    }
    Log("LOBBY_PARTY SESSION_REFRESH gen=%u freeze_gen=%u phase=%s start=%u mode=%u ai1=%s ai2=%s "
        "custom_complete=%u (the publisher consumes this coherent LSS session snapshot; EDITABLE is valid "
        "for lobby presentation, while frozen local snapshots require valid tuples)",
        next.generation, next.freeze_generation,
        (next.phase == LSS_SESSION_EDITABLE) ? "EDITABLE" : "FROZEN", next.start_kind,
        next.global_mode, AiKindToken((unsigned)g_ai[0].kind), AiKindToken((unsigned)g_ai[1].kind),
        (next.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ? 1u : 0u);
    return true;
}

bool TwoHumanOpenAiActiveCompanion(const LssSessionStateV1& s, unsigned* outComp) {
    if (outComp) *outComp = 1u;
    if (g_productSessionRequired == 0u || g_productSessionTestSeam ||
        !g_productSessionStateGood || s.global_mode != LSS_MODE_AI) {
        return false;
    }
    if (g_guestEditableStandDown && s.phase == LSS_SESSION_EDITABLE) {
        if (outComp) *outComp = 0u;
        return true;
    }
    if (!g_productSessionPresentationAi) {
        return false;
    }
    if (s.phase == LSS_SESSION_EDITABLE) {
        const bool open0 = (s.slots[0].kind == LSS_SLOT_OPEN);
        const bool open1 = (s.slots[1].kind == LSS_SLOT_OPEN);
        if (!open0 && !open1) return false;
        if (outComp) *outComp = open0 ? 1u : 0u;
        return true;
    }
    if (s.phase == LSS_SESSION_FROZEN && s.slots[0].kind == LSS_SLOT_HUMAN) {
        unsigned orig = 1u;
#if defined(LSS_UNIFIED_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease openLease;
        unsigned queriedSlot = 0xFFFFFFFFu;
        if (openLease.available() && openLease.providers().query_open_orig_ai_slot &&
            openLease.providers().query_open_orig_ai_slot(&queriedSlot) == 1 &&
            queriedSlot < kCompanionRows) {
            orig = queriedSlot;
        }
#endif
        if (outComp) *outComp = orig;
        return true;
    }
    return false;
}

bool ThreeHumanOpenAiActive(const LssSessionStateV1& s) {
    if (g_productSessionRequired == 0u || g_productSessionTestSeam ||
        !g_productSessionStateGood || s.global_mode != LSS_MODE_AI) {
        return false;
    }
    if (g_guestEditableStandDown && s.phase == LSS_SESSION_EDITABLE) {
        return true;
    }
    if (!g_productSessionPresentationAi) {
        return false;
    }
    if (s.phase == LSS_SESSION_EDITABLE) {
        return s.slots[0].kind == LSS_SLOT_OPEN && s.slots[1].kind == LSS_SLOT_OPEN;
    }
    if (s.phase == LSS_SESSION_FROZEN) {
        return s.slots[0].kind == LSS_SLOT_HUMAN && s.slots[1].kind == LSS_SLOT_HUMAN;
    }
    return false;
}

// Repeated hero art is valid when it is the exact art of a complete product
// CUSTOM slot. The names/slot ownership still distinguish the companions.
int ProductCustomPortraitHero(int companion, const char* portrait) {
    if (companion < 0 || (unsigned)companion >= kCompanionRows || !portrait ||
        g_productSessionRequired != 1u || g_productSessionConfigInvalid ||
        !g_productSessionStateGood || !g_productSessionPresentationAi ||
        g_productSessionState.global_mode != LSS_MODE_AI ||
        (g_productSessionState.validity & (LSS_SNAPSHOT_SELECTION_VALID |
            LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE)) !=
            (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
             LSS_SNAPSHOT_CUSTOM_COMPLETE)) return kHostHeroNone;
    if (g_productSessionState.phase == LSS_SESSION_EDITABLE) {
        if (g_productSessionState.start_kind != LSS_START_NONE) return kHostHeroNone;
    } else if (g_productSessionState.phase != LSS_SESSION_FROZEN ||
        g_productSessionState.start_kind != LSS_START_LOCAL ||
        g_productSessionState.generation != g_productSessionState.freeze_generation) {
        return kHostHeroNone;
    }
    const LssSessionSlotV1& slot = g_productSessionState.slots[companion];
    const unsigned fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                            LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    if (slot.kind != LSS_SLOT_AI_CUSTOM || (slot.fields & fields) != fields)
        return kHostHeroNone;
    const int hero = AiCustomHeroByName(slot.hero);
    const AiCompanionState& ai = g_ai[companion];
    const char* expected = AiCustomHeroPath(hero);
    if (hero == kHostHeroNone || !expected || !ai.kindSaw || ai.kind != kAiKindCustom ||
        !ai.customHeroSet || ai.customHero != hero || !ai.heroIdSet || ai.heroId != hero ||
        lstrcmpA(portrait, expected) != 0) return kHostHeroNone;
    return hero;
}

bool ProductRepeatedCustomPortraitAllowed(int leftCompanion, bool leftNativeHost,
                                          int rightCompanion, bool rightNativeHost,
                                          const char* portrait) {
    const int leftHero = ProductCustomPortraitHero(leftCompanion, portrait);
    const int rightHero = ProductCustomPortraitHero(rightCompanion, portrait);
    return (leftHero != kHostHeroNone && rightHero != kHostHeroNone && leftHero == rightHero) ||
        (leftHero != kHostHeroNone && rightCompanion < 0 && rightNativeHost) ||
        (rightHero != kHostHeroNone && leftCompanion < 0 && leftNativeHost);
}

// The product consumer's contract self-test drives the same validator and the same
// missing-provider refusal branch as a real lobby fill. It is exported to the offline
// self-test host only; it never installs a hook or touches an engine row.
bool ProductPresentationSelfTest(unsigned* detail);
int ProductSessionSelfTest(unsigned* detail) {
    if (!detail) return 0;
    *detail = 0u;
    LssSessionStateV1 state;
    ZeroMemory(&state, sizeof(state));
    state.abi_version = LSS_SESSION_STATE_ABI_V1;
    state.struct_size = (LssU32)sizeof(state);
    state.phase = LSS_SESSION_EDITABLE;
    state.start_kind = LSS_START_NONE;
    state.global_mode = LSS_MODE_AI;
    state.struct_size = (LssU32)sizeof(state);
    state.validity = LSS_SNAPSHOT_SELECTION_VALID;
    state.generation = 1u;
    state.slots[0].kind = LSS_SLOT_AI_RANDOM;
    state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    state.slots[0].level = 20u;
    state.slots[1].kind = LSS_SLOT_EMPTY;
    state.slots[1].fields = LSS_SLOT_HAS_KIND;
    const char* why = "none";
    if (!ProductSessionShapeValid(&state, &why)) { *detail = 1u; return 0; }
    state.slots[1].kind = LSS_SLOT_OPEN;
    if (!ProductSessionShapeValid(&state, &why) || ProductSlotKind(state.slots[1].kind) != kAiKindOpen) {
        *detail = 24u; return 0;
    }
    state.slots[1].fields |= LSS_SLOT_HAS_LEVEL;
    if (ProductSessionShapeValid(&state, &why)) { *detail = 25u; return 0; }
    state.slots[1].fields = LSS_SLOT_HAS_KIND;
    state.slots[1].kind = LSS_SLOT_EMPTY;
    if (state.slots[0].fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) {
        *detail = 2u; return 0;
    }

    state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    why = "none";
    if (!ProductSessionShapeValid(&state, &why)) { *detail = 3u; return 0; }

    // Copied product-snapshot shape only: ordinal0 is occupied; FFFF remains empty/invalid.
    {
        LssSessionStateV1 occupied = state;
        occupied.validity |= LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE;
        occupied.slots[0].fields |= LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        lstrcpynA(occupied.slots[0].hero, "farseer", sizeof(occupied.slots[0].hero));
        occupied.slots[0].gear_count = 1u;
        occupied.slots[0].gear[0] = 0u;
        why = "none";
        if (!ProductSessionShapeValid(&occupied, &why)) { *detail = 21u; return 0; }
        occupied.slots[0].gear[0] = kAiWargearNoItem;
        why = "none";
        if (ProductSessionShapeValid(&occupied, &why) || lstrcmpA(why, "slot_gear_invalid") != 0) {
            *detail = 22u; return 0;
        }
        occupied.slots[0].gear[0] = 0u;
        occupied.slots[0].fields &= ~LSS_SLOT_HAS_GEAR;
        why = "none";
        if (ProductSessionShapeValid(&occupied, &why) || lstrcmpA(why, "slot_gear_fields_mismatch") != 0) {
            *detail = 23u; return 0;
        }
    }

    state.phase = LSS_SESSION_FROZEN;
    state.start_kind = LSS_START_LOCAL;
    state.validity |= LSS_SNAPSHOT_TUPLE_VALID;
    why = "none";
    if (ProductSessionShapeValid(&state, &why) || lstrcmpA(why, "custom_snapshot_incomplete") != 0) {
        *detail = 4u; return 0;
    }
    state.slots[0].kind = LSS_SLOT_AI_RANDOM;
    why = "none";
    if (!ProductSessionShapeValid(&state, &why)) { *detail = 5u; return 0; }

    state.abi_version = LSS_SESSION_STATE_ABI_V1 + 1u;
    why = "none";
    if (ProductSessionShapeValid(&state, &why) || lstrcmpA(why, "provider_version_or_size") != 0) {
        *detail = 6u; return 0;
    }
    state.abi_version = LSS_SESSION_STATE_ABI_V1;
    state.struct_size = (LssU32)sizeof(state) - 1u;
    why = "none";
    if (ProductSessionShapeValid(&state, &why) || lstrcmpA(why, "provider_version_or_size") != 0) {
        *detail = 7u; return 0;
    }

    // Exercise the real refresh and presentation mapping with a local snapshot provider.
    // This seam is reachable only from the offline self-test; the installed consumer still
    // resolves the session provider DLL and its exact export in RefreshProductSession().
    AiCompanionState oldAi[kCompanionRows] = { g_ai[0], g_ai[1] };
    const unsigned oldRequired = g_productSessionRequired;
    const bool oldConfigInvalid = g_productSessionConfigInvalid;
    const char* oldConfigSrc = g_productSessionConfigSrc;
    const LssSessionStateV1 oldState = g_productSessionState;
    const bool oldSeen = g_productSessionStateSeen;
    const bool oldGood = g_productSessionStateGood;
    const bool oldPresentationAi = g_productSessionPresentationAi;
    const unsigned oldGeneration = g_productSessionGeneration;
    const unsigned oldFreezeGeneration = g_productSessionFreezeGeneration;
    const char* oldFailure = g_productSessionFailure;
    const unsigned oldAiRow = g_aiRow;
    const bool oldAiRowSet = g_aiRowSet;
    const char* oldAiRowSrc = g_aiRowSrc;
    const unsigned oldAiCustom = g_aiCustom;
    const bool oldAiCustomSet = g_aiCustomSet;
    const char* oldAiCustomSrc = g_aiCustomSrc;
    const bool oldSeam = g_productSessionTestSeam;
    const bool oldProviderPresent = g_productSessionTestProviderPresent;
    const bool oldQueryOk = g_productSessionTestQueryOk;
    const LssSessionStateV1 oldTestState = g_productSessionTestState;
    unsigned failure = 0u;

    g_productSessionRequired = 1u;
    g_productSessionConfigInvalid = false;
    g_productSessionConfigSrc = "selftest";
    g_productSessionTestSeam = true;
    g_productSessionTestProviderPresent = true;
    g_productSessionTestQueryOk = true;
    state.phase = LSS_SESSION_EDITABLE;
    state.start_kind = LSS_START_NONE;
    state.global_mode = LSS_MODE_AI;
    state.struct_size = (LssU32)sizeof(state);
    state.validity = LSS_SNAPSHOT_SELECTION_VALID;
    state.generation = 11u;
    state.freeze_generation = 0u;
    state.slots[0].kind = LSS_SLOT_AI_RANDOM;
    state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    state.slots[0].level = 20u;
    state.slots[1].kind = LSS_SLOT_EMPTY;
    state.slots[1].fields = LSS_SLOT_HAS_KIND;
    g_productSessionTestState = state;
    if (!RefreshProductSession() || !g_productSessionStateGood ||
        !g_productSessionPresentationAi || g_ai[0].kind != kAiKindRandom ||
        g_ai[0].level != 20u || g_ai[0].customHeroSet || g_ai[0].customWargearSet ||
        g_ai[0].heroId != kAiHeroIdAuto) failure = 8u;

    if (!failure) {
        state.generation = 12u;
        state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
        g_productSessionTestState = state;
        if (!RefreshProductSession() || !g_productSessionStateGood ||
            g_productSessionGeneration != 12u || g_ai[0].kind != kAiKindCustom ||
            g_ai[0].customHeroSet || g_ai[0].customWargearSet) failure = 9u;
    }

    if (!failure) {
        state.phase = LSS_SESSION_FROZEN;
        state.start_kind = LSS_START_LOCAL;
        state.generation = 13u;
        state.freeze_generation = 1u;
        state.validity |= LSS_SNAPSHOT_TUPLE_VALID;
        g_productSessionTestState = state;
        if (RefreshProductSession() || g_productSessionStateGood ||
            lstrcmpA(g_productSessionFailure, "custom_snapshot_incomplete") != 0) failure = 10u;
    }

    if (!failure) {
        state.slots[0].kind = LSS_SLOT_AI_RANDOM;
        state.generation = 14u;
        state.freeze_generation = 2u;
        g_productSessionTestState = state;
        if (!RefreshProductSession() || !g_productSessionStateGood ||
            g_productSessionGeneration != 14u || g_ai[0].kind != kAiKindRandom) failure = 11u;
    }

    if (!failure) {
        state.phase = LSS_SESSION_EDITABLE;
        state.start_kind = LSS_START_NONE;
        state.global_mode = LSS_MODE_SOLO;
        state.generation = 15u;
        state.freeze_generation = 2u;
        state.validity = LSS_SNAPSHOT_SELECTION_VALID;
        state.slots[0].kind = LSS_SLOT_EMPTY;
        state.slots[0].fields = LSS_SLOT_HAS_KIND;
        g_productSessionTestState = state;
        if (!RefreshProductSession() || g_productSessionPresentationAi || g_aiRow != 0u ||
            g_ai[0].kind != kAiKindOpen || g_productSessionGeneration != 15u) failure = 12u;
    }

    if (!failure) {
        state.phase = LSS_SESSION_FROZEN;
        state.start_kind = LSS_START_LOCAL;
        state.global_mode = LSS_MODE_AI;
        state.generation = 16u;
        state.freeze_generation = 3u;
        state.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
                         LSS_SNAPSHOT_CUSTOM_COMPLETE;
        state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
        state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                                LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        state.slots[0].level = 20u;
        state.slots[0].gear_count = 0u;
        lstrcpynA(state.slots[0].hero, "farseer", sizeof(state.slots[0].hero));
        g_productSessionTestState = state;
        if (!RefreshProductSession() || !g_productSessionStateGood ||
            !g_ai[0].customHeroSet || !g_ai[0].customWargearSet) failure = 13u;
    }

    if (!failure) {
        LssSessionStateV1 repeated = state;
        repeated.phase = LSS_SESSION_EDITABLE;
        repeated.start_kind = LSS_START_NONE;
        repeated.generation = 116u; repeated.freeze_generation = 0u;
        repeated.slots[1] = repeated.slots[0];
        g_productSessionTestState = repeated;
        const char* portrait = AiCustomHeroPath(AiCustomHeroByName("farseer"));
        if (!RefreshProductSession() ||
            !ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait) ||
            !ProductRepeatedCustomPortraitAllowed(-1, true, 0, false, portrait) ||
            !ProductRepeatedCustomPortraitAllowed(1, false, -1, true, portrait)) failure = 24u;
        if (ProductRepeatedCustomPortraitAllowed(-1, true, -1, true, portrait) ||
            ProductRepeatedCustomPortraitAllowed(0, false, -1, false, portrait) ||
            ProductRepeatedCustomPortraitAllowed(0, false, 1, false, kNeutralPortraitAsset))
            failure = failure ? failure : 25u;
        g_productSessionRequired = 0u;
        if (ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait))
            failure = failure ? failure : 26u;
        g_productSessionRequired = 1u;
        const int priorHeroId = g_ai[1].heroId;
        g_ai[1].heroId = kAiHeroIdInvalid;
        if (ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait))
            failure = failure ? failure : 27u;
        g_ai[1].heroId = priorHeroId;
        g_productSessionState.validity &= ~LSS_SNAPSHOT_CUSTOM_COMPLETE;
        if (ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait))
            failure = failure ? failure : 28u;
        g_productSessionState.validity = repeated.validity;
        const unsigned priorKind = g_productSessionState.slots[1].kind;
        g_productSessionState.slots[1].kind = LSS_SLOT_AI_RANDOM;
        if (ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait))
            failure = failure ? failure : 29u;
        g_productSessionState.slots[1].kind = priorKind;
        g_productSessionStateGood = false;
        if (ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait))
            failure = failure ? failure : 30u;
        g_productSessionStateGood = true;
        repeated.phase = LSS_SESSION_FROZEN; repeated.start_kind = LSS_START_LOCAL;
        repeated.generation = repeated.freeze_generation = 117u;
        g_productSessionTestState = repeated;
        if (!RefreshProductSession() ||
            !ProductRepeatedCustomPortraitAllowed(0, false, 1, false, portrait) ||
            !ProductRepeatedCustomPortraitAllowed(-1, true, 0, false, portrait))
            failure = failure ? failure : 31u;
    }

    if (!failure) {
        state.abi_version = LSS_SESSION_STATE_ABI_V1 + 1u;
        state.generation = 17u;
        g_productSessionTestState = state;
        if (RefreshProductSession() || g_productSessionStateGood ||
            lstrcmpA(g_productSessionFailure, "provider_version_or_size") != 0) failure = 14u;
    }
    if (!failure) {
        g_productSessionTestProviderPresent = false;
        if (RefreshProductSession() || g_productSessionStateGood ||
            lstrcmpA(g_productSessionFailure, "provider_missing") != 0) failure = 15u;
    }

    g_productSessionRequired = oldRequired;
    g_productSessionConfigInvalid = oldConfigInvalid;
    g_productSessionConfigSrc = oldConfigSrc;
    g_productSessionState = oldState;
    g_productSessionStateSeen = oldSeen;
    g_productSessionStateGood = oldGood;
    g_productSessionPresentationAi = oldPresentationAi;
    g_productSessionGeneration = oldGeneration;
    g_productSessionFreezeGeneration = oldFreezeGeneration;
    g_productSessionFailure = oldFailure;
    g_aiRow = oldAiRow; g_aiRowSet = oldAiRowSet; g_aiRowSrc = oldAiRowSrc;
    g_aiCustom = oldAiCustom; g_aiCustomSet = oldAiCustomSet; g_aiCustomSrc = oldAiCustomSrc;
    for (unsigned c = 0; c < kCompanionRows; ++c) g_ai[c] = oldAi[c];
    g_productSessionTestSeam = oldSeam;
    g_productSessionTestProviderPresent = oldProviderPresent;
    g_productSessionTestQueryOk = oldQueryOk;
    g_productSessionTestState = oldTestState;
    if (failure) { *detail = failure; return 0; }
    return ProductPresentationSelfTest(detail) ? 1 : 0;
}

// THE PER-COMPANION REFUSAL of that write, for THIS update: `-1` for a companion this update drew
// its configured art for (and for one that is simply not configured - the normal AI_RANDOM state),
// otherwise the index of the reason in `kAiCustomRefusals`. It is why a refusal here is a branch
// the log NAMES rather than a silently skipped row: "the portrait was not drawn" and "there was no
// portrait to draw" are different facts and the case log must be able to tell them apart.
const char* const kAiCustomRefusals[] = {
    "ai_custom_hero_no_art",        // configured, but the table carries no art for that index
    "ai_custom_hero_not_steerable", // the stored index is outside the steerable roster
    "ai_custom_hero_conflict",      // both concrete, but DIFFERENT engine roster indexes
    "ai_custom_hero_auto",          // the token is concrete, `ai<N>.hero=auto` (a draw, not an id)
    "ai_custom_hero_unset",         // the token is concrete, `ai<N>.hero=none` - or the key absent
    "ai_custom_hero_id_invalid",    // the token is concrete, `ai<N>.hero` is not none/auto/0..7
    // --- THE PER-SLOT KIND's own refusals. Each one is a state of ONE SLOT, and each
    // one is the reason the slot's DECLARED mode was not honoured - never a reason to fill the slot
    // as something nobody declared.
    "ai_custom_enabler_off",        // the slot declares AI_CUSTOM and `aicustom=0`/absent: no
                                    // portrait, the row keeps the neutral avatar, the declaration
                                    // is NOT degraded into AI_RANDOM and the remedy is named
    "config_kind_custom_no_hero",   // the slot declares AI_CUSTOM with no concrete `custom.hero`:
                                    // no identity to show, so the presentation is Unconfigured
    "config_kind_key_conflict",     // the slot declares AI_RANDOM beside a concrete identity
                                    // promise (`custom.hero` / an explicit `ai<N>.hero`): the slot
                                    // behaves as AI_RANDOM and the promise is refused
    "config_kind_inert",            // the slot's kind is present but UNREADABLE: the slot is INERT
                                    // and this is the write-level name for it (the LOAD-level name
                                    // is the parse one: `config_kind_unknown`,
                                    // `config_kind_not_slot`, `config_malformed`)
};
const unsigned kAiCustomRefusalCount =
    (unsigned)(sizeof(kAiCustomRefusals) / sizeof(kAiCustomRefusals[0]));
// Named constants identify the four refusal cases returned by this rule.
const unsigned kAiCustomReasonConflict   = 3u;
const unsigned kAiCustomReasonAuto       = 4u;
const unsigned kAiCustomReasonUnset      = 5u;
const unsigned kAiCustomReasonIdInvalid  = 6u;
// ... and the four the PER-SLOT KIND adds, one per condition of §2.2/§2.3(4)/§4 of the design. They
// are APPENDED (the six above keep their own numbers, which the static verifier pins as literals).
const unsigned kAiCustomReasonEnablerOff   = 7u;
const unsigned kAiCustomReasonKindNoHero   = 8u;
const unsigned kAiCustomReasonKindConflict = 9u;
const unsigned kAiCustomReasonKindInert    = 10u;
// THE COHERENCE RULE ('ONE AUTHORITATIVE HERO KEY'), applied to ONE companion. The two keys of
// the SAME store are resolved to ONE engine roster index - `ai<N>.custom.hero` (the TOKEN the
// lobby draws) through the hero catalogue, `ai<N>.hero` (the ID the match spawns) numerically -
// and the configured portrait may be drawn only when they name the SAME index. This is the whole
// slice: the lobby's promise and the match's answer become one decision, and a disagreement fails
// CLOSED (nothing concrete is drawn) instead of publishing a portrait of a hero that never walks
// onto the map.
//
// Returns 0 when the two AGREE, otherwise the 1-based index of the refusal in
// `kAiCustomRefusals`. FOUR distinct conditions, each with its OWN name so a log says what was
// wrong, and each naming both sides in the line it is reported on (`hero1`/`idx1` for the token's
// index, `id1` for the match's):
//   * `ai_custom_hero_conflict`   - both concrete, different roster indexes;
//   * `ai_custom_hero_auto`       - the token is concrete but the match would DRAW its id at
//                                   commit time, so no agreement is possible before the match;
//   * `ai_custom_hero_unset`      - the match writes no id at all (`none`, or the key absent);
//   * `ai_custom_hero_id_invalid` - the value is not one of the three forms the match's own reader
//                                   accepts, so neither side can call it concrete.
//
// IT READS `g_ai[companion]` AND NOTHING ELSE: no engine call, no engine address, no allocation
// and no other module's state - the same "no new source of truth" discipline the rest of this
// section follows. The two arguments are the companion's record and the TOKEN's own index, and a
// token outside the roster is NOT a coherence question (the caller's own `not_steerable` branch
// owns it), so this answers 0 for it.
unsigned AiCustomCoherenceReason(unsigned companion, int heroIndex) {
    if (companion >= kCompanionRows) return 0u;
    if (heroIndex < 0 || (unsigned)heroIndex >= kAiCustomHeroCount) return 0u;
    const AiCompanionState& s = g_ai[companion];
    if (s.heroId == kAiHeroIdAuto) return kAiCustomReasonAuto;
    if (s.heroId == kAiHeroIdInvalid) return kAiCustomReasonIdInvalid;
    if (s.heroId == kAiHeroIdUnset) return kAiCustomReasonUnset;
    if (s.heroId != heroIndex) return kAiCustomReasonConflict;
    return 0u;
}

// --- THE PRECEDENCE, AS ONE FUNCTION (`ai<N>.kind` against the legacy derivation) -------------
//
// Without a kind declaration, derive AI_CUSTOM only for enabled, concrete,
// coherent hero configuration; otherwise retain neutral AI_RANDOM.
//
// ... and the third line is the fail-closed direction the design chose: a PRESENT but unreadable
// kind makes the slot INERT. It is returned as-is (never mapped to AI_RANDOM, never derived), and
// every caller must handle it: the lobby fill refuses the whole update by the parse name, and the
// portrait path draws nothing.
//
// IT READS `g_ai[companion]`, `g_aiCustom` AND NOTHING ELSE - no engine call, no engine address, no
// other module's state (the same "no new source of truth" discipline the rest of this section
// follows). The legacy branch is a literal restatement of the plan's own shipped gate, so the two
// cannot drift without the self-test's "the derived kind IS the drawn portrait" cases failing.
int AiEffectiveKind(unsigned companion) {
    if (companion >= kCompanionRows) return kAiKindAbsent;
    const AiCompanionState& s = g_ai[companion];
    if (s.kindSaw) return s.kind;
    if (g_aiCustom != 0u && s.customHeroSet && s.customHero != kHostHeroNone &&
        AiCustomCoherenceReason(companion, s.customHero) == 0u) return kAiKindCustom;
    return kAiKindRandom;
}
// WHICH RULE PRODUCED THAT ANSWER, for the install log: the store's own source string when the key
// was there, and the DERIVATION's own name when it was not - so a case's log says "this slot was
// AI_CUSTOM because the legacy rule said so", which is exactly the fact a compatibility regression
// would hide.
const char* AiKindSource(unsigned companion) {
    if (companion >= kCompanionRows) return "no_such_companion";
    const AiCompanionState& s = g_ai[companion];
    if (s.kindSaw) return s.kindSrc;
    return (AiEffectiveKind(companion) == kAiKindCustom) ? "derived_legacy_custom"
                                                         : "derived_legacy_random";
}
// THE PER-COMPANION KIND VERDICT for THIS update, in the module's own `0 = nothing to refuse`
// shape: `0` when the slot's declared kind is one this update may draw for, else the 1-based index
// of the reason in `kAiCustomRefusals`. It is the ONE place the kind decides the LOBBY-side write,
// so a declared AI_CUSTOM with the enabler off, a declared AI_CUSTOM with nothing configured, a
// declared AI_RANDOM beside a concrete promise and an INERT declaration are four NAMED states
// rather than four silent skips.
//
// An absent kind is already resolved by AiEffectiveKind; this function does
// not override the derived branch or its coherence refusals.
unsigned AiKindWriteVerdict(unsigned companion) {
    if (companion >= kCompanionRows) return 0u;
    const AiCompanionState& s = g_ai[companion];
    if (!s.kindSaw) return 0u;                       // the legacy derivation: the plan's own gate
    const int kind = AiEffectiveKind(companion);
    if (AiKindIsInert(kind)) return kAiCustomReasonKindInert;
    // OPEN and HUMAN rows are left entirely alone before portrait resolution.
    if (!AiKindIsAi(kind)) return 0u;
    if (kind == kAiKindCustom) {
        if (g_aiCustom == 0u) return kAiCustomReasonEnablerOff;
        if (!(s.customHeroSet && s.customHero != kHostHeroNone))
            return kAiCustomReasonKindNoHero;
        return 0u;                                   // ... the coherence rule still decides the rest
    }
    // AI_RANDOM: the concrete promise is the contradiction. `custom.hero` is LOBBY state and an
    // explicit `ai<N>.hero` is MATCH state, so both are read here - this module owns neither key's
    // value, only the statement that they cannot both be declared beside "the engine rolls it".
    if (s.customHeroSet && s.customHero != kHostHeroNone) return kAiCustomReasonKindConflict;
    if (s.heroIdSet && s.heroId >= 0) return kAiCustomReasonKindConflict;
    return 0u;
}
// --- Per-row OPEN/HUMAN skip --------------------------------------------
//
// A row declared OPEN or HUMAN is not an AI companion. Skip that row while
// allowing independently eligible companion rows to be planned.
//
// Leaving the native name and portrait pair untouched preserves its own
// placeholder or human presentation.
//
// Unreadable kind declarations refuse the whole update. Missing declarations
// use compatible derivation; an out-of-range companion index is not skipped
// here and remains subject to structural guards.
//
// `outWhy` is the row's own refusal NAME, and it is the SAME string the log prints for the row
// (`ai_row_slot_not_ai`: "this row is not an AI companion's"), so the line and the decision cannot
// drift into two vocabularies for one fact.
bool AiKindRowSkip(unsigned companion, const char** outWhy) {
    if (outWhy) *outWhy = 0;
    if (companion >= kCompanionRows) return false;   // no such slot: no declaration, never a skip
    if (!g_ai[companion].kindSaw) return false;      // no declaration: today's behaviour, untouched
    const int kind = AiEffectiveKind(companion);
    // ... ONLY the two kinds that ARE real declarations of "not an AI companion of mine". An INERT
    // value is not one of them, and this comparison is deliberately spelled with the two constants
    // rather than as `!AiKindIsAi(kind)` so that a later kind cannot be skipped by accident.
    if (kind == kAiKindOpen || kind == kAiKindHuman) {
        if (outWhy) *outWhy = "ai_row_slot_not_ai";
        return true;
    }
    return false;
}
// The whole-update verdict identifies an unreadable slot declaration or zero
// when both slots may be filled. OPEN and HUMAN rows are skipped separately;
// an INERT declaration refuses all writes and identifies its own slot.
const char* AiKindFillRefusal(unsigned companion, unsigned* outSlot) {
    if (outSlot) *outSlot = 0u;
    if (companion >= kCompanionRows) return 0;
    if (!g_ai[companion].kindSaw) return 0;          // no declaration: today's behaviour, untouched
    const int kind = AiEffectiveKind(companion);
    if (AiKindIsInert(kind)) {
        if (outSlot) *outSlot = companion;
        return AiKindRefusalName(kind);
    }
    return 0;
}
// Report portrait decisions when the enabler is on or a kind was declared,
// including named refusals.
bool AiKindSurfaceActive() {
    if (g_aiCustom != 0u) return true;
    for (unsigned c = 0; c < kCompanionRows; ++c) if (g_ai[c].kindSaw) return true;
    return false;
}
// ... and the bounded buffer the per-companion verdicts are joined into for the log line: two
// companions, one reason name each (the longest is 30 characters) plus `N:` and a separator.
const unsigned kAiCustomMapMax = 96u;
// THE FORMATTED LEVEL TEXT, per companion, in the ENGINE's own units: produced once per update
// that needs it, by the engine's own formatter, into a buffer this module owns. `g_aiLevelUnits`
// is 0 for a companion whose text the formatter did not produce (the row's `+0x20` is then left
// EXACTLY as the engine wrote it), and `g_aiLevelA` is the ASCII readback the log states.
wchar_t  g_aiLevelW[kCompanionRows][kLevelFormatCap];
char     g_aiLevelA[kCompanionRows][kMaxLevelTextUnits + 1u];
unsigned g_aiLevelUnits[kCompanionRows] = { 0u, 0u };
unsigned g_aiLevelNoSource = 0u;   // updates whose formatter produced nothing for a companion
// The art a companion's RECORD resolves to, or the literal `(none)` for the log: a companion with
// no configured hero, and one whose record holds a value outside the steerable roster, are the
// same ANSWER here and a different FACT everywhere else (`ai_custom=[...]` names which one it was).
const char* AiCustomArtOrNone(unsigned companion) {
    if (companion >= kCompanionRows) return "(none)";
    const char* p = AiCustomHeroPath(g_ai[companion].customHero);
    return p ? p : "(none)";
}
// THE MATCH-SIDE IDENTITY as the log states it BESIDE the token: the value the store carried,
// spelled the way the store spelled it (`none` / `auto` / the decimal id), or the state's own name
// where the store said nothing usable at all (`(absent)` for a key that is not there,
// `(invalid:"<raw>")` for one that is). It is what makes "the two keys disagreed" a fact a reader
// can check on the line rather than an inference from the refusal's name alone. Bounded in both
// directions like every other field this module prints.
void AiHeroIdLogText(unsigned companion, char* out, unsigned cap) {
    if (cap == 0u) return;
    out[0] = '\0';
    if (companion >= kCompanionRows) { lstrcpynA(out, "(none)", cap); return; }
    const AiCompanionState& s = g_ai[companion];
    if (!s.heroIdSaw) { lstrcpynA(out, "(absent)", cap); return; }
    if (!s.heroIdSet) {
        char piece[64];
        _snprintf(piece, sizeof(piece) - 1u, "(invalid:\"%s\")", s.heroIdRaw);
        piece[sizeof(piece) - 1u] = '\0';
        lstrcpynA(out, piece, cap);
        return;
    }
    if (s.heroId == kAiHeroIdUnset) { lstrcpynA(out, "none", cap); return; }
    if (s.heroId == kAiHeroIdAuto) { lstrcpynA(out, "auto", cap); return; }
    _snprintf(out, cap - 1u, "%d", s.heroId);
    out[cap - 1u] = '\0';
}
// THE MODE VOCABULARY (directive 17's compositional model). The mode is an INPUT here, not
// something this file stores: the slot/mode composition belongs to the profile layer (directive
// 4), so the identity layer is told which mode a companion is in and answers for the two modes it
// owns.
enum AiSlotMode { kAiSlotOpen = 0, kAiSlotHuman = 1, kAiSlotCustom = 2, kAiSlotRandom = 3 };
// HOW A ROW IS PRESENTED. `GenericRandom` is directive 11.7's neutral presentation - it carries
// NO identity, and `kAiPresentationUnconfigured` is the honest third state of an AI_CUSTOM
// companion whose hero the host has not chosen yet (no identity may be invented for it, and
// directive 11.4 forbids presenting a concrete AI_CUSTOM as generic).
enum AiPresentation {
    kAiPresentationUnconfigured    = 0,
    kAiPresentationConcreteIdentity = 1,
    kAiPresentationGenericRandom   = 2
};
// WHERE A WARGEAR VALUE COMES FROM. `NeutralPlaceholder` is directive 11.8's lobby placeholder:
// it is presentation only, it "must not be treated as actual simulation wargear", and the view's
// `authoritative` flag is false whenever it applies.
enum AiWargearState {
    kAiWargearNone               = 0,
    kAiWargearDefaultCompatible  = 1,   // 11.3's default: the vanilla loadout for identity+level
    kAiWargearConfigured         = 2,   // the persisted `ai<N>.custom.wargear` list
    kAiWargearNeutralPlaceholder = 3    // 11.8: a placeholder, never gameplay state
};
// THE LOBBY VIEW: what the Find a Game row may show for one companion. For AI_RANDOM its
// identity fields are FALSE/empty by construction (11.7/11.8), and `authoritative` says whether
// the values are gameplay state at all.
struct AiLobbyView {
    unsigned    companion;
    int         mode;
    bool        identityKnown;
    int         hero;
    const char* portrait;
    unsigned    level;
    bool        levelFromConfig;
    int         wargear;
    const unsigned short* wargearIds;
    unsigned    wargearCount;
    int         presentation;
    bool        authoritative;
};
// THE RESOLVED MATCH IDENTITY - a DIFFERENT value from the lobby view (directive 11.9/11.11).
// For AI_RANDOM it is produced by the match's own roll, which arrives as an ARGUMENT: it is not
// read from this file and it is never written back to it (11.6). The type is separate on purpose,
// so the generic lobby presentation cannot become the match identity by assignment.
struct AiMatchIdentity {
    unsigned    companion;
    int         mode;
    int         hero;
    unsigned    level;
    int         wargear;
    unsigned short wargearIds[kAiWargearCells];
    unsigned    wargearCount;
    const char* source;      // "ai_custom_config" or "random_roll" - never a rolled identity's file
};

// ===========================================================================
// 2. tiny helpers (the project's own discipline: never read an address whose
//    mapping has not been verified)
// ===========================================================================
bool PageCovers(unsigned va, unsigned len) {
    if (va == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    return ((const unsigned char*)va + len) <= ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

// A destination this module is about to hand to an engine writer: readable is not
// enough, the string object's own three words are going to be stored into.
bool PageWritable(unsigned va, unsigned len) {
    if (va == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    return ((const unsigned char*)va + len) <= ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

// An address this module is about to CALL (the engine's own formatter, through the import slot
// the engine's own DATA arm reads): it must be readable AND executable, so a slot that resolves
// to data - or to nothing - is a refusal rather than a call into the dark.
bool PageExecutable(unsigned va, unsigned len) {
    if (va == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                         PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    return ((const unsigned char*)va + len) <= ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

// The length of a wide string this module produced or read, in UNITS (the synthetic section's own
// `WideLen` is the same three-line measurement; this one is reachable from the fill).
unsigned WideUnits(const wchar_t* s) {
    unsigned n = 0u;
    if (s == 0) return 0u;
    while (s[n]) ++n;
    return n;
}

bool ReadU32(unsigned va, unsigned* out) {
    if (!PageCovers(va, 4u)) return false;
    *out = *(const unsigned*)va;
    return true;
}

bool ReadU8(unsigned va, unsigned char* out) {
    if (!PageCovers(va, 1u)) return false;
    *out = *(const unsigned char*)va;
    return true;
}

// THE CAPACITY A DUMP OF `len` BYTES NEEDS, spelled ONCE. Two hex characters per byte, one
// separator between them and the terminator - so `3 * len + 1`, and NEVER less. A buffer one byte
// short does not fail loudly, it silently drops the LAST byte of the window: case `bm4pe2c`'s
// abort line read `read=[E9 6E 08 88 ]`, four of the five bytes it had just read, with the fifth
// slot empty. Every buffer this file hands to `HexLine`/`BytesHex` is declared with this macro,
// and the self-test's width probes MEASURE the printed width of every length the module dumps
// against it, instead of trusting the arithmetic.
#define VP_HEX_CAP(len) ((len) * 3u + 1u)

// The width rule, in ONE place: two characters per byte, and a byte that cannot fit is never
// written half-way. Returns the new length - unchanged when the buffer cannot take the byte.
unsigned HexPut(unsigned char b, char* out, unsigned n, unsigned cap) {
    if (n + 3u > cap) return n;                 // two characters plus the NUL
    const char* hex = "0123456789ABCDEF";
    out[n++] = hex[(b >> 4) & 0xF];
    out[n++] = hex[b & 0xF];
    return n;
}

// Hex for bytes this module already HOLDS (a pinned window's original bytes), so that a refusal's
// `read=[...]` and `want=[...]` are produced by the same rule and print the same width - a
// hand-written `want` literal is exactly how one half of that line came to be four bytes long.
void BytesHex(const unsigned char* bytes, unsigned len, char* out, unsigned cap) {
    unsigned n = 0;
    if (!out || cap == 0u) return;
    if (!bytes) len = 0u;
    for (unsigned i = 0; i < len; ++i) {
        const unsigned w = HexPut(bytes[i], out, n, cap);
        if (w == n) break;                      // the buffer is full - never a partial byte
        n = w;
        if (i + 1u < len) {
            if (n + 1u >= cap) break;
            out[n++] = ' ';
        }
    }
    out[n] = '\0';
}

// The same rule over process memory, byte by byte, through the page guard. A byte that cannot be
// read is two characters (`??`), not a hole.
void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
    unsigned n = 0;
    if (!out || cap == 0u) return;
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) {
            if (n + 3u > cap) break;            // `??` is two characters, like a byte
            out[n++] = '?'; out[n++] = '?';
        } else {
            const unsigned w = HexPut(b, out, n, cap);
            if (w == n) break;                  // the buffer is full - never a partial byte
            n = w;
        }
        if (i + 1u < len) {
            if (n + 1u >= cap) break;
            out[n++] = ' ';
        }
    }
    out[n] = '\0';
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) return false;
        if (b != want[i]) return false;
    }
    return true;
}

// The string object's own three words. Read only through the page guard.
struct StrWords { unsigned begin; unsigned end; unsigned cap; };

bool ReadStrWords(unsigned objVa, StrWords* out) {
    out->begin = 0; out->end = 0; out->cap = 0;
    if (!PageCovers(objVa, kStrWordsSize)) return false;
    out->begin = *(const unsigned*)(ULONG_PTR)objVa;
    out->end   = *(const unsigned*)(ULONG_PTR)(objVa + 4u);
    out->cap   = *(const unsigned*)(ULONG_PTR)(objVa + 8u);
    return true;
}

// Why a text field was refused, so a refusal names the exact reason.
enum TextVerdict {
    kTextOk = 0,
    kTextWordsUnreadable,
    kTextBeginNull,
    kTextOrder,
    kTextOddBytes,
    kTextEmpty,
    kTextTooLong,
    kTextUnreadable,
    kTextUnterminated,
    kTextCapInconsistent
};

const char* TextVerdictName(int v) {
    switch (v) {
    case kTextOk:              return "ok";
    case kTextWordsUnreadable: return "words_unreadable";
    case kTextBeginNull:       return "begin_null";
    case kTextOrder:           return "end_before_begin";
    case kTextOddBytes:        return "odd_byte_length";
    case kTextEmpty:           return "empty";
    case kTextTooLong:         return "too_long";
    case kTextUnreadable:      return "buffer_unreadable";
    case kTextUnterminated:    return "not_terminated";
    case kTextCapInconsistent: return "cap_before_end";
    default:                   return "unknown";
    }
}

// A WIDE name, validated the way the engine's own readers use it: FUN_00419E80 runs
// the wide strlen over `begin`, and the publisher does the same through 0x687990. The
// guard therefore requires the terminator to be INSIDE the object's own buffer - the
// engine's assumption, checked instead of assumed.
int CheckWideText(const StrWords& w, unsigned* unitsOut) {
    if (unitsOut) *unitsOut = 0u;
    if (w.begin == 0u) return kTextBeginNull;
    if (w.end < w.begin) return kTextOrder;
    if (w.cap < w.end) return kTextCapInconsistent;
    const unsigned bytes = w.end - w.begin;
    if ((bytes & 1u) != 0u) return kTextOddBytes;
    const unsigned units = bytes >> 1u;
    if (units == 0u) return kTextEmpty;
    if (units > kMaxNameUnits) return kTextTooLong;
    if (!PageCovers(w.begin, bytes + 2u)) return kTextUnreadable;
    if (*(const wchar_t*)(ULONG_PTR)(w.begin + bytes) != L'\0') return kTextUnterminated;
    if (unitsOut) *unitsOut = units;
    return kTextOk;
}

// A NARROW text field (the portrait path). Same discipline, byte units.
int CheckNarrowText(const StrWords& w, unsigned* charsOut) {
    if (charsOut) *charsOut = 0u;
    if (w.begin == 0u) return kTextBeginNull;
    if (w.end < w.begin) return kTextOrder;
    if (w.cap < w.end) return kTextCapInconsistent;
    const unsigned bytes = w.end - w.begin;
    if (bytes == 0u) return kTextEmpty;
    if (bytes > kMaxPortraitChars) return kTextTooLong;
    if (!PageCovers(w.begin, bytes + 1u)) return kTextUnreadable;
    if (*(const char*)(ULONG_PTR)(w.begin + bytes) != '\0') return kTextUnterminated;
    if (charsOut) *charsOut = bytes;
    return kTextOk;
}

// A bounded ASCII rendering of a wide buffer, for the log only.
void WideToAscii(const wchar_t* src, unsigned units, char* out, unsigned cap) {
    unsigned n = 0;
    for (unsigned i = 0; i < units && n + 1u < cap; ++i) {
        const wchar_t c = src[i];
        out[n++] = (c >= 32 && c < 127) ? (char)c : '.';
    }
    out[n] = '\0';
}

void NarrowToAscii(const char* src, unsigned chars, char* out, unsigned cap) {
    unsigned n = 0;
    for (unsigned i = 0; i < chars && n + 1u < cap; ++i) {
        const unsigned char c = (unsigned char)src[i];
        out[n++] = (c >= 32 && c < 127) ? (char)c : '.';
    }
    out[n] = '\0';
}

// ===========================================================================
// 2b. THE CAPTURE HELPERS: read one text field of the engine's own row into a
//     module-owned buffer, or REPORT that it could not be read
// ===========================================================================
// The whole module's rule for a string field is "verify, then copy, never rebuild": the
// row's field is a three-word `{begin,end,cap}` object, `CheckWideText`/`CheckNarrowText`
// prove that object's own words, the terminator and the bound (so the engine's readers and
// this module agree about what the string is), and only then are the bytes copied. A field
// that fails ANY of that is not captured - the caller records it and leaves the field
// alone - and the verdict NAME is what the log prints, so a missing wargear cell is
// distinguishable from an unreadable one.
//
// BOTH helpers return the check's `TextVerdict` and never write a partial value: `unitsOut`
// and `charsOut` stay 0 unless the whole copy succeeded.
int CaptureWideField(unsigned fieldVa, wchar_t* dst, unsigned dstCapUnits,
                     unsigned* unitsOut, const char** verdictName) {
    if (unitsOut) *unitsOut = 0u;
    if (verdictName) *verdictName = TextVerdictName(kTextOk);
    StrWords w;
    if (!ReadStrWords(fieldVa, &w)) {
        if (verdictName) *verdictName = TextVerdictName(kTextWordsUnreadable);
        return kTextWordsUnreadable;
    }
    unsigned units = 0;
    const int v = CheckWideText(w, &units);
    if (verdictName) *verdictName = TextVerdictName(v);
    if (v != kTextOk) return v;
    if (units > dstCapUnits) {
        if (verdictName) *verdictName = TextVerdictName(kTextTooLong);
        return kTextTooLong;
    }
    for (unsigned i = 0; i < units; ++i) dst[i] = ((const wchar_t*)(ULONG_PTR)w.begin)[i];
    dst[units] = L'\0';
    if (unitsOut) *unitsOut = units;
    return kTextOk;
}

int CaptureNarrowField(unsigned fieldVa, char* dst, unsigned dstCapChars,
                       unsigned* charsOut, const char** verdictName) {
    if (charsOut) *charsOut = 0u;
    if (verdictName) *verdictName = TextVerdictName(kTextOk);
    StrWords w;
    if (!ReadStrWords(fieldVa, &w)) {
        if (verdictName) *verdictName = TextVerdictName(kTextWordsUnreadable);
        return kTextWordsUnreadable;
    }
    unsigned chars = 0;
    const int v = CheckNarrowText(w, &chars);
    if (verdictName) *verdictName = TextVerdictName(v);
    if (v != kTextOk) return v;
    if (chars > dstCapChars) {
        if (verdictName) *verdictName = TextVerdictName(kTextTooLong);
        return kTextTooLong;
    }
    for (unsigned i = 0; i < chars; ++i) dst[i] = *(const char*)(ULONG_PTR)(w.begin + i);
    dst[chars] = '\0';
    if (charsOut) *charsOut = chars;
    return kTextOk;
}

// ===========================================================================
// 3. logging (plain text; the module's OWN directory is the one Steam path it may use)
// ===========================================================================
char g_logPath[MAX_PATH];
bool g_logged = false;
unsigned g_logOwnDirSteam = 0u;   // the ONE acceptance below fired for the path this module armed

// A Steam-shaped log path is allowed only under the module directory.
// Refuse other Steam paths before creating or arming the log.
//
// TRUE when `cand` IS `selfDir` or lies UNDER it.  Case-insensitive (`lstrcmpiA` - the call the walk
// itself makes) and WHOLE-COMPONENT: the shared prefix must end at a separator, so a sibling whose
// name merely begins with the directory (`...\modulesX` against `...\modules`) is NOT inside it.
// Either argument may carry a trailing separator; neither has to.
bool UnderSelfDir(const char* cand, const char* selfDir) {
    if (!cand || !cand[0] || !selfDir || !selfDir[0]) return false;
    unsigned n = (unsigned)lstrlenA(selfDir);
    while (n > 1u && (selfDir[n - 1u] == '\\' || selfDir[n - 1u] == '/')) n--;
    if (n + 1u > MAX_PATH) return false;
    if ((unsigned)lstrlenA(cand) < n) return false;
    char head[MAX_PATH];
    char want[MAX_PATH];
    for (unsigned i = 0; i < n; ++i) { head[i] = cand[i]; want[i] = selfDir[i]; }
    head[n] = '\0';
    want[n] = '\0';
    if (lstrcmpiA(head, want) != 0) return false;
    return cand[n] == '\0' || cand[n] == '\\' || cand[n] == '/';
}

void LogInit() {
#if defined(LSS_UNIFIED_RUNTIME)
    return; // optional output is owned by the common diagnostics sink
#else
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&LogInit, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return;
    char* slash = dll;
    for (char* p = dll; *p; ++p) if (*p == '\\') slash = p;
    *slash = '\0';
    for (const char* p = dll; *p; ++p) {
        if (p[0] != '\\') continue;
        // THE COMPARISON IS ON THE COMPONENT, NOT ON THE REMAINDER OF THE PATH: a `lstrcmpiA`
        // compares WHOLE strings, so comparing `p` itself - which runs on to the end of the path -
        // could only ever answer "equal" for a component that is the LAST one AND still carries its
        // trailing separator, which the truncation above removes: the guard was therefore dead code
        // for every path the OS returns. `comp` is the component at `p` WITH its separator, terminated
        // there, compared with the same two literals and the same `== 0` polarity - the rule asked at
        // every depth and case-insensitively.
        char comp[32];
        unsigned n = 1u;
        comp[0] = '\\';
        while (p[n] && p[n] != '\\' && n < sizeof(comp) - 2u) { comp[n] = p[n]; ++n; }
        comp[n] = '\\';
        comp[n + 1u] = '\0';
        if (lstrcmpiA(comp, "\\steamapps\\") == 0 || lstrcmpiA(comp, "\\steam\\") == 0) {
            // Refuse Steam paths outside the module directory before creating
            // or arming the log path.
            if (!UnderSelfDir(dll, dll)) return;
            g_logOwnDirSteam = 1u;   // NAMED, never silent: a reader can see WHY it was accepted
        }
    }
    wsprintfA(g_logPath, "%s\\lobby_party_logs", dll);
    CreateDirectoryA(g_logPath, 0);
    char file[MAX_PATH];
    wsprintfA(file, "%s\\lobby_party-%lu.log", g_logPath, (unsigned long)GetCurrentProcessId());
    lstrcpynA(g_logPath, file, sizeof(g_logPath));
    g_logged = true;
#endif
}

// Bound each formatted log message to the 1024-byte buffer.
#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[1024u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LobbyPartyPresentation,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 1u, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 1u] = '\0';
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, 0, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    SetFilePointer(h, 0, 0, FILE_END);
    WriteFile(h, line, lstrlenA(line), &wrote, 0);
    WriteFile(h, "\r\n", 2, &wrote, 0);
    CloseHandle(h);
}
#endif

// ===========================================================================
// 3b. the opt-in switch (read ONCE at install; never on the hook path)
// ===========================================================================
unsigned    g_enable    = kEnableDefault;
bool        g_enableSet = false;
const char* g_enableSrc = "unset";
// The optional kindbytes switch has its own default. An invalid value does
// not disarm the separate enable setting.
unsigned    g_kindBytes    = kKindBytesDefault;
bool        g_kindBytesSet = false;
const char* g_kindBytesSrc = "unset";
// THE HOST'S OWN ART. `g_hostHero` is an INDEX into `kHostHeroTable`, or `kHostHeroNone` - the
// compiled default, which means "write nothing and leave the engine's own value on that row".
// `g_hostHeroSet` is true only when the file really carried a USABLE value (`none` counts: it is
// a value, not an absence), and `g_hostHeroRaw` keeps the raw token, bounded, so a refusal can
// quote exactly what it refused instead of a summary of it.
int         g_hostHero    = kHostHeroNone;
bool        g_hostHeroSet = false;
const char* g_hostHeroSrc = "unset";
char        g_hostHeroRaw[kHostHeroTokenMax + 1u] = { 0 };
bool        g_configLogged = false;

// --- 3c's own two path resolvers, with ResolveConfigPath's exact rule --------
// The workspace root, from THIS module's own file name through the marker `\dow2-last-stand\`
// (which carries BOTH separators, so the root is everything up to and including it and
// `kAiConfigRelPath` carries no leading one). Same marker, same direction, second file.
bool WorkspaceRootFromModule(char* out, unsigned cap) {
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&WorkspaceRootFromModule, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    const char* marker = "\\dow2-last-stand\\";
    const unsigned mlen = (unsigned)lstrlenA(marker);
    char* hit = 0;
    for (char* p = dll; *p; ++p) {
        bool match = true;
        for (unsigned i = 0; i < mlen; ++i) { if (p[i] != marker[i]) { match = false; break; } }
        if (match) { hit = p + mlen; break; }
    }
    if (!hit) return false;
    const unsigned rootLen = (unsigned)(hit - dll);
    if (rootLen + 1u >= cap) return false;
    for (unsigned i = 0; i < rootLen; ++i) out[i] = dll[i];
    out[rootLen] = '\0';
    return true;
}

// If store resolution fails, retain the module path returned by
// GetModuleFileNameA so the failure log identifies the searched location.
char g_lobbyPartyModulePath[MAX_PATH] = { 0 };

void RecordModuleOwnPath() {
    if (g_lobbyPartyModulePath[0]) return;
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&RecordModuleOwnPath, &self);
    if (!GetModuleFileNameA(self, g_lobbyPartyModulePath, sizeof(g_lobbyPartyModulePath))) {
        g_lobbyPartyModulePath[0] = '\0';
        return;
    }
    g_lobbyPartyModulePath[sizeof(g_lobbyPartyModulePath) - 1u] = '\0';
}

// Arm a separate switch fixture only for the self-test; do not write or
// remove the real carrier.
// --- WHICH NEUTRAL GEAR MEMBER THIS UPDATE WRITES --------------------------------------
// `kAiNeutralGearAsset` (the composed "?-in-frame" member) is a LOOSE FILE the operator installs
// under the game's own `GameAssets\Data`; until it is installed the token resolves to nothing and
// the cell would draw nothing at all. So the member is resolved here, ONCE per update, from the
// file's own existence - a read of one path, no engine call, and unreachable while `airow=0`:
//
//   file present -> the composed member            (`gear_src=overlay_present`)
//   otherwise    -> the engine's own neutral "?"   (`gear_src=overlay_absent`)
//
// "Present" means a FILE at that path: a DIRECTORY of that name is not the member the engine would
// load, and an unbuildable path is not a reason to write a token that may resolve to nothing - both
// take the fallback, which is the fail-closed direction.
//
// Resolve the optional gear overlay relative to the running game image.
// Missing overlay selects the neutral fallback.
const char* kGearProbeFixtureLeaf = "wargear_unknown.dds";   // in `kConfigFixtureDirLeaf`'s own dir
char g_gearProbeTestPath[MAX_PATH] = { 0 };
bool g_gearProbeTestOn = false;

const char* GearProbePathForTest() { return g_gearProbeTestOn ? g_gearProbeTestPath : 0; }

// The path the engine itself would search for the composed member. `false` means "this process
// cannot name the game's folder", which the probe reads as "not installed" - never as "installed".
bool GearOverlayPath(char* out, unsigned cap) {
    const char* test = GearProbePathForTest();
    if (test) {
        if ((unsigned)lstrlenA(test) + 1u > cap) return false;
        lstrcpynA(out, test, (int)cap);
        return true;
    }
    char exe[MAX_PATH];
    exe[0] = '\0';
    if (!GetModuleFileNameA(GetModuleHandleA(0), exe, sizeof(exe))) return false;
    const char* last = 0;
    for (const char* p = exe; *p; ++p) if (*p == '\\' || *p == '/') last = p;
    if (!last) return false;
    const unsigned dirLen = (unsigned)(last - exe) + 1u;      // keep the trailing separator
    if (dirLen + (unsigned)lstrlenA(kGearOverlayRel) + 1u > cap) return false;
    for (unsigned i = 0; i < dirLen; ++i) out[i] = exe[i];
    out[dirLen] = '\0';
    lstrcatA(out, kGearOverlayRel);
    return true;
}

bool GearOverlayPresent() {
    char path[MAX_PATH];
    path[0] = '\0';
    if (!GearOverlayPath(path, sizeof(path))) return false;
    const DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u;
}

// THE RESOLUTION, in ONE place, with the rule that answered named beside the member it chose.
const char* GearMemberForUpdate(const char** src) {
    if (GearOverlayPresent()) {
        if (src) *src = kGearSrcOverlay;
        return kAiNeutralGearAsset;
    }
    if (src) *src = kGearSrcFallback;
    return kAiNeutralGearFallback;
}

// The self-test probes an isolated fixture under its own scratch directory.
bool BuildGearProbeFixturePath() {
    if (g_gearProbeTestPath[0]) return true;
    char root[MAX_PATH];
    if (!WorkspaceRootFromModule(root, sizeof(root))) return false;
    char dir[MAX_PATH];
    if ((unsigned)lstrlenA(root) + (unsigned)lstrlenA(kConfigFixtureDirLeaf) + 1u >= sizeof(dir))
        return false;
    lstrcpynA(dir, root, sizeof(dir));
    lstrcatA(dir, kConfigFixtureDirLeaf);
    CreateDirectoryA(dir, 0);                      // already there is not an error
    const DWORD attrs = GetFileAttributesA(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;   // the scratch dir must be a DIRECTORY
    if ((unsigned)lstrlenA(dir) + 1u + (unsigned)lstrlenA(kGearProbeFixtureLeaf) + 1u >=
        sizeof(g_gearProbeTestPath))
        return false;
    lstrcpynA(g_gearProbeTestPath, dir, sizeof(g_gearProbeTestPath));
    lstrcatA(g_gearProbeTestPath, "\\");
    lstrcatA(g_gearProbeTestPath, kGearProbeFixtureLeaf);
    return true;
}

void DisarmGearProbe() {
    if (g_gearProbeTestPath[0]) DeleteFileA(g_gearProbeTestPath);   // a directory is left alone
    g_gearProbeTestOn = false;
    g_gearProbeTestPath[0] = '\0';
}

bool WriteGearProbeFixture(const char* path, const char* text) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const unsigned len = (unsigned)lstrlenA(text);
    const BOOL ok = WriteFile(h, text, len, &wrote, 0);
    CloseHandle(h);
    return ok && wrote == len;
}

// Reads one file into the switches. ALWAYS resets to the compiled defaults first, so a
// stale value can never survive a failed read, and names the source it found. All three keys
// live in the same `[lobby_party]` section and are matched case-insensitively; an unknown key
// is ignored, exactly as before.
void LoadConfig() {
    g_enable = 1u; g_enableSet = true; g_enableSrc = "product_default";
    g_kindBytes = 1u; g_kindBytesSet = true; g_kindBytesSrc = "product_default";
    g_hostHero = kHostHeroNone; g_hostHeroSet = false; g_hostHeroSrc = "native_selection";
    g_hostHeroRaw[0] = '\0';
    g_productSessionRequired = 1u;
    g_productSessionConfigInvalid = false;
    g_productSessionConfigSrc = "runtime_product";
}

void LogConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!lss::runtime::LastStandDiagnostics().ShouldLog()) return;
#endif
    Log("LOBBY_PARTY PRODUCT_SESSION required=%u src=%s invalid=%u (the product seed opts into the "
        "same-process LSS session state; default 0 preserves the standalone fallback path)",
        g_productSessionRequired, g_productSessionConfigSrc,
        g_productSessionConfigInvalid ? 1u : 0u);
    if (g_configLogged) return;
    g_configLogged = true;
    const char* path = "session_provider";
    // THE HOST-ART KEY IS STATED ON EVERY CONFIG LINE, WITH ITS OWN REASON. `hosthero=` prints
    // the EFFECTIVE token (`none` when nothing applies) and `hosthero_src=` names WHICH rule
    // produced it - `config_file_set` (the operator's own token), `config_file_none`, or one of
    // `config_key_missing` / `config_malformed` / `config_unknown_value` / `config_absent` /
    // `config_unreadable` / `config_section_missing` / `no_workspace_marker`, in which case the
    // engine's own `+0x14` on the host's row is left exactly as it was. The raw value the file
    // carried is quoted beside it (`hosthero_raw=`), bounded, so a typo is visible in the run
    // log rather than inferred.
    const char* hostTok = HostHeroToken(g_hostHero);
    if (g_enable == 0u) {
        Log("LOBBY_PARTY_CONFIG enable=0 src=%s kindbytes=%u kindbytes_src=%s hosthero=%s "
            "hosthero_src=%s hosthero_raw=\"%s\" path=%s (THE MODULE IS "
            "OFF: compiled default is 0, the publisher-wrapper site 0x%08X is NOT patched and "
            "nothing is written - baseline pass-through)",
            g_enableSrc, g_kindBytes, g_kindBytesSrc, hostTok, g_hostHeroSrc, g_hostHeroRaw,
            path, kSiteVa);
    } else if (g_kindBytes == 0u) {
        Log("LOBBY_PARTY_CONFIG enable=1 src=%s kindbytes=0 kindbytes_src=%s hosthero=%s "
            "hosthero_src=%s hosthero_raw=\"%s\" path=%s (THE FILL IS "
            "ARMED at 0x%08X: the engine's own empty rows get their identity from the tracked "
            "scenario table, under ten fail-closed guards; the row-KIND bytes +0x30/+0x31 are left "
            "exactly as the engine wrote them)",
            g_enableSrc, g_kindBytesSrc, hostTok, g_hostHeroSrc, g_hostHeroRaw, path, kSiteVa);
    } else {
        Log("LOBBY_PARTY_CONFIG enable=1 src=%s kindbytes=1 kindbytes_src=%s hosthero=%s "
            "hosthero_src=%s hosthero_raw=\"%s\" path=%s (THE FILL IS "
            "ARMED at 0x%08X ** WITH THE KIND-BYTES ADAPTER ON **: every row it fills also takes "
            "+0x30:=%u +0x31:=%u, and the measured meaning of those bytes is now known - the "
            "publisher appends +0x30 sixth and +0x31 seventh, and the panel reads them as "
            "`canSelectHero` and `isInvite` (`rank_txt`/`ready_mc` are shown iff +0x31 == 0), so "
            "this pair is what makes a filled row DRAW as an occupied row. This switch is also "
            "what lets the fill run on the all-placeholder publishes the engine emits after "
            "`OnVisibilityChanged -- visible: 0` (the update the visible lobby is drawn from); "
            "without it the guard refuses those updates and only the pre-visibility publishes are "
            "corrected, which is the temporal confound the earlier negative ran into)",
            g_enableSrc, g_kindBytesSrc, hostTok, g_hostHeroSrc, g_hostHeroRaw, path, kSiteVa,
            kDataRowByte30, kDataRowByte31);
    }
}

// ===========================================================================
// 3c (continued). THE AI IDENTITY FILE: reader, log, and the two resolvers
// ===========================================================================
// Reads the ONE identity file into the two companion records. ALWAYS resets to the compiled
// defaults first (so a stale value can never survive a failed read), matches every key
// case-insensitively inside the `[ai]` section only, and - like `kindbytes` and `hosthero` - a
// malformed value leaves THAT key at its compiled default and names its own reason instead of
// aborting the file. Unlike the switch file it cannot abort anything else either: it is a
// different file, and nothing here reads or writes `g_enable`, `g_kindBytes` or `g_hostHero`, so a
// broken identity file can never disarm a case.
// Retain the resolved settings path for diagnostics of each store-derived value.
const char* AiStorePathForLog() {
    if (g_aiPathOk && g_aiPath[0]) return g_aiPath;
    if (g_lobbyPartyModulePath[0]) return g_lobbyPartyModulePath;
    return "(unresolved)";
}

// Witness helpers capture the real settings file without modifying it.

void LoadAiConfig() {
    // Actual editable/frozen identity comes from the one session provider.
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        g_ai[c].level = kAiLevelDefault; g_ai[c].levelSet = false; g_ai[c].levelSrc = "session_provider";
        g_ai[c].customHero = kHostHeroNone; g_ai[c].customHeroSet = false; g_ai[c].customHeroSrc = "session_provider";
        for (unsigned k = 0; k < kAiWargearCells; ++k) g_ai[c].customWargear[k] = kAiWargearNoItem;
        g_ai[c].customWargearCount = 0u; g_ai[c].customWargearSet = false; g_ai[c].customWargearSrc = "session_provider";
        g_ai[c].heroId = kAiHeroIdUnset; g_ai[c].heroIdSet = false; g_ai[c].heroIdSaw = false;
        g_ai[c].heroIdSrc = "session_provider"; g_ai[c].heroIdRaw[0] = '\0';
        g_ai[c].kind = kAiKindAbsent; g_ai[c].kindSaw = false;
        g_ai[c].kindSrc = "session_provider"; g_ai[c].kindRaw[0] = '\0';
    }
    g_aiRow = 0u; g_aiRowSet = false; g_aiRowSrc = "session_provider";
    g_aiCustom = 0u; g_aiCustomSet = false; g_aiCustomSrc = "session_provider";
    return;
}

// Record the resolved path and read result before reporting parsed values.

// THE INSTALL LINE, ONE PER COMPANION, so a run's own log states the effective AI level, the
// configured AI_CUSTOM identity and loadout, and WHICH rule produced each of them (`config_file_*`,
// `config_key_missing`, `config_out_of_range`, ...). The neutral-avatar TBD is stated on the same
// line, so nobody has to infer from silence that no AI_RANDOM avatar asset exists yet.
void LogAiConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!lss::runtime::LastStandDiagnostics().ShouldLog()) return;
#endif
    if (g_aiLogged) return;
    g_aiLogged = true;
    const char* path = AiStorePathForLog();
    // Record the path and bytes read before reporting individual keys.
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        Log("AI_IDENTITY ai=%u level=%u level_src=%s custom_hero=%s custom_hero_src=%s "
            "custom_wargear=%u custom_wargear_src=%s random_avatar=%s path=%s (AI_RANDOM persists "
            "the LEVEL only: this schema has no key for a rolled race/hero, and this module writes "
            "no config file at all - directive 11.6)",
            c + 1u, g_ai[c].level, g_ai[c].levelSrc, AiCustomHeroToken(g_ai[c].customHero),
            g_ai[c].customHeroSrc, g_ai[c].customWargearCount, g_ai[c].customWargearSrc,
            kAiRandomAvatarAsset, path);
    }
    // ... and the PRESENTATION key's own line: what the two companion rows will additionally carry
    // in the lobby, from where, and WHICH neutral member the seven gear cells take (17.4/17.5).
    Log("AI_ROW_CONFIG airow=%u airow_src=%s level_form=engine_formattext id=%d cap=%u "
        "gear=%s gear_fallback=%s gear_overlay=\"%s\" gear_overlay_present=%u cells=%u "
        "level_key=%s/%s path=%s (airow=0 - the compiled default - writes neither the "
        "level nor the cells: the rows keep the name and the neutral avatar only; `gear` is "
        "the composed question-mark-in-frame member and it is written only while the loose overlay "
        "file below is installed, otherwise the fallback member - the engine's own neutral `?` - is)",
        g_aiRow, g_aiRowSrc, kLevelFormatLocId, kLevelFormatCap, kAiNeutralGearAsset,
        kAiNeutralGearFallback, kGearOverlayRel, GearOverlayPresent() ? 1u : 0u, kAiWargearCells,
        kAiKeys[0].level, kAiKeys[1].level, path);
    // ... and the CONFIGURED-PORTRAIT key's own line, which states the ONE authority for an AI
    // companion's hero and the whole roster it accepts BEFORE any lobby exists - so a case's own
    // log answers "which heroes could this build have drawn, and was the key on" without a
    // screenshot. `aicustom=0` (the compiled default) writes no portrait at all.
    Log("AI_CUSTOM_CONFIG aicustom=%u aicustom_src=%s hero_table=%s heroes=%u "
        "farseer=%s aicustom_key=%s path=%s (the AI companion's hero comes from the STEERABLE roster - the "
        "eight heroData sbps the mission can spawn - and NOT from the host's `hosthero` token set; "
        "aicustom=0 writes no portrait)",
        g_aiCustom, g_aiCustomSrc, "steerable_roster", kAiCustomHeroCount,
        AiCustomHeroPath(0), kAiKeyCustomPortrait, path);
    // ... and THE SLOT'S OWN KIND's line (`ai<N>.kind`), one field per companion, stating BOTH the
    // store's own declaration and the EFFECTIVE kind this update will act on with the rule that
    // produced it. It is a separate line on purpose: `aicustom` above is the ENABLER (a build-wide
    // capability) and this is the MODEL (which mode each slot is), and a log that merged them would
    // reproduce the very confusion the key exists to end. With no `kind` key anywhere the two
    // effective fields read `derived_legacy_*`, which is the compatibility contract stated out loud.
    Log("AI_KIND_CONFIG ai1.kind=%s ai1_kind_src=%s ai1_effective=%s ai1_effective_src=%s "
        "ai2.kind=%s ai2_kind_src=%s ai2_effective=%s ai2_effective_src=%s enabler=%u "
        "kind_keys=%s|%s path=%s (the MODE is PER SLOT: a readable `ai<N>.kind` decides that slot and "
        "`aicustom` is consulted only as the enabler; an ABSENT key takes exactly the legacy "
        "derivation, so a store that carries none behaves as it always did; a PRESENT but "
        "UNREADABLE one makes that slot INERT - no identity is written and the refusal is named - "
        "and it never falls back; `path` is the absolute file every `*_kind_src` above was decided "
        "in, so an absent key names the file it was absent from)",
        AiKindToken(g_ai[0].kind), g_ai[0].kindSrc, AiKindToken(AiEffectiveKind(0u)),
        AiKindSource(0u), AiKindToken(g_ai[1].kind), g_ai[1].kindSrc, AiKindToken(AiEffectiveKind(1u)),
        AiKindSource(1u), g_aiCustom, kAiKindKeys[0], kAiKindKeys[1], path);
}

// --- the two resolvers: this owner answers for AI_CUSTOM and AI_RANDOM only --
bool AiModeIsMine(int mode) {
    return mode == (int)kAiSlotCustom || mode == (int)kAiSlotRandom;
}

void AiZeroLobbyView(AiLobbyView* v) {
    v->companion = 0u; v->mode = kAiSlotOpen; v->identityKnown = false; v->hero = kHostHeroNone;
    v->portrait = 0; v->level = kAiLevelDefault; v->levelFromConfig = false;
    v->wargear = kAiWargearNone; v->wargearIds = 0; v->wargearCount = 0u;
    v->presentation = kAiPresentationUnconfigured; v->authoritative = false;
}

void AiZeroMatchIdentity(AiMatchIdentity* m) {
    m->companion = 0u; m->mode = kAiSlotOpen; m->hero = kHostHeroNone; m->level = kAiLevelDefault;
    m->wargear = kAiWargearNone; m->wargearCount = 0u; m->source = "unresolved";
    for (unsigned k = 0; k < kAiWargearCells; ++k) m->wargearIds[k] = kAiWargearNoItem;
}

// WHAT THE LOBBY ROW MAY SHOW (directive 11.4 for AI_CUSTOM, 11.5/11.7/11.8 for AI_RANDOM).
// Returns 0 - and leaves `out` zeroed - when the question is not this owner's: an out-of-range
// companion, or OPEN/HUMAN, whose identity comes from vanilla platform state and must never be
// answered from an AI record (11.11).
int AiResolveLobby(unsigned companion, int mode, AiLobbyView* out) {
    if (!out) return 0;
    AiZeroLobbyView(out);
    if (companion >= kCompanionRows) return 0;
    if (!AiModeIsMine(mode)) return 0;
    const AiCompanionState& s = g_ai[companion];
    out->companion = companion;
    out->mode = mode;
    out->level = s.level;
    out->levelFromConfig = s.levelSet;
    if (mode == (int)kAiSlotRandom) {
        // THE GENERIC PRESENTATION (11.5/11.7/11.8), and it is generic BY CONSTRUCTION: the level
        // is the host's own setting, and every identity field is empty - the AI_CUSTOM block the
        // same file may carry for this companion is NOT read here, so the generic lobby row cannot
        // leak a later reveal. The portrait is `kAiRandomAvatarAsset` - the ONE vanilla neutral
        // member the companions' own lobby rows carry (11.7's asset, RESOLVED), so the avatar
        // names no race and no hero either - the wargear is a placeholder, and
        // `authoritative = false` says neither is gameplay state.
        out->identityKnown = false;
        out->hero = kHostHeroNone;
        out->portrait = kAiRandomAvatarAsset;
        out->wargear = kAiWargearNeutralPlaceholder;
        out->wargearIds = 0;
        out->wargearCount = 0u;
        out->presentation = kAiPresentationGenericRandom;
        out->authoritative = false;
        return 1;
    }
    // AI_CUSTOM (11.3/11.4): a CONCRETE identity, its own art, the level, the configured loadout
    // (or, when the key says `none`, the vanilla/default compatible loadout for that identity and
    // level - 11.3's own default state). With no hero configured there is no identity to show, and
    // the honest state is `Unconfigured`: no identity is invented and no neutral avatar is
    // substituted for a concrete mode (11.4).
    const bool known = s.customHeroSet && s.customHero != kHostHeroNone;
    out->identityKnown = known;
    out->hero = known ? s.customHero : kHostHeroNone;
    // Resolve CUSTOM portrait through the configured hero index and require a
    // coherent match identity; do not invent art for an invalid or absent hero.
    out->portrait = known ? AiCustomHeroPath(s.customHero) : 0;
    out->presentation = known ? kAiPresentationConcreteIdentity : kAiPresentationUnconfigured;
    if (s.customWargearCount > 0u) {
        out->wargear = kAiWargearConfigured;
        out->wargearIds = s.customWargear;
        out->wargearCount = s.customWargearCount;
    } else {
        out->wargear = known ? kAiWargearDefaultCompatible : kAiWargearNone;
    }
    out->authoritative = known;
    return 1;
}

// WHAT THE MATCH GETS (11.9/11.10). AI_CUSTOM resolves from the persisted identity; AI_RANDOM
// resolves from the ROLL, which is an ARGUMENT because this file cannot hold one (11.6) - a hero
// token that is not in the module's vanilla identity table is REFUSED rather than used, so no
// synthetic race/hero can enter through this route either. The AI_CUSTOM wargear block is never
// applied to a random hero: 11.10 wants the coherent vanilla/default loadout for the RESOLVED
// identity under the selected level, which is the unlock-rules step this section does not take.
int AiResolveMatch(unsigned companion, int mode, int randomHero, AiMatchIdentity* out) {
    if (!out) return 0;
    AiZeroMatchIdentity(out);
    if (companion >= kCompanionRows) return 0;
    if (!AiModeIsMine(mode)) return 0;
    const AiCompanionState& s = g_ai[companion];
    out->companion = companion;
    out->mode = mode;
    out->level = s.level;
    if (mode == (int)kAiSlotRandom) {
        // Bound randomHero by the same steerable roster used by customHero and match
        // identity, not by the separate host token table.
        if (randomHero < 0 || (unsigned)randomHero >= kAiCustomHeroCount) return 0;
        out->hero = randomHero;
        out->source = "random_roll";
        out->wargear = kAiWargearDefaultCompatible;
        out->wargearCount = 0u;
        return 1;
    }
    if (!(s.customHeroSet && s.customHero != kHostHeroNone)) return 0;   // nothing to resolve from
    out->hero = s.customHero;
    out->source = "ai_custom_config";
    if (s.customWargearCount > 0u) {
        for (unsigned k = 0; k < s.customWargearCount; ++k) out->wargearIds[k] = s.customWargear[k];
        out->wargearCount = s.customWargearCount;
        out->wargear = kAiWargearConfigured;
    } else {
        out->wargear = kAiWargearDefaultCompatible;
        out->wargearCount = 0u;
    }
    return 1;
}

// --- THE ENGINE'S OWN FORMATTER (the level text's producer), behind its own seam -----------
// In the game this reads the DATA arm's own import slot and calls what it holds; in the self-test
// host the whole path is replaced by a formatter THIS MODULE emits itself, so the level text's
// PRODUCTION is executed on this CPU rather than assumed - exactly why the two writers are seams.
// The ABI is the engine's own: `__stdcall` (the callee drops the four arguments), a bool return,
// and the four arguments in the DATA arm's own order and width.
typedef bool (__stdcall *FormatTextFn)(wchar_t*, unsigned, int, int);
unsigned ReadFormatTextTarget() {
    unsigned target = 0;
    if (!ReadU32(kFormatTextSlotVa, &target)) return 0u;
    return target;
}
// The reader is a seam of its own, declared BEFORE the call that uses it (the self-test drives the
// whole path with a formatter this module emits, so the slot is never read in the host).
unsigned (*g_formatTargetReader)() = &ReadFormatTextTarget;
bool __stdcall FormatTextThroughEngine(wchar_t* buf, unsigned cap, int locId, int value) {
    const unsigned target = g_formatTargetReader();
    if (target == 0u) return false;
    return ((FormatTextFn)(ULONG_PTR)target)(buf, cap, locId, value);
}
FormatTextFn g_formatText = &FormatTextThroughEngine;
// THE STRUCTURAL PROOF, re-run on every update that needs a level and NEVER when the key is off:
// the engine's own DATA arm still calls THIS slot, and the slot still resolves to an executable
// page. A moved call site or a dead slot is a REFUSAL with a name (`level_formatter_unavailable`)
// - the module never falls back to a text of its own making.
bool FormatTextIntact() {
    if (!BytesMatch(kFormatTextCallVa, kFormatTextCallBytes, sizeof(kFormatTextCallBytes)))
        return false;
    const unsigned target = g_formatTargetReader();
    if (target == 0u) return false;
    return PageExecutable(target, 16u);
}
bool (*g_formatTextIntact)() = &FormatTextIntact;

// --- THE PERSISTED LEVEL, AS THE ENGINE'S OWN TEXT (the lobby row's `+0x20`) ----------------
// WHAT THIS IS. The wide `Level N` a companion's lobby row carries, produced by the ENGINE'S OWN
// formatter with the DATA arm's own loc id and cap (see `kFormatTextCallVa`), from the persisted
// level `g_ai[c].level` - the setting this file is the store for (17.2: 1..20, default 20).
//
// WHAT IT IS NOT. It is not a roll, not a race, not a hero, and not a text this module formats:
// the only value that comes from the module is the NUMBER, and every character of the string comes
// from the engine's own localisation of `Level %1RANK%`. A companion at level 7 therefore shows
// exactly what the engine shows a human at level 7 - in whatever language the game runs in.
//
// On formatting failure, retain the engine value rather than inventing text.
unsigned ConfiguredLevelText(unsigned c) {
    if (c >= kCompanionRows) return 0u;
    wchar_t* buf = g_aiLevelW[c];
    for (unsigned i = 0; i < kLevelFormatCap; ++i) buf[i] = L'\0';
    const bool ok = g_formatText(buf, kLevelFormatCap, kLevelFormatLocId, (int)g_ai[c].level);
    buf[kLevelFormatCap - 1u] = L'\0';
    const unsigned units = WideUnits(buf);
    if (!ok || units == 0u || units > kMaxLevelTextUnits) {
        ++g_aiLevelNoSource;
        g_aiLevelUnits[c] = 0u;
        g_aiLevelA[c][0] = '\0';
        return 0u;
    }
    for (unsigned i = 0; i <= units && i <= kMaxLevelTextUnits; ++i)
        g_aiLevelA[c][i] = (char)buf[i];       // ASCII readback, for the log and the self-test only
    g_aiLevelA[c][kMaxLevelTextUnits] = '\0';
    g_aiLevelUnits[c] = units;
    return units;
}

// ===========================================================================
// 4. the identity of the running image (image guard) - PE fields AND the file's SHA-256
// ===========================================================================
unsigned g_seenBase = 0, g_seenTimeStamp = 0, g_seenSizeOfImage = 0, g_seenMachine = 0;
char     g_seenSha256[kSha256HexLen + 1] = { 0 };
bool     g_shaChecked = false, g_shaOk = false;
const char* g_shaSrc = "unchecked";

bool PeIdentityOk() {
    HMODULE exe = GetModuleHandleA(0);
    g_seenBase = (unsigned)(ULONG_PTR)exe;
    if ((unsigned)(ULONG_PTR)exe != kImageBase) return false;
    const unsigned char* p = (const unsigned char*)exe;
    const unsigned ntOff = *(const unsigned*)(p + 0x3C);
    if (ntOff == 0u || ntOff > 0x400u) return false;
    const unsigned char* nt = p + ntOff;
    if (*(const unsigned*)nt != 0x00004550u) return false;          // "PE\0\0"
    g_seenMachine = *(const unsigned short*)(nt + 4);
    if (g_seenMachine != kMachineI386) return false;
    g_seenTimeStamp = *(const unsigned*)(nt + 8);
    if (g_seenTimeStamp != kTimeDateStamp) return false;
    const unsigned short optSize = *(const unsigned short*)(nt + 20);
    const unsigned char* opt = nt + 24;
    if (optSize < 0x60u) return false;
    if (*(const unsigned short*)opt != 0x010Bu) return false;       // PE32
    g_seenSizeOfImage = *(const unsigned*)(opt + 0x38);
    if (g_seenSizeOfImage != kSizeOfImage) return false;
    return true;
}

// Hash files with the system CryptoAPI SHA-256 provider.
bool FileSha256Hex(const char* path, char* hexOut, unsigned cap) {
    hexOut[0] = '\0';
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE) return false;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            unsigned char buf[64 * 1024];
            DWORD read = 0;
            ok = true;
            while (ReadFile(f, buf, sizeof(buf), &read, 0) && read > 0) {
                if (!CryptHashData(hash, buf, read, 0)) { ok = false; break; }
            }
            if (ok) {
                unsigned char digest[32];
                DWORD len = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0)) {
                    static const char* d = "0123456789ABCDEF";
                    unsigned o = 0;
                    for (DWORD i = 0; i < len && o + 2u < cap; ++i) {
                        hexOut[o++] = d[(digest[i] >> 4) & 0xF];
                        hexOut[o++] = d[digest[i] & 0xF];
                    }
                    hexOut[o] = '\0';
                } else {
                    ok = false;
                }
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    CloseHandle(f);
    return ok;
}

// The file of the main module, hashed once at install.
bool MainModuleSha256() {
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::VerifiedGameImage proof = {};
    if (!lss::runtime::GetVerifiedGameImage(&proof) || proof.image_base != kImageBase) {
        g_shaSrc = "verified_game_image_unavailable";
        return false;
    }
    lstrcpynA(g_seenSha256, proof.sha256, sizeof(g_seenSha256));
    g_shaChecked = true;
    g_shaOk = (lstrcmpiA(g_seenSha256, kExeSha256) == 0);
    g_shaSrc = g_shaOk ? "verified_game_image_matches" : "verified_game_image_differs";
    return g_shaOk;
#else
    char path[MAX_PATH];
    path[0] = '\0';
    if (!GetModuleFileNameA(GetModuleHandleA(0), path, sizeof(path))) { g_shaSrc = "path_unreadable"; return false; }
    if (!FileSha256Hex(path, g_seenSha256, sizeof(g_seenSha256))) { g_shaSrc = "file_unreadable_or_provider"; return false; }
    g_shaChecked = true;
    g_shaOk = (lstrcmpiA(g_seenSha256, kExeSha256) == 0);
    g_shaSrc = g_shaOk ? "file_sha256_matches" : "file_sha256_differs";
    return g_shaOk;
#endif
}

// ===========================================================================
// 5. the guard codes: every refusal names itself in the log AND in a counter
// ===========================================================================
enum VpGuard {
    kVpOk = 0,
    kGuardImageSha256,        // image guard
    kGuardSiteSignature,      // patch guard
    kGuardVectorCount,        // vector guard
    kGuardRosterCounts,       // roster guard
    kGuardScenarioRows,       // row mapping guard
    kGuardParticipantInvariant, // participant guard
    kGuardOneWritePerUpdate,  // write latch
    kGuardRangeChecked,       // range guard
    kGuardRowBound,           // row bound guard
    kGuardNoPartialWrite,     // no-partial-write guard
    kGuardFrameUnreadable,    // an unreadable frame is a refusal, never a zero
    // Refuse local companion presentation when the persistent session shape is
    // unreadable or nonlocal; an empty party row alone does not establish ownership.
    kGuardSessionUnreadable,  // session guard: the session table could not be read
    kGuardSessionNotZero,     // session guard: the engine formed the session itself
    kGuardProductSessionState,
};

const char* GuardName(int g) {
    switch (g) {
    case kVpOk:                     return "ok";
    case kGuardImageSha256:         return "image_sha256";
    case kGuardSiteSignature:       return "site_signature";
    case kGuardVectorCount:         return "vector_count";
    case kGuardRosterCounts:        return "roster_counts";
    case kGuardScenarioRows:        return "scenario_rows";
    case kGuardParticipantInvariant:return "participant_invariant";
    case kGuardOneWritePerUpdate:   return "one_write_per_update";
    case kGuardRangeChecked:        return "range_checked";
    case kGuardRowBound:            return "row_bound";
    case kGuardNoPartialWrite:      return "no_partial_write";
    case kGuardFrameUnreadable:     return "frame_unreadable";
    case kGuardSessionUnreadable:   return "session_count_unreadable";
    case kGuardSessionNotZero:      return "session_count_not_zero";
    case kGuardProductSessionState:return "product_session_state";
    default:                        return "unknown";
    }
}

// ===========================================================================
// 6. the engine's own writers, with the conventions their own bytes define
// ===========================================================================
// The self-test redirects these writer seams; the game path leaves them fixed.
unsigned g_wideTarget   = kWideAssignVa;     // FUN_00419E80 in the game
unsigned g_narrowTarget = kNarrowAssignVa;   // FUN_00410078 in the game

// --- the two call thunks ----------------------------------------------------
// The engine's writers do NOT use the C calling convention:
//
//   FUN_00419E80  ESI = const wchar_t* src, [esp+4] = the destination object, `ret 4`
//   FUN_00410078  ECX = const char*    src, [esp+4] = the destination object, `ret 4`
//
// The narrow writer is used at 0x0048FB85 for row +0x14; wide writes use
// 0x0048F842 for row +0x00 and 0x0044CCAE for the vanilla filler.
//
// THE REGISTER DISCIPLINE, written out because two earlier revisions of this file got it
// wrong in two different ways:
//
//   1. the operands are MEMORY operands, never `"r"`. With `"r"` GCC allocated the `dest`
//      operand to ESI - the register the very next instruction overwrites with the source
//      - so `pushl %1` pushed the SOURCE and the engine's writer was handed the source
//      buffer as its destination object. The whole fill then wrote into module memory
//      instead of the row, and the self-test caught it (`dest=0x...1300` instead of the
//      row address, and the readback still said `Invite Friend?`).
//   2. EVERY OPERAND IS READ BEFORE ESP MOVES. GCC models an asm block as ESP-neutral, so
//      a memory operand read *after* the `push` would be addressed with the pre-push ESP
//      and land 4 bytes too high. The three `mov`s therefore come first, and only then
//      does the argument get pushed and the writer called.
//
// EAX/EDX (and ESI for the wide one, ECX for the narrow one) are declared clobbers, so
// GCC cannot keep a live value in them, and the engine's writer preserves EBX/ESI/EDI/EBP
// exactly as this compiler's ABI expects. The call result is unused: both writers return
// the destination object in EAX.
//
// The argument order this produces is PROVED ON THIS CPU, not asserted: the fill
// self-test calls through these very thunks with writers this module emits itself, and
// checks that the synthetic writer's destination was the row's `+0x00` (respectively
// `+0x14`) and its source the participant's name (respectively the captured portrait).
void __attribute__((noinline)) WideAssignCall(unsigned src, unsigned dest, unsigned target) {
    __asm__ __volatile__ (
        "movl %1, %%eax\n\t"        /* dest   - all three reads happen with ESP intact */
        "movl %2, %%edx\n\t"        /* target */
        "movl %0, %%esi\n\t"        /* src    - the engine's own convention           */
        "pushl %%eax\n\t"           /* the destination object                         */
        "call *%%edx\n\t"           /* the writer, whose `ret 4` drops the argument   */
        : : "m"(src), "m"(dest), "m"(target)
        : "eax", "ecx", "edx", "esi", "memory", "cc");
}

void __attribute__((noinline)) NarrowAssignCall(unsigned src, unsigned dest, unsigned target) {
    __asm__ __volatile__ (
        "movl %1, %%eax\n\t"
        "movl %2, %%edx\n\t"
        "movl %0, %%ecx\n\t"        /* src - the narrow writer's own convention       */
        "pushl %%eax\n\t"
        "call *%%edx\n\t"
        : : "m"(src), "m"(dest), "m"(target)
        : "eax", "ecx", "edx", "memory", "cc");
}

// ===========================================================================
// 7. the identity source's readers (behind seams so the self-test can drive the
//    whole fill without a game)
// ===========================================================================
unsigned ReadRootGlobal() {
    unsigned root = 0;
    if (!ReadU32(kGiRootGlobalVa, &root)) return 0u;
    return root;
}

unsigned ReadGmGlobal() {
    unsigned handle = 0, gm = 0;
    if (!ReadU32(kGmHandleVa, &handle) || handle == 0u) return 0u;
    if (!ReadU32(handle + kGmPtrOff, &gm)) return 0u;
    return gm;
}

unsigned (*g_rootReader)() = &ReadRootGlobal;
unsigned (*g_gmReader)()   = &ReadGmGlobal;

// ===========================================================================
// 8. counters, and the log's own view of what happened
// ===========================================================================
unsigned g_refusals = 0;
unsigned g_tailCalls = 0;
unsigned g_fills = 0;              // updates that committed at least one write
unsigned g_rowsFilled = 0;         // rows whose identity was written, total
unsigned g_namesWritten = 0;
unsigned g_imagesWritten = 0;
unsigned g_kindsWritten = 0;       // rows whose +0x30/+0x31 the kind-byte switch wrote
unsigned g_imageNoSource = 0;      // rows left alone because no justified value existed
unsigned g_dataRowsSeen = 0;
unsigned g_portraitCaptures = 0;
// --- the per-row portrait plan's own counters ------------------------------------------
// `g_imageRowsTable` / `g_imageRowsEngine` count the portrait writes by their SOURCE, so a log
// reader can tell "this row took its own tracked art" from "this row took the engine's captured
// path" without parsing the per-row labels, and `g_portraitCollisions` counts the updates a
// shared portrait refused. The last one must stay 0: it is the acceptance property's own
// counter, and the self-test asserts it as well as the refusal it produces.
unsigned g_imageRowsTable = 0;
unsigned g_imageRowsEngine = 0;
unsigned g_portraitCollisions = 0;
// THE HOST'S OWN ART (`hosthero`): how many rows took the art THIS MODULE DECLARED rather than the
// one the engine built. It is the counter that answers "did the operator's key actually reach the
// panel?" without parsing a single fill line, and it must stay 0 whenever the key is `none`.
unsigned g_hostArtRows = 0;
unsigned g_reentrant = 0;          // nested tail hits refused by write latch
unsigned g_guardCounts[16] = { 0 };
// The self-test redirects the read-only session-global seam to a fixture;
// the game path retains the engine global.
unsigned g_sessionGlobalVa = kSessionGlobalVa;
unsigned g_sessionShapeCalls = 0;        // plan attempts that reached the session read
unsigned g_sessionShapeZero = 0;         // ... whose reading was the measured LOCAL one
unsigned g_sessionShapeHeld = 0;         // ... refused (either direction)
unsigned g_sessionShapeUnreadable = 0;   // ... refused because a field could not be read
unsigned g_sessionShapeNotZero = 0;      // ... refused because the engine formed the session
unsigned g_sessionLastCount = 0;         // the last count READ (0 when nothing was read)
unsigned g_histBaseline = 0;
bool     g_histBaselineSet = false;
// Retain the first accepted layer counts for diagnostic comparison.
unsigned g_firstRecCount = 0, g_firstElCount = 0;
bool     g_firstLayerSet = false;

// Set by a successful install, and read by patch guard on every fill: the site, the resume
// instruction and the engine's two writers were the analysed bytes when this process
// started. Declared here because the guard that reads it is above the patch machinery.
bool g_siteVerified = false;
bool g_installed = false;
bool g_disabled = false;

void CountGuard(int g) {
    if (g >= 0 && g < 16) ++g_guardCounts[g];
}

// Capture the engine portrait into module storage; the narrow writer copies
// the captured bytes into the destination string object it owns.
char g_portrait[kMaxPortraitChars + 1u] = { 0 };
unsigned g_portraitChars = 0;
bool g_portraitValid = false;
const char* g_portraitSrc = "none";

// --- THE ADAPTER IDENTITY SET: the host's own place and the two companions ----
//
// The all-placeholder publisher includes the host as row 0. The presentation
// table therefore includes the host place plus two companion entries.
//
// THE HOST NAME IS READ, NEVER INVENTED. Entry 0's name is the one the engine's own DATA row
// carried (`g_hostNameW`, captured from that row's `+0x00`, which is the field this module reads
// and never writes). Until a data row has been seen the adapter cannot know the host's name, so
// it fills nothing and says so - the visible party is never given an invented host. The
// companions' entries are the tracked literals, unchanged, so `AI Companion 1` / `AI Companion 2`
// stay distinct and stay the same strings the rest of the project uses.
const unsigned kAdapterRows = 3u;      // the panel's own three rows: host, companion 1, companion 2
const unsigned kHostNameUnitsMax = 64u;
wchar_t  g_hostNameW[kHostNameUnitsMax + 1u] = { 0 };
char     g_hostNameA[kMaxNameUnits + 1u] = { 0 };
unsigned g_hostNameUnits = 0u;

// The host name as a plan-able source. Valid only once a data row has been seen.
bool HostNameReady() { return g_hostNameUnits != 0u; }

// --- THE MODULE'S OWN ADAPTED PLACE: who may take the host's identity back --------------
//
// THE PROBLEM THIS SOLVES, and why it is an ORDERING rule rather than a shape rule. The
// engine's own DATA row and a row THIS MODULE has already adapted cannot be told apart by
// their contents: after the adapter's first fill both carry the engine's DATA-kind pair
// (`+0x30 = 1`, `+0x31 = 0`), a name and a portrait. A shape test would therefore either
// write the host's identity into the engine's own DATA row (forbidden in every field) or
// refuse to write it into the module's own adapted row (which is the feature).
//
// WHAT ACTUALLY DISTINGUISHES THEM IS WHO PUT THE ROW THERE - and that the module knows:
//
//   * when the ENGINE publishes the host's DATA row, the module only READS it: nothing in
//     this module ever writes that row, so its place is never "adapted";
//   * the module may only fill a row that is NOT the engine's DATA row (the row pass skips
//     that one and plans nothing for it), and it marks the host's published place as adapted
//     - and only then does a later publish of that place become eligible for the identity.
//
// So "the place carries the module's adaptation" is a fact the module OWNS, not a property it
// infers from bytes: it is set only from the fill path, never from a read, and it is cleared
// whenever the `kindbytes` switch is off - so a baseline run can never inherit it, and a
// process in which the module never filled anything can never take the identity anywhere.
bool g_adaptedHostPlace = false;

// --- THE HOST'S REMAINING IDENTITY: the engine's own DATA-arm values, remembered ------
//
// WHY. When the adapter publishes all three rows as placeholders after the engine's own
// `OnVisibilityChanged -- visible: 0`, it re-publishes through the EMPTY-SETTER arm
// (0x0048FC8B -> 0x0048E541), which writes the invite text and the `+0x30`/`+0x31` pair and
// NOTHING ELSE - so the level text, the gem/badge and the seven wargear cells are simply
// never written in the arm the visible lobby is drawn from. They are not "empty in the
// engine"; they are absent from that arm. The only legitimate source for them is therefore
// the engine's own DATA row, and the only legitimate write is the engine's own writer.
//
// Each buffer copies a well-formed, non-empty value from the host DATA row.
// If its validity flag is false, leave the corresponding field engine-owned.
//
// THE ORDERING CONTRACT. A capture may only ever come from the DATA row, and a re-apply may
// only ever go to a row that is NOT a data row (see `fillIdent` in the plan): the engine's
// own identity for the host's row is still never second-guessed, and the re-apply exists
// solely for the all-placeholder publish that replaced it.
unsigned g_identCaptures = 0;      // updates that actually captured a new identity
unsigned g_identUpdates = 0;       // updates whose re-apply wrote at least one field
unsigned g_identCellsWritten = 0;  // wargear cell writes, total (cap 7 per update)
// --- THE AI COMPANION ROWS' OWN PRESENTATION (`airow`), as the module's own counters -------
// One line of arithmetic a case can read without parsing a single fill line: how many companion
// rows took the presentation, how many of them really got a level TEXT (a formatter that produced
// nothing costs the row its level and nothing else), and how many gear-cell writer calls that was.
unsigned g_aiRowsWritten = 0;
unsigned g_aiLevelWrites = 0;
unsigned g_aiCellWrites = 0;
wchar_t  g_identLevelW[kMaxLevelTextUnits + 1u] = { 0 };
char     g_identLevelA[kMaxLevelTextUnits + 1u] = { 0 };
unsigned g_identLevelUnits = 0u;
char     g_identGem[kMaxIdentChars + 1u] = { 0 };
unsigned g_identGemChars = 0u;
char     g_identBadge[kMaxIdentChars + 1u] = { 0 };
unsigned g_identBadgeChars = 0u;
char     g_identCell[kWargearCells][kMaxIdentChars + 1u];
unsigned g_identCellChars[kWargearCells] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u };
unsigned g_identWord2C = 0u;       // the DATA row's `+0x2C` int, read verbatim
unsigned g_identWordA0 = 0u;       // ... and its `+0xA0` (eliteLevel)
// The two `captured` flags are NOT one flag: they answer two different questions and the
// self-test drives each direction.
//   * `g_identTextValid` - does the module KNOW a level text? It becomes true only from a real
//     capture that carried one, and a later publish that carries nothing (the engine's empty
//     setter rewrites none of these fields, so this is the synthetic case) does not take that
//     knowledge away: the module re-applies what it knows, and KNOWS ONLY WHAT IT READ.
//   * `g_identIntsValid`  - ... and the same for the two 4-byte ints, which are read as a pair.
// Each flag gates its own field's write, so a field the engine never wrote is never written
// back either, and a field that was captured once keeps coming back on every publish.
bool g_identTextValid = false;
bool g_identIntsValid = false;
// THE LAST ROW a capture was taken from (0 = none yet), for the log, and THE MASTER FLAG: has
// this module ever read the host's identity out of the engine's own DATA row? It is what makes
// "there is something to re-apply" a fact rather than an assumption - a publish with no data
// row of its own (the all-placeholder one the visible lobby is drawn from) still re-applies,
// while a process in which no data row was ever seen writes nothing.
unsigned g_identSrcRow = 0u;
bool g_identKnown = false;
#if defined(LSS_UNIFIED_RUNTIME)
// This capture is solely for the currently published lobby. It does not
// reuse the editor's selected hero or participate in Start/match ownership.
lss::lobby::HostLobbyContext g_hostLobbyCapture = {};
unsigned g_hostLobbyHero = lss::lobby::kHostLobbyNoHero;
bool g_hostLobbyEpochKnown = false;

void ResetHostLobbyCapture(const lss::lobby::HostLobbyContext& epoch) {
    g_hostLobbyCapture = epoch;
    g_hostLobbyEpochKnown = true;
    g_hostLobbyHero = lss::lobby::kHostLobbyNoHero;
    // This serial invalidates display identity only; it is never a hero ID.
    // The established native name/portrait/badge capture is left unchanged.
}
#endif

// ===========================================================================
// 9. THE FILL: plan everything, then commit - or write nothing
// ===========================================================================
struct VpRowPlan {
    unsigned rowVa;
    unsigned emptyIndex;     // which EMPTY row this is, in vector order (0-based)
    unsigned nameSrcVa;      // the wide buffer the engine's writer will read
    unsigned nameUnits;
    bool     fillName;
    bool     emptyNameOnly; // accepted product-AI absence: clear left name, no occupied-row art
    bool     fillImage;
    // THE PORTRAIT THIS ROW WILL CARRY (`+0x14`), resolved per row: the k-th companion row's
    // OWN table entry's art, and - only for the host's place - the engine's own captured
    // path when the tracked table has no entry that applies to it. `imgSrcChars` is 0 for a
    // row this update leaves EMPTY, which is what makes "not written" visible in the plan.
    // The module owns every buffer this points at (its own literals or its own capture).
    unsigned imgSrc;
    unsigned imgSrcChars;
    // ... and WHERE that value came from, per row, for the log: `table` (this row's own tracked
    // entry), `engine_data_row` (the host's place, the engine's own captured path) or
    // `host_chosen` (the `hosthero` key: the art THIS MODULE declared for the host's row). The
    // commit itself never branches on it - it writes `imgSrc` - so this is provenance only.
    char     imgSrcKind[16];
    // THE HOST'S OWN ART (`hosthero`), true on the ONE row this update resolved as the host's
    // place and whose `+0x14` the module itself declares. It is what makes
    // "the module chose both sides of this clash" decidable at the collision check, so a
    // host/companion clash is never reported as the engine's own collision.
    bool     hostArt;
    bool     fillKind;       // plan the kind bytes +0x30/+0x31
    // THE IDENTITY RE-APPLY (host row only, and never a data row). True only when this row
    // IS the row the host's place was published at AND the engine's own identity was
    // captured, so every field the commit writes below is a verbatim copy of an engine
    // value. `identSrcVa`/`identUnits` are the wide level text's source; the narrow fields
    // and the two ints come from the module globals, each behind its own validity flag.
    bool     fillIdent;
    bool     adaption;       // this published place is the engine's own placeholder, or the
                             // module's already-adapted one (the identity gate's second half)
    // THE AI COMPANION ROW'S OWN PRESENTATION (`airow`), planned beside the name it belongs to:
    // WHICH tracked companion this row IS (-1 for the host's own place, which is never one), and
    // whether this update writes the persisted level into `+0x20` and the neutral placeholders
    // into the seven cells. `aiLevelUnits` is the engine-formatted text's length - 0 means the
    // formatter produced nothing and the level field is left exactly as the engine wrote it.
    int      companion;
    bool     fillAi;
    unsigned aiLevelUnits;
    unsigned aiCells;
    // Resolve neutral gear at planning time and carry its source with the plan.
    const char* aiGear;
    const char* aiGearSrc;
    // THE CONFIGURED AI_CUSTOM PORTRAIT's own outcome for THIS row: 0 when this update resolved
    // that companion's configured art (or when the companion is simply not configured - the normal
    // AI_RANDOM state), otherwise 1 + the index of the reason in `kAiCustomRefusals`. A refusal
    // here leaves `imgSrc`/`imgSrcChars` UNTOUCHED - the row keeps the value the tracked table gave
    // it (the neutral avatar) or nothing at all - so "refused by name" and "nothing was written"
    // are the same fact about the bytes.
    unsigned aiCustomReason;
    unsigned publishIndex;   // where this row sits in the PUBLISHED order (the host's place)
    unsigned identUnits;
    unsigned identSrcVa;
    unsigned kind30, kind31; // ... with the engine's own DATA-row values
    // A row declared OPEN or HUMAN is not an AI companion and remains native.
    bool     skipped;
    const char* skipWhy;
    unsigned wasByte30;
    unsigned wasByte31;
    unsigned wasNameUnits;   // what the row's +0x00 held before
    char     wasName[kMaxNameUnits + 1u];
    char     srcName[kMaxNameUnits + 1u];
};

// --- the reach of the distinctness rule: which rows may share a portrait ----------------
// The acceptance property is "no two OCCUPIED rows carry the same portrait STRING". A row this
// update fills is occupied, and so is the engine's own DATA row (the host's) - but a row whose
// `+0x14` is left EMPTY is not: it stays the engine's own placeholder, which draws no portrait.
// The distinctness check below compares the FINAL values of exactly these rows.
bool RowPortraitOccupied(const VpRowPlan& rp) {
    if (rp.emptyNameOnly) return false;
    return rp.fillName || rp.wasByte31 == kDataRowByte31;
}

// --- WHICH ENTRY a colliding row stands for, as a bounded name --------------------------
// The refusal must NAME the two entries whose art would have been shared, and it must name them
// by what they ARE rather than by a row index a reader has to look up:
//   * `host:<token>`   - the row the module itself declared the host's art for (`hosthero`);
//   * `companion:<name>` - a row that resolved a tracked table entry (its own ASCII name);
//   * `engine_row`     - the engine's own DATA row, whose `+0x14` this module did NOT choose.
// The distinction is the whole point of the classification: a clash between two values the module
// chose is this module's own defect (`host_portrait_collision`), while a clash against
// `engine_row` is the one input the module does not choose (`portrait_row_collision`).
// Bounded in both directions: the piece is formatted into its own buffer and copied with a
// length-limited copy, so a long companion name can never overrun the refusal's own field.
const unsigned kCollisionDetailMax = 120u;
void CollisionEntryLabel(const VpRowPlan& rp, char* out, unsigned cap) {
    out[0] = '\0';
    if (cap == 0u) return;
    if (rp.hostArt) {
        char piece[48];
        _snprintf(piece, sizeof(piece) - 1u, "host:%s", HostHeroToken(g_hostHero));
        piece[sizeof(piece) - 1u] = '\0';
        lstrcpynA(out, piece, cap);
        return;
    }
    // ... and `!rp.fillName` is what keeps an ADAPTED published row - one this module filled in an
    // earlier update, whose kind bytes it set to the engine's DATA pair - from being reported as
    // the engine's own untouched row. Only a row that is a DATA row AND is not filled this update
    // is the engine's.
    if (rp.wasByte31 == kDataRowByte31 && !rp.fillName) { lstrcpynA(out, "engine_row", cap); return; }
    if (rp.fillName) {
        char piece[64];
        _snprintf(piece, sizeof(piece) - 1u, "companion:%s", rp.srcName);
        piece[sizeof(piece) - 1u] = '\0';
        lstrcpynA(out, piece, cap);
        return;
    }
    lstrcpynA(out, "unknown_row", cap);
}

struct VpPlan {
    unsigned descriptorVa;
    unsigned descBegin, descEnd, descCap;
    unsigned rows;           // rows in the vector
    unsigned rowCeiling;     // how many of them this update will look at (<= kMaxRows)
    unsigned gi, slotsVa, slotCount;   // the participant CENSUS route (row mapping guard), readable only
    unsigned dataRows, emptyRows;   // the engine's two row kinds, counted (roster guard)
    int      hostRow;        // the index of the ENGINE's data row treated as the host's (-1)
    // THE HOST'S OWN PUBLISHED PLACE, as ONE value the whole update reads: the index of the
    // engine's own DATA row when this publish carries one, the FIRST empty row when the adapter
    // names the host himself (the all-placeholder publish - see `RowRole`), and -1 when this
    // publish has no host place at all (no data row and no adapter). It is the same fact
    // `RowRole` encodes, kept beside it so the AI presentation can be checked against it and the
    // log can print it, instead of a reader having to infer it from `host_row` (which is -1 on
    // exactly the publish where the host place matters).
    int      hostPlace;
    unsigned gm, recCount, elCount, recCap, elCap;   // the participant model (participant guard)
    unsigned dataRowVa;
    bool nativeHostPortraitCaptured;
    // THE IDENTITY CAPTURE (see the module globals): where the engine's own DATA row was,
    // whether the host's identity has been READ at all, and which published row may take the
    // re-apply. `identValid` is the master gate the commit's per-row flag is derived from, so
    // the commit cannot write a field the module never captured - and the two `Known` flags
    // say, per field, whether there is a value to write back at all.
    unsigned identRow;       // the row index the identity was captured from (0 if none)
    unsigned identValid;     // 1 once the host's identity has been READ from a data row
    unsigned identPublishRow;// the 0-based PUBLISHED row the re-apply is allowed to target
    bool     identTextKnown; // ... and whether a level text is known (g_identTextValid)
    bool     identIntsKnown; // ... and whether the two ints are known (g_identIntsValid)
    unsigned histSum;
    unsigned slotsSum;       // the slot-census sum, 0 while the table does not exist yet
    unsigned rowsEmpty;
    unsigned kindPlanned;    // rows whose kind bytes this update will write (switch ON only)
    unsigned identPlanned;   // rows whose IDENTITY this update will re-apply (0 or 1)
    // THE AI COMPANION ROWS' OWN PRESENTATION (`airow`): how many companion rows this update will
    // give the persisted level and the seven neutral placeholders, and how many cells that is.
    unsigned aiRows;
    unsigned aiCells;
    unsigned mapLen;         // how much of `rowmap` is written (it is built in two passes)
    char     rowmap[kRowMapMax];              // `data@0="HostPlayer"|empty@1=...|empty@2=...`
    char     hostName[kMaxNameUnits + 1u];    // the engine's own DATA row's +0x00, READ ONLY
    VpRowPlan row[3];
};

struct VpReport {
    int      code;
    const char* why;         // THE SUB-BRANCH that refused, so no refusal is silent
    unsigned call;
    unsigned descriptorVa;
    unsigned descBegin, descEnd, descCap;
    unsigned rows;
    unsigned filled;
    unsigned namesWritten;
    unsigned imagesWritten;
    unsigned imagesSkipped;
    unsigned kindWritten;
    const char* imageSource;
    // THE PER-ROW PORTRAIT SOURCE (`+0x14`), one label per published row, in vector order:
    // `table` (that row's own tracked entry's art), `engine_data_row` (the engine's own captured
    // path, on the host's place), `empty` (an occupied row this update leaves alone because it has
    // no value for it) or `none` (not an occupied row). The distinctness verdict, and how much
    // path text the update actually wrote, are recorded with it.
    const char* imageRow[3];
    unsigned imgWrites;        // rows this update plans a portrait write for
    unsigned imgChars;         // ... and the characters of portrait path they carry
    unsigned portraitCollisions;  // occupied rows that would have shared one portrait (must be 0)
    // --- THE CONFIGURED AI_CUSTOM PORTRAIT (`aicustom`), as the log sees it -------------------
    // `aiCustomWrites` is how many companion rows took the CONFIGURED hero's own art this update
    // (0 or 1 per companion, and 0 whenever the key is off), and `aiCustomRefused` counts the
    // companions whose configured portrait could NOT be drawn - each of which states its own
    // reason in `aiCustomWhy[k]` ("drawable" when there was nothing to refuse). The pair is what
    // makes "the portrait is not on the row" diagnosable: a case can tell a wire that did not
    // happen from a hero this build cannot name, without a screenshot.
    unsigned aiCustomWrites;
    unsigned aiCustomRefused;
    const char* aiCustomWhy[kCompanionRows];
    const char* aiCustomHero[kCompanionRows];
    // --- THE HOST'S OWN ART (`hosthero`), as the log sees it ---------------------
    // `hostArtWrites` is how many rows the commit actually gave the DECLARED host art (0 or 1:
    // exactly one row can be the host's place), and `hostCollisions` is how many colliding pairs
    // involved a row whose art THIS MODULE chose. The verdict the refusal takes is decided by that
    // number, and `collision` names the two entries for a reader of the log.
    unsigned hostArtWrites;
    unsigned hostCollisions;
    char     collision[kCollisionDetailMax];
    const char* nameSource;  // where the written names came from: "table", or "none"
    unsigned gm, recCount, elCount, recCap, elCap;
    unsigned dataRows, emptyRows;
    unsigned histSum;
    unsigned slotsSum;       // the slot census (0 = the participant table is not built yet)
    int      hostRow;        // which row index was treated as the host's own (the data row)
    // ... and the host's own PUBLISHED PLACE as the module itself resolves it (see the plan's
    // `hostPlace`): the log prints it, so `ident_row=0` beside `host_place=0` says in one glance
    // that the identity write went to the HOST's place - and never to a companion row.
    int      hostPlace;
    unsigned srcRow;         // which row a mapping refusal was about
    char     rowmap[kRowMapMax];   // `data@i="name"|empty@j=AI Companion 1|...`
    char     hostName[kMaxNameUnits + 1u];   // the DATA row's own +0x00 name (read only)
    unsigned emptyIdx[3];          // per row: which table entry an EMPTY row selects
    char     rowName[3][kMaxNameUnits + 1u]; // per row: the name it carries (was / will)
    unsigned firstWasUnits;
    char     firstWasText[kMaxNameUnits + 1u];
    char     firstNewText[kMaxNameUnits + 1u];
    unsigned firstByte30, firstByte31;
    unsigned noPartialWrite;   // 1 when this refusal discarded an already-planned row (no-partial-write guard)
    // THE IDENTITY RE-APPLY, as the log sees it: what was captured (per field, so a missing
    // one is visible without a debugger) and what the commit actually wrote.
    unsigned identRow;         // the row the engine's own identity was read from (0 = none)
    unsigned identLevelChars;  // the captured level text's length, 0 when there was none
    unsigned identGemChars;
    unsigned identBadgeChars;
    unsigned identWargearOn;   // how many of the seven cells were captured non-empty
    unsigned identWargearMask; // ... and WHICH ones, one bit per cell (k = bit k)
    unsigned ident2C, identA0; // the two captured ints (valid only with `identInts`)
    unsigned identInts;        // 1 when the two ints were captured
    unsigned identText;        // 1 when a level text was captured
    unsigned identWrites;      // fields the commit wrote on the host's row this update
    unsigned identRowWritten;  // the row that got them (the published 0-based order)
    unsigned identStores;      // ... and how many 4-byte scalar stores were among them
    unsigned identBytes;       // ... and the bytes those stores moved (stores * 4)
    char     identLevel[kMaxLevelTextUnits + 1u];
    // THE AI COMPANION ROWS' OWN PRESENTATION (`airow`), as the log sees it: the rows the commit
    // actually gave a level and/or the placeholders, the two writer counts, and - per companion -
    // the engine's own formatted text with its length. `aiLevelUnits[c] == 0` means the engine's
    // formatter produced nothing for that companion's level and the row's `+0x20` was left alone.
    unsigned aiRowsWritten;
    unsigned aiLevelWrites;
    unsigned aiCellWrites;
    unsigned aiLevelUnits[kCompanionRows];
    const char* aiSource;      // "engine_formattext" when the formatter produced the text
    // Report the planned neutral gear member and whether its overlay was found.
    const char* aiGear;
    const char* aiGearSrc;
    // THE ROW EVERY COMPANION'S PRESENTATION WENT TO, in published order: `<row>:<companion>`
    // joined with `|`. This is the evidence that makes the failure mode "the writes reached the
    // host's row and not the companions' rows" refutable from the LOG ALONE: it names the row
    // each companion's level text and seven cells were written into, and the row it names is the
    // same row `RowIdentity` resolved the companion's NAME onto. Empty when the key is off.
    char     aiRowMap[kAiRowMapMax];
    // --- THE PER-ROW SKIP (`OPEN` / `HUMAN`), as the log sees it ----------------------
    // `aiSkips` is how many companion rows this update left EXACTLY as the engine published them
    // (always 0 unless a slot DECLARED `OPEN`/`HUMAN`), and `aiSkipMap` names those rows in vector
    // order as `<published row>:<companion index>:<declared KIND>`, joined with `|`. The pair is
    // what makes the skip falsifiable from a case's log rather than from a screenshot: a line
    // reading `skipped=1 ai_skip=[1:0:OPEN]` beside `ai_row=[2:1]` says WHICH row was NOT written
    // (and why) and which one was - and the row that is missing from `ai_row=` is the one the
    // engine still draws as `Invite Friend?`.
    unsigned aiSkips;
    char     aiSkipMap[kAiSkipMapMax];
    // THE COUNTER THAT ANSWERS THE OTHER HALF OF THE SAME QUESTION, per update: how many of this
    // update's AI presentation writes landed on the row the module itself calls the HOST's own
    // published place. `AiRowTargetIsCompanion` refuses such a row before the plan keeps it, so a
    // healthy update reports **0** - and a case whose log shows `host_place_writes=0` beside
    // `ai_row=[1:0|2:1]` has PROVEN, from the module's own measurement, that the companions'
    // level and gear did not go to the host's row. It is PRINTED rather than implied because
    // `ident_row=0` on the neighbouring IDENTITY line is the HOST's identity re-apply (a
    // different feature) and has been read twice as if it were this one.
    unsigned aiHostPlaceWrites;
};

// ===========================================================================
// THE ONE ROW -> COMPANION MAPPING (`RowRole`), and the identity it resolves to.
//
// `emptyIndex` is a row's 0-based rank among the EMPTY rows of ONE published vector, in vector
// order, and `dataRows` is how many of the engine's own DATA rows that same vector carries. The
// answer is that row's ROLE, and it is the module's single source of truth for the mapping:
//
//   `kRowRoleHostPlace` - the HOST's own published place. It carries the host's name and it may
//                         never carry a companion's name, level or gear. When the publish has no
//                         DATA row of its own (the engine's post-visibility all-placeholder
//                         publish, which is the update the visible lobby is drawn from) the host
//                         has no row of his own, so the ADAPTER IDENTITY SET is used and entry 0 -
//                         the host's own name, read off the engine's DATA row and never invented -
//                         goes to the FIRST empty row. That is the host directive's required order:
//                         row 0 the host, row 1 `AI Companion 1`, row 2 `AI Companion 2`.
//   `kRowRoleCompanion + k` - the k-th tracked companion (`kCompanionTable[k]`). WITH the engine's
//                         own DATA row present the k-th EMPTY row is the k-th companion (the data
//                         row is the host's and is never written); with the adapter on and no data
//                         row the companion rank is shifted by the host's place above.
//   `kRowRoleNone`      - an empty row this module has no tracked entry for. It names no row, and
//                         `RowIdentity` refuses the whole update rather than invent one.
//
// Use one row-mapping decision for planning and commit so diagnostics and
// native writes refer to the same companion identity.
const int kRowRoleHostPlace = -1;
const int kRowRoleNone      = -2;
const int kRowRoleCompanion = 0;    // + k = the k-th tracked companion

int RowRole(unsigned emptyIndex, unsigned dataRows) {
    if (dataRows == 2u) {
        unsigned activeComp = 1u;
        if (emptyIndex == 0u && TwoHumanOpenAiActiveCompanion(g_productSessionState, &activeComp)) {
            return kRowRoleCompanion + (int)activeComp;
        }
        return kRowRoleNone;
    }
    if (g_kindBytes != 0u && dataRows == 0u) {
        if (emptyIndex == 0u) return kRowRoleHostPlace;
        const unsigned k = emptyIndex - 1u;
        if (k >= kCompanionRows) return kRowRoleNone;
        return kRowRoleCompanion + (int)k;
    }
    if (emptyIndex >= kCompanionRows) return kRowRoleNone;
    return kRowRoleCompanion + (int)emptyIndex;
}

// Pick the identity a row will carry, from the role `RowRole` gives it.
//
// THE IDENTITY IS A WHOLE TABLE ENTRY, not a name: `out->portrait` is the k-th companion's OWN
// `+0x14` art (see `kCompanionTable`), so a row's name and its portrait come from the same place
// and cannot be resolved from two different entries. The host's place carries NO portrait through
// this path - there is no table entry for him, and the art he draws is the engine's own captured
// path - which the per-row image plan below resolves and the distinctness check then proves.
//
// `companionOut` is the SAME resolution seen from the other side, and it is the ONLY place the
// row -> companion mapping exists: `-1` for the host's own place (which carries no companion
// record at all) and otherwise the k of `kCompanionTable[k]` whose name, art, level and gear this
// row takes. The level and the gear therefore cannot come from a different companion than the
// name - a second, separately written mapping is exactly what would allow it.
bool RowIdentity(const VpPlan& plan, const VpRowPlan& rp, CompanionName* out, int* companionOut) {
    if (companionOut) *companionOut = -1;
    const int role = RowRole(rp.emptyIndex, plan.dataRows);
    if (role == kRowRoleHostPlace) {
        if (!HostNameReady()) return false;
        out->text = g_hostNameW;
        out->units = g_hostNameUnits;
        out->ascii = g_hostNameA;
        // THE HOST'S OWN PLACE has no table entry, so it takes no portrait from the table: its
        // own entry is the engine's captured path, and the field is resolved per row in the
        // image plan below (`imgSrcChars == 0` on this path).
        out->portrait = 0;
        return true;
    }
    if (role == kRowRoleNone) return false;
    const unsigned k = (unsigned)(role - kRowRoleCompanion);
    *out = kCompanionTable[k];
    if (companionOut) *companionOut = (int)k;
    return true;
}

// ===========================================================================
// THE AI PRESENTATION'S TARGET RULE, and the seam that drives its refusing direction.
//
// A row may take a companion's LEVEL and its seven GEAR CELLS only when every one of these holds:
//
//   * the SAME resolution that named the row called it a tracked companion row
//     (`rp.companion` in `[0, kCompanionRows)`) - so the level and the gear come from the very
//     companion whose NAME the row carries, never from another companion and never from a row
//     this update did not resolve;
//   * the row's name source IS that companion entry's own literal (`kCompanionTable[k].text`) -
//     the name buffer's ADDRESS, not a text comparison, so a copy that happened to spell the same
//     words cannot pass;
//   * the row is NOT the host's own published place (`plan.hostPlace`).
//
// Check the target row independently of the mapping gate so host-row writes
// are refused. The function pointer lets the self-test exercise refusal and
// is restored before the test ends.
bool AiRowTargetIsCompanion(const VpPlan& plan, const VpRowPlan& rp) {
    if (rp.companion < 0 || (unsigned)rp.companion >= kCompanionRows) return false;
    if (rp.nameSrcVa != (unsigned)(ULONG_PTR)kCompanionTable[(unsigned)rp.companion].text) return false;
    if (rp.nameSrcVa == (unsigned)(ULONG_PTR)g_hostNameW) return false;
    if (plan.hostPlace >= 0 && (int)rp.publishIndex == plan.hostPlace) return false;
    return true;
}
bool (*g_aiRowTargetCheck)(const VpPlan&, const VpRowPlan&) = &AiRowTargetIsCompanion;


const unsigned kMaxRows = 3u;   // the panel's own three rows

bool g_inFill = false;          // write latch's latch: one fill per panel update

// ---- the row map, bounded ---------------------------------------------------
// `data@<i>="<name>"` for the engine's own data row and `empty@<j>=<companion>` for each
// empty row, in VECTOR ORDER, joined with `|`. Bounded in BOTH directions: a piece that will
// not fit refuses the update (`rowmap_overflow`) rather than truncating the evidence. The map
// is what a reviewer checks the screenshot against, so a partial map would be worse than none.
bool VpRowMapAppend(char* map, unsigned cap, unsigned* len, const char* piece) {
    unsigned n = *len;
    if (n != 0u) {
        if (n + 1u >= cap) return false;
        map[n++] = '|';
    }
    for (unsigned i = 0; piece[i]; ++i) {
        if (n + 1u >= cap) return false;
        map[n++] = piece[i];
    }
    map[n] = '\0';
    *len = n;
    return true;
}

// The second half of the map: the `data@<i>` entry is REPLACED IN PLACE by
// `data@<i>="<name>"` once the engine's own row has been read, so a reader sees the name the
// engine itself put there. The `empty@` entries never need this: their companion name is
// known from the index alone. Bounded exactly - a replacement refuses rather than truncates.
bool VpRowMapReplaceData(char* map, unsigned cap, unsigned index, const char* withName) {
    char want[16];
    _snprintf(want, sizeof(want) - 1u, "data@%u", index);
    want[sizeof(want) - 1u] = '\0';
    const unsigned wantLen = (unsigned)lstrlenA(want);
    unsigned head = 0;
    bool found = false;
    for (unsigned i = 0; map[i] && !found; ) {
        unsigned e = i;
        while (map[e] && map[e] != '|') ++e;
        const unsigned len = e - i;
        if (len == wantLen) {
            bool same = true;
            for (unsigned k = 0; k < len; ++k) if (map[i + k] != want[k]) { same = false; break; }
            if (same) { head = i; found = true; break; }
        }
        i = (map[e] == '|') ? e + 1u : e;
    }
    if (!found) return false;
    const char* tail = map + head + wantLen;
    char out[kRowMapMax];
    unsigned n = 0;
    // A replacement may never GROW the map: it must fit in the room the placeholder occupied.
    // (The caller's own bound already made the placeholder smaller than the new text, so this
    // is a belt-and-braces check on the same invariant.)
    if (head + (unsigned)lstrlenA(withName) + (unsigned)lstrlenA(tail) + 1u > cap) return false;
    for (unsigned i = 0; i < head; ++i) out[n++] = map[i];
    for (unsigned i = 0; withName[i]; ++i) out[n++] = withName[i];
    for (unsigned i = 0; tail[i]; ++i) out[n++] = tail[i];
    out[n] = '\0';
    for (unsigned i = 0; i <= n; ++i) map[i] = out[i];
    return true;
}

// ---- the site's own derivation, re-checked at runtime ----------------------
// The engine's own instruction after this module's window must still be the publisher
// call, and the producer call before it must still be the dispatcher: the window is only
// meaningful as "after the rows exist, before the publisher reads them", and both halves
// of that sentence are the two call instructions around it.
unsigned CallTargetOf(unsigned callVa) {
    if (!PageCovers(callVa, 5u)) return 0u;
    const unsigned char* p = (const unsigned char*)(ULONG_PTR)callVa;
    if (p[0] != 0xE8) return 0u;
    int rel = 0;
    for (unsigned i = 0; i < 4u; ++i) rel |= (int)p[1u + i] << (8 * i);
    return (unsigned)(callVa + 5u + (unsigned)rel);
}

bool CallTargetIs(unsigned callVa, unsigned want) {
    return CallTargetOf(callVa) == want;
}

bool SiteResumeIntact() {
    return BytesMatch(kResumeVa, kResumeBytes, sizeof(kResumeBytes)) &&
           CallTargetIs(kResumeVa, kPublisherVa) &&
           CallTargetIs(kWrapDispatcherCallVa, kDispatcherVa);
}

// The site's own derivation, behind a seam: in the game these bytes are the engine's, and in
// the self-test host they are not mapped at all - the same reason the three readers above are
// seams. The flag is what the guard reads, so the branch is drivable by name in the host.
bool (*g_siteResumeCheck)() = &SiteResumeIntact;

// ---- the plan phase -------------------------------------------------------
// Every read is guarded, every range is proved before it is used, and a refusal leaves the
// plan's `fillName`/`fillImage`/`fillKind` flags alone (they start false). Every refusal
// names its sub-branch in `rep->why`, so a log line never leaves a reader guessing which
// condition fired.
int VpFillPlan(const unsigned long* frame, VpPlan* plan, VpReport* rep) {
    // --- image guard: the image this module was installed into is the analysed build ----
    if (!g_shaChecked || !g_shaOk) {
        rep->why = "image_not_checked";
        rep->code = kGuardImageSha256;
        return kGuardImageSha256;
    }
    // --- patch guard: the site is still this module's own window, and the engine's own
    //     instruction after it is still the publisher call (the runtime half of the
    //     derivation: the window means nothing if what follows it moved) ------------
    if (!g_siteVerified) {
        rep->why = "site_not_verified_at_install";
        rep->code = kGuardSiteSignature;
        return kGuardSiteSignature;
    }
    if (!g_siteResumeCheck()) {
        rep->why = "resume_is_not_the_publisher_call";
        rep->code = kGuardSiteSignature;
        return kGuardSiteSignature;
    }
    // write latch admits at most one fill per update and refuses reentrant writes.
    if (frame == 0) {
        rep->why = "frame_null";
        rep->code = kGuardFrameUnreadable;
        return kGuardFrameUnreadable;
    }
    const unsigned frameVa = (unsigned)(ULONG_PTR)frame;
    const unsigned descriptorVa = frameVa - kWrapDescDisp;
    plan->descriptorVa = descriptorVa;
    rep->descriptorVa = descriptorVa;

    // --- range guard: the descriptor's own three words ---------------------------------
    if (!PageCovers(descriptorVa, kDescWordsSize)) {
        rep->why = "descriptor_unreadable";
        rep->code = kGuardRangeChecked;
        return kGuardRangeChecked;
    }
    plan->descBegin = *(const unsigned*)(ULONG_PTR)(descriptorVa + kDescBeginOff);
    plan->descEnd   = *(const unsigned*)(ULONG_PTR)(descriptorVa + kDescEndOff);
    plan->descCap   = *(const unsigned*)(ULONG_PTR)(descriptorVa + kDescCapOff);
    rep->descBegin = plan->descBegin; rep->descEnd = plan->descEnd; rep->descCap = plan->descCap;
    if (plan->descBegin == 0u || plan->descEnd < plan->descBegin || plan->descCap < plan->descEnd) {
        rep->why = "descriptor_words";
        rep->code = kGuardRangeChecked;
        return kGuardRangeChecked;
    }

    // --- vector guard: the vector is an exact, non-zero whole number of 0xB8 rows --------
    const unsigned delta = plan->descEnd - plan->descBegin;
    if (delta == 0u || (delta % kRowStride) != 0u) {
        rep->why = "vector_not_whole_rows";
        rep->code = kGuardVectorCount;
        return kGuardVectorCount;
    }
    plan->rows = delta / kRowStride;

    // --- row bound guard: the walk is bounded by the panel's own three rows ------------------
    if (plan->rows > kMaxRows) {
        rep->why = "rows_over_three";
        rep->code = kGuardRowBound;
        return kGuardRowBound;
    }
    plan->rowCeiling = plan->rows;

    // --- range guard: the whole row span, readable AND writable, in ONE check -----------
    const unsigned span = plan->rows * kRowStride;
    if (!PageCovers(plan->descBegin, span)) {
        rep->why = "row_span_unreadable";
        rep->code = kGuardRangeChecked;
        return kGuardRangeChecked;
    }
    if (!PageWritable(plan->descBegin, span)) {
        rep->why = "row_span_read_only";
        rep->code = kGuardRangeChecked;
        return kGuardRangeChecked;
    }

    // --- the row kinds, read once: roster guard counts them and the MAP depends on them ---
    // `+0x31` is the engine's own row-kind byte (1 = its EMPTY row, 0 = its DATA row), and the
    // SWF-side trace proved it is ALSO the value the publisher appends 7th, i.e. Scaleform's
    // `isInvite`, whose only effects are hiding `rank_txt` and `ready_mc` (the module's own
    // `kindbytes` write of `+0x31:=0` is therefore the "draw me as occupied" write, and `+0x30`
    // is the sibling value appended 6th, Scaleform's `canSelectHero`).
    // A row of neither kind is not this module's business and refuses the update. This is
    // the single pass that decides the whole mapping: from here on a row is either the
    // engine's own data row (never written, the host's) or the k-th empty row (the k-th
    // companion name, in vector order).
    plan->dataRows = 0; plan->emptyRows = 0; plan->hostRow = -1;
    for (unsigned i = 0; i < plan->rowCeiling; ++i) {
        const unsigned rowVa = plan->descBegin + i * kRowStride;
        VpRowPlan& rp = plan->row[i];
        rp.rowVa = rowVa;
        rp.fillName = false; rp.fillImage = false; rp.fillKind = false;
        rp.emptyNameOnly = false;
        rp.kind30 = 0; rp.kind31 = 0;
        rp.emptyIndex = 0; rp.nameSrcVa = 0; rp.nameUnits = 0;
        rp.imgSrc = 0; rp.imgSrcChars = 0; rp.imgSrcKind[0] = '\0';
        rp.hostArt = false;
        rp.wasByte30 = 0; rp.wasByte31 = 0; rp.wasNameUnits = 0;
        // THE IDENTITY RE-APPLY starts OFF for every row of every update: it can only be
        // turned on below, for a row that is NOT the engine's own data row AND whose place in
        // the published order is the one the identity was captured for.
        rp.fillIdent = false; rp.publishIndex = i; rp.adaption = false;
        rp.identUnits = 0; rp.identSrcVa = 0;
        rp.wasName[0] = '\0'; rp.srcName[0] = '\0';
        // ... and the per-row skip (`OPEN`/`HUMAN`) starts OFF for every row of every update: it
        // can only be turned on below, by a DECLARED kind on the companion this row resolved.
        rp.skipped = false; rp.skipWhy = 0;
        unsigned char b31 = 0, b30 = 0;
        if (!PageCovers(rowVa + kRowByte30Off, 2u) || !ReadU8(rowVa + kRowByte31Off, &b31)) {
            rep->why = "row_kind_unreadable";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
        ReadU8(rowVa + kRowByte30Off, &b30);
        rp.wasByte31 = b31;
        rp.wasByte30 = b30;
        if (b31 == kDataRowByte31) {
            ++plan->dataRows;
            if (plan->hostRow < 0) plan->hostRow = (int)i;   // ONE per selected member
            continue;
        }
        if (b31 != kEmptyRowByte31) {
            rep->why = "row_kind_unknown";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
        rp.emptyIndex = plan->emptyRows;   // THE ORDER: 0-based, over the empty rows only
        ++plan->emptyRows;
    }
    plan->rowsEmpty = plan->emptyRows;
    // THE HOST'S OWN PUBLISHED PLACE, decided ONCE for this publish, from the two facts the kind
    // pass just counted, and read by `RowRole`'s callers' own cross-checks and by the log:
    //   * a DATA row is present -> the host's place IS that row (never written, in any field);
    //   * no DATA row and the adapter on -> the host's place is the FIRST empty row, the one
    //     `RowRole` gives `kRowRoleHostPlace`;
    //   * no DATA row and no adapter -> this module names no host place at all (-1), and every
    //     empty row is a companion row or a refusal.
    plan->hostPlace = (plan->dataRows != 0u) ? plan->hostRow
                     : ((g_kindBytes != 0u) ? 0 : -1);

    // Build diagnostic row maps from the same roles as the write plan. A data row
    // is named from engine data; the host place is host@<i>. Populate the report
    // before the plan can refuse so refusal diagnostics retain the map.
    plan->rowmap[0] = '\0';
    plan->mapLen = 0;
    for (unsigned i = 0; i < plan->rowCeiling; ++i) {
        char piece[96];
        const VpRowPlan& rp = plan->row[i];
        if (rp.wasByte31 != kEmptyRowByte31) {
            _snprintf(piece, sizeof(piece) - 1u, "data@%u", i);
        } else {
            const int role = RowRole(rp.emptyIndex, plan->dataRows);
            if (role == kRowRoleHostPlace) {
                _snprintf(piece, sizeof(piece) - 1u, "host@%u=\"%s\"", i,
                          HostNameReady() ? g_hostNameA : "(unknown)");
            } else if (role >= kRowRoleCompanion &&
                       (unsigned)(role - kRowRoleCompanion) < kCompanionRows) {
                _snprintf(piece, sizeof(piece) - 1u, "empty@%u=%s", i,
                          kCompanionTable[(unsigned)(role - kRowRoleCompanion)].ascii);
            } else {
                // THE MAP'S BOUND, enforced BEFORE the table is indexed: one more empty row than
                // the table has names (or a row the adapter layout leaves unnamed). Indices are
                // never read past the table, and the refusal still logs the pairing it would have
                // needed (`empty@<i>=<no tracked name>`).
                _snprintf(piece, sizeof(piece) - 1u, "empty@%u=<no tracked name>", i);
            }
        }
        piece[sizeof(piece) - 1u] = '\0';
        if (!VpRowMapAppend(plan->rowmap, kRowMapMax, &plan->mapLen, piece)) {
            rep->why = "rowmap_overflow";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
    }
    lstrcpynA(rep->rowmap, plan->rowmap, sizeof(rep->rowmap));
    rep->hostRow = plan->hostRow;
    rep->hostPlace = plan->hostPlace;
    rep->nameSource = (plan->emptyRows != 0u) ? kNameSourceTable : kNameSourceNone;
    for (unsigned i = 0; i < 3u; ++i) {
        rep->rowName[i][0] = '\0';
        rep->emptyIdx[i] = (i < plan->rowCeiling) ? plan->row[i].emptyIndex : 0u;
    }

    // Admit only the checked local session shape.
    //
    // Read the persistent session count without calling or writing the engine.
    //
    // A nonlocal or unreadable state refuses; this local guard is not peer
    // interoperability evidence.
    if (!PageCovers(g_sessionGlobalVa, 4u)) {
        ++g_sessionShapeCalls; ++g_sessionShapeUnreadable; ++g_sessionShapeHeld;
        rep->why = "session_global_unreadable";
        rep->code = kGuardSessionUnreadable;
        return kGuardSessionUnreadable;
    }
    {
        unsigned mgr = 0u;
        if (!ReadU32(g_sessionGlobalVa, &mgr) || mgr < 0x00010000u) {
            ++g_sessionShapeCalls; ++g_sessionShapeUnreadable; ++g_sessionShapeHeld;
            rep->why = "session_object_unreadable";
            rep->code = kGuardSessionUnreadable;
            return kGuardSessionUnreadable;
        }
        const unsigned session = mgr + kSessionMatchInternalOff;
        unsigned sessionCount = 0u;
        if (!PageCovers(session + kSessionTableBaseOffset, 4u) ||
            !PageCovers(session + kSessionTableCountOffset, 4u) ||
            !ReadU32(session + kSessionTableCountOffset, &sessionCount)) {
            ++g_sessionShapeCalls; ++g_sessionShapeUnreadable; ++g_sessionShapeHeld;
            rep->why = "session_count_unreadable";
            rep->code = kGuardSessionUnreadable;
            return kGuardSessionUnreadable;
        }
        g_sessionLastCount = sessionCount;
        ++g_sessionShapeCalls;
        if (sessionCount != kShapeSessionCount) {
            ++g_sessionShapeNotZero; ++g_sessionShapeHeld;
            rep->why = "session_count_not_zero";
            rep->code = kGuardSessionNotZero;
            return kGuardSessionNotZero;
        }
        ++g_sessionShapeZero;
    }

    // --- roster guard: the roster the panel was fed for (RE-DERIVED, see the constants) ---
    // The renderer's own source lists are frame-local to the fillers and their frames are
    // gone by this site; what is still observable is their RESULT, the engine's own DATA
    // rows in the published vector - one per selected member. A real multiplayer party
    // commits two or more members, so two or more data rows refuse. This is the same
    // quantity the first form of this guard measured, read where it survives.
    unsigned activeComp = 1u;
    const bool twoHumanActive = (plan->dataRows == 2u && plan->emptyRows == 1u &&
                                 TwoHumanOpenAiActiveCompanion(g_productSessionState, &activeComp));
    const bool threeHumanActive = (plan->dataRows == 3u && plan->emptyRows == 0u &&
                                   ThreeHumanOpenAiActive(g_productSessionState));
    if (!threeHumanActive) {
        if ((plan->dataRows > kDataRowMax && !twoHumanActive) || plan->emptyRows < kEmptyRowMin) {
            rep->why = (plan->dataRows > kDataRowMax && !twoHumanActive)
                           ? "data_rows_over_one"
                           : "no_empty_row";
            rep->code = kGuardRosterCounts;
            return kGuardRosterCounts;
        }
    }

    // --- participant guard: the participant invariant ----------------------------------------
    // WHAT THIS GUARD IS. The engine's participant model is two layers - the member
    // RECORDS vector and the ELEMENTS vector - and this module's whole promise is that it
    // does not touch either. What it can demand at this site is exactly that: the two
    // layers AGREE with each other, both are the engine's own eight-row CAPACITY, neither
    // count runs past its capacity, and the counted-type histogram sum is unchanged from
    // the first update this module accepted.
    //
    // Both participant layers may be empty while the lobby is active; require
    // matching counts and valid capacities rather than a fixed count of eight.
    {
        const unsigned gm = g_gmReader();
        plan->gm = gm; rep->gm = gm;
        if (gm == 0u) {
            rep->why = "gm_null";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        if (!PageCovers(gm, 0x340u)) {
            rep->why = "gm_unreadable";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        unsigned recCount = 0, elCount = 0, recCap = 0, elCap = 0, recFirst = 0, elFirst = 0;
        if (!ReadU32(gm + kRecordsCountOff, &recCount) || !ReadU32(gm + kElementsCountOff, &elCount) ||
            !ReadU32(gm + kRecordsCapOff, &recCap) || !ReadU32(gm + kElementsCapOff, &elCap) ||
            !ReadU32(gm + kRecordsFirstOff, &recFirst) || !ReadU32(gm + kElementsFirstOff, &elFirst)) {
            rep->why = "gm_fields_unreadable";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        plan->recCount = recCount; plan->elCount = elCount;
        plan->recCap = recCap; plan->elCap = elCap;
        rep->recCount = recCount; rep->elCount = elCount;
        rep->recCap = recCap; rep->elCap = elCap;
        if (recCount != elCount) {
            rep->why = "layers_disagree";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        if (recCap != kParticipantRows || elCap != kParticipantRows) {
            rep->why = "layer_capacity";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        if (recCount > recCap || elCount > elCap) {
            rep->why = "count_over_capacity";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        if (recCount != 0u && (recFirst == 0u || elFirst == 0u)) {
            rep->why = "layer_storage_null";
            rep->code = kGuardParticipantInvariant;
            return kGuardParticipantInvariant;
        }
        if (!g_firstLayerSet) {
            g_firstRecCount = recCount; g_firstElCount = elCount; g_firstLayerSet = true;
        }
    }

    // --- row mapping guard. Validate row mapping and participant census -----------------
    // Match empty rows to bounded companion entries and validate their writable
    // name and portrait fields. The slot table may be absent; when present,
    // validate its count, storage and readable types. The kindbytes option permits
    // the panel's bounded all-placeholder shape while retaining host ownership.
    const unsigned emptyCeiling = (g_kindBytes != 0u) ? kMaxRows : kCompanionSlotsMax;
    if (plan->emptyRows > emptyCeiling) {
        rep->why = "empty_rows_over_table";
        rep->code = kGuardScenarioRows;
        return kGuardScenarioRows;
    }
    // With kindbytes enabled, allow the bounded all-placeholder panel shape.
    // Only owned rows receive the native DATA byte pair; all range, mapping,
    // one-write and non-target identity guards still apply.
    {
        const unsigned root = g_rootReader();
        if (root == 0u) {
            rep->why = "root_null";
            rep->code = kGuardScenarioRows;
            return kGuardScenarioRows;
        }
        const unsigned gi = root + kGiRootOffset;
        if (!PageCovers(gi + kGiSlotsPtr, 8u)) {
            rep->why = "gi_unreadable";
            rep->code = kGuardScenarioRows;
            return kGuardScenarioRows;
        }
        plan->gi = gi;
        plan->slotsVa = *(const unsigned*)(ULONG_PTR)(gi + kGiSlotsPtr);
        plan->slotCount = *(const unsigned*)(ULONG_PTR)(gi + kGiSlotCount);
        plan->slotsSum = 0;
        if (plan->slotCount != 0u) {
            if (plan->slotCount != kSlotCountMax) {
                rep->why = "slot_count";
                rep->code = kGuardScenarioRows;
                return kGuardScenarioRows;
            }
            if (plan->slotsVa == 0u) {
                rep->why = "slots_null";
                rep->code = kGuardScenarioRows;
                return kGuardScenarioRows;
            }
            if (!PageCovers(plan->slotsVa, plan->slotCount * kSlotStride)) {
                rep->why = "slots_unreadable";
                rep->code = kGuardScenarioRows;
                return kGuardScenarioRows;
            }
            // The counted-type histogram over the eight rows; the sum is the invariant.
            unsigned hist[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
            for (unsigned i = 0; i < plan->slotCount; ++i) {
                unsigned t = 0;
                if (!ReadU32(plan->slotsVa + i * kSlotStride + kSlotType, &t)) {
                    rep->why = "slot_type_unreadable";
                    rep->code = kGuardScenarioRows;
                    return kGuardScenarioRows;
                }
                if (t < 8u) ++hist[t];
            }
            plan->slotsSum = plan->slotCount;
            plan->histSum = hist[0] + hist[1] + hist[3] + hist[4];
        }
        rep->histSum = plan->histSum;
        rep->slotsSum = plan->slotsSum;
        if (plan->slotsSum != 0u) {
            if (!g_histBaselineSet) {
                g_histBaseline = plan->histSum;
                g_histBaselineSet = true;
            } else if (plan->histSum != g_histBaseline) {
                rep->why = "hist_changed";
                rep->code = kGuardParticipantInvariant;
                return kGuardParticipantInvariant;
            }
        }
    }

    // --- row mapping guard (continued): THE PER-SLOT KIND (`ai<N>.kind`) ----------------------
    // WHAT THIS REFUSES NOW: A DECLARATION NOBODY CAN READ, AND NOTHING ELSE. A slot may carry a
    // kind whose value this build cannot parse - an unknown word, the preset `SOLO`, an empty or
    // over-long one (INERT). That is not a mode, it is the absence of one, and filling such a slot
    // would publish `AI Companion N` + the neutral avatar for a slot whose operator declared
    // something this build did not understand - the fail-OPEN direction the per-slot key exists to
    // close. So the update refuses BY NAME and writes NOTHING, naming the slot that declared it.
    //
    // OPEN and HUMAN declarations skip their own rows; other eligible companion
    // rows remain independently actionable. Unknown declarations still refuse.
    //
    // With no kind declarations, the compatible derivation proceeds.
    {
        unsigned kindSlot = 0u;
        for (unsigned c = 0; c < kCompanionRows; ++c) {
            const char* why = AiKindFillRefusal(c, &kindSlot);
            if (!why) continue;
            rep->why = why;
            rep->srcRow = kindSlot;                  // ... WHICH slot declared it (the log prints it)
            rep->code = kGuardScenarioRows;
            return kGuardScenarioRows;
        }
    }

    // --- the per-row plan: only the engine's own EMPTY rows are filled ---------
    // The kinds were counted above; this pass proves the DESTINATION writable, maps the k-th
    // empty row to the k-th tracked companion name IN VECTOR ORDER, and keeps the plan. A data
    // row is NEVER touched in ANY field: the engine already built its identity (the host's),
    // and this module is not here to second-guess it - it is only READ, for the row map.
    plan->dataRowVa = 0;
    plan->hostName[0] = '\0';
    unsigned imageSrcRow = 0;
    for (unsigned i = 0; i < plan->rowCeiling; ++i) {
        const unsigned rowVa = plan->row[i].rowVa;
        VpRowPlan& rp = plan->row[i];

        if (!PageCovers(rowVa + kRowNameOff, kStrWordsSize) ||
            !PageCovers(rowVa + kRowImageOff, kStrWordsSize)) {
            rep->why = "row_fields_unreadable";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }

        // what the row holds now (evidence, and the log's proof of the change)
        StrWords nameWas, imageWas;
        if (!ReadStrWords(rowVa + kRowNameOff, &nameWas) || !ReadStrWords(rowVa + kRowImageOff, &imageWas)) {
            rep->why = "row_strings_unreadable";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
        {
            unsigned units = 0;
            const int v = CheckWideText(nameWas, &units);
            if (v == kTextOk) {
                rp.wasNameUnits = units;
                WideToAscii((const wchar_t*)(ULONG_PTR)nameWas.begin, units, rp.wasName, sizeof(rp.wasName));
            } else if (v != kTextEmpty) {
                rep->why = "row_name_malformed";
                rep->code = kGuardRangeChecked;
                return kGuardRangeChecked;
            }
        }
        if (i == 0) {
            rep->firstWasUnits = rp.wasNameUnits;
            lstrcpynA(rep->firstWasText, rp.wasName, sizeof(rep->firstWasText));
            rep->firstByte30 = rp.wasByte30;
            rep->firstByte31 = rp.wasByte31;
        }

        if (rp.wasByte31 == kDataRowByte31) {
            // The engine's own DATA row - the selected roster member, i.e. the HOST for the
            // first one. Recorded, never written, in ANY field. Its +0x00 is READ (the row
            // map's `data@<i>` entry quotes it) and its +0x14 is the justified portrait value
            // when it is present and well formed.
            if (plan->dataRowVa == 0u) plan->dataRowVa = rowVa;
            if (plan->hostRow == (int)i) {
                lstrcpynA(plan->hostName, rp.wasName, sizeof(plan->hostName));
                // THE HOST'S OWN NAME, remembered for the adapter. Read from the engine's own DATA
                // row and never written anywhere: the adapter needs it because the all-placeholder
                // publish that draws the visible lobby has no data row of its own (see RowIdentity).
                // Bounded by the module's own name limit, and 'not ready' until it is captured.
                unsigned hostUnits = 0u;
                const unsigned existingUnits = rp.wasNameUnits;   // what the engine's row carried
                if (existingUnits != 0u && existingUnits <= kHostNameUnitsMax &&
                    CheckWideText(nameWas, &hostUnits) == kTextOk) {
                    for (unsigned u = 0; u < existingUnits; ++u)
                        g_hostNameW[u] = ((const wchar_t*)(ULONG_PTR)nameWas.begin)[u];
                    g_hostNameW[existingUnits] = L'\0';
                    lstrcpynA(g_hostNameA, rp.wasName, sizeof(g_hostNameA));
                    g_hostNameUnits = existingUnits;
                    // `hostName` is reset per publish, so keep the remembered one as the plan's own
                    // provenance too - a later all-placeholder publish has no data row to quote.
                    lstrcpynA(plan->hostName, g_hostNameA, sizeof(plan->hostName));
                }
                (void)hostUnits;   // existingUnits is the same count, already checked above
                // THE MAP, data side: the engine's own data row, with the name IT carries.
                // The name is quoted, never written - it is the engine's identity for this row.
                char piece[96];
                _snprintf(piece, sizeof(piece) - 1u, "data@%u=\"%s\"", i,
                          rp.wasName[0] ? rp.wasName : "(empty)");
                piece[sizeof(piece) - 1u] = '\0';
                if (!VpRowMapReplaceData(plan->rowmap, kRowMapMax, i, piece)) {
                    rep->why = "rowmap_overflow";
                    rep->code = kGuardRangeChecked;
                    return kGuardRangeChecked;
                }
                lstrcpynA(rep->rowmap, plan->rowmap, sizeof(rep->rowmap));
                lstrcpynA(rep->rowName[i], rp.wasName, sizeof(rep->rowName[i]));
            }
            if (imageSrcRow == 0u) {
                unsigned chars = 0;
                if (CheckNarrowText(imageWas, &chars) == kTextOk) imageSrcRow = rowVa;
            }
            continue;
        }

        // Before resolving rows, require bounded, distinct portrait paths for every
        // tracked concrete identity; report missing or duplicate entries by name.
        {
            int tableWhy = kTableOk;
            if (!CompanionTableCheck(&tableWhy)) {
                rep->why = CompanionTableWhyName(tableWhy);
                rep->code = kGuardScenarioRows;
                return kGuardScenarioRows;
            }
        }

        // THE MAPPING ITSELF: the k-th EMPTY row, in VECTOR ORDER, takes the k-th name of the
        // tracked table. `emptyIndex` is the 0-based rank assigned by the kind pass above, and
        // row mapping guard has already refused an empty-row count beyond the table, so a role this pass accepts
        // is always inside `kCompanionTable`. THE MAP's own entry for this row was built from the
        // SAME `RowRole` call, so the line and the write cannot disagree.
        {
            CompanionName chosen;
            int companionHere = -1;
            if (!RowIdentity(*plan, rp, &chosen, &companionHere)) {
                if (RowRole(rp.emptyIndex, plan->dataRows) == kRowRoleHostPlace) {
                    rep->why = "host_name_unknown";   // the adapter, before any data row was seen
                } else {
                    rep->why = "empty_index_over_table";
                }
                rep->code = kGuardScenarioRows;
                return kGuardScenarioRows;
            }
            const CompanionName& cn = chosen;
            // THE ROW'S COMPANION, resolved by the SAME call that resolved its name (see
            // `RowIdentity`): -1 for the host's own place - which owns no companion record and
            // must never take one's level or gear - and otherwise the k whose name, art, level
            // and placeholders this row carries. One mapping, one place.
            rp.companion = companionHere;
            rp.nameSrcVa = (unsigned)(ULONG_PTR)cn.text;
            rp.nameUnits = cn.units;
            lstrcpynA(rp.srcName, cn.ascii, sizeof(rp.srcName));
            lstrcpynA(rep->rowName[i], cn.ascii, sizeof(rep->rowName[i]));
            // THIS ROW'S OWN PORTRAIT, from the SAME table entry its name came from - so the art
            // and the name can never be resolved from two different entries. The host's own
            // published place has no entry here (`cn.portrait == 0`) and keeps `imgSrcChars == 0`;
            // the image plan below gives that one row the engine's own captured path instead.
            // The bound is the module's own, and a table entry that carried no portrait would have
            // been refused by `CompanionTableCheck` above, so a row can never be left half-covered.
            rp.imgSrc = (unsigned)(ULONG_PTR)cn.portrait;
            rp.imgSrcChars = CompanionPortraitChars(cn);
        }

        // Product AI's accepted OPEN is an absent companion; its left name stays blank.
        // Clear only its name: the native 0/1 pair and empty portrait/gear remain untouched.
        // The accepted session and the existing companion declaration must name the same slot.
        const unsigned emptyCompanion = (unsigned)rp.companion;
        const unsigned sessionEmptySlot =
            (g_productSessionState.phase == LSS_SESSION_FROZEN &&
             g_productSessionState.slots[0].kind == LSS_SLOT_HUMAN)
                ? 1u
                : emptyCompanion;
        if (rp.companion >= 0 && emptyCompanion < kCompanionRows &&
            g_productSessionStateGood && g_productSessionPresentationAi &&
            g_productSessionState.global_mode == LSS_MODE_AI &&
            (g_productSessionState.slots[sessionEmptySlot].fields & LSS_SLOT_HAS_KIND) != 0u &&
            g_productSessionState.slots[sessionEmptySlot].kind == LSS_SLOT_EMPTY &&
            g_ai[emptyCompanion].kindSaw && AiEffectiveKind(emptyCompanion) == kAiKindOpen) {
            if (!PageWritable(rowVa + kRowNameOff, kStrWordsSize)) {
                rep->why = "row_fields_read_only";
                rep->code = kGuardRangeChecked;
                return kGuardRangeChecked;
            }
            static const wchar_t kProductAiEmptyName[] = L"";
            rp.nameSrcVa = (unsigned)(ULONG_PTR)kProductAiEmptyName;
            rp.nameUnits = sizeof(kProductAiEmptyName) / sizeof(kProductAiEmptyName[0]) - 1u;
            rp.srcName[0] = '\0';
            rep->rowName[i][0] = '\0';
            rp.fillName = true; rp.emptyNameOnly = true;
            rp.fillImage = false; rp.fillKind = false;
            rp.fillAi = false; rp.fillIdent = false; rp.hostArt = false;
            rp.imgSrc = 0u; rp.imgSrcChars = 0u; rp.imgSrcKind[0] = '\0';
            rp.aiLevelUnits = 0u; rp.aiCells = 0u;
            continue;
        }

        // Skip rows whose own declaration is OPEN or HUMAN; preserve native values.
        //
        // WHY THE DECISION IS TAKEN HERE, after `RowIdentity` and before any write is planned.
        // `RowIdentity` is THE ONE CALL that answers "which companion is this row" (and the row map
        // is built from the same `RowRole`), so "whose row is this" and "may this update fill it"
        // are decided from the same answer and cannot disagree. The engine's own DATA row never
        // reaches this line (it `continue`s above), and the HOST's own published place resolves
        // `companion < 0`, so neither can ever be skipped - and a REAL PLAYER's row, which is
        // exactly what `HUMAN` declares, is the one row this branch exists to leave untouched: not
        // its name, not its portrait, not its level, not a cell, not its kind pair.
        //
        // WHAT IS STILL CHECKED FOR SUCH A ROW, so the guard coverage does not shrink with it:
        // everything the row pass does BEFORE this point still ran - the row's `+0x30`/`+0x31` are
        // one of the engine's two kinds, its `+0x00`/`+0x14` were proved readable and its name well
        // formed. The skip suppresses the WRITE, never a check: a row this module cannot even read
        // is still a named refusal rather than a silent skip.
        if (rp.companion >= 0 && AiKindRowSkip((unsigned)rp.companion, &rp.skipWhy)) {
            rp.skipped = true;
            // NOT ONE FIELD OF THIS ROW IS PLANNED, and every flag is CLEARED here rather than
            // merely never set: `RowPortraitOccupied` (the distinctness proof), the image plan and
            // the commit all read these flags, so a stale one would be a write.
            rp.fillName = false; rp.fillImage = false; rp.fillKind = false;
            rp.fillAi = false; rp.fillIdent = false; rp.hostArt = false;
            rp.nameSrcVa = 0u; rp.nameUnits = 0u; rp.srcName[0] = '\0';
            rp.imgSrc = 0u; rp.imgSrcChars = 0u; rp.imgSrcKind[0] = '\0';
            rp.aiLevelUnits = 0u; rp.aiCells = 0u;
            // ... and the row names NOTHING in the write evidence: `wrote=[...]` is what this
            // update WROTE, and this row was not written, so it stays empty there while the skip's
            // own map below carries the fact (`<row>:<companion>:<KIND>`).
            ++rep->aiSkips;
            {
                char piece[32];
                _snprintf(piece, sizeof(piece) - 1u, "%u:%u:%s", rp.publishIndex,
                          (unsigned)rp.companion,
                          AiKindToken(AiEffectiveKind((unsigned)rp.companion)));
                piece[sizeof(piece) - 1u] = '\0';
                const unsigned need = (unsigned)lstrlenA(piece);
                unsigned len = (unsigned)lstrlenA(rep->aiSkipMap);
                const unsigned sep = (len != 0u) ? 1u : 0u;
                // A piece that would not fit WHOLE is DROPPED, exactly as the AI_ROW line's own
                // map does it: `skipped=` counts the rows this update left alone, so the count and
                // the map can never contradict each other silently. (Two rows of at most ~20
                // characters against 48 bytes - unreachable, and bounded rather than assumed.)
                if (len + sep + need + 1u <= kAiSkipMapMax) {
                    if (sep != 0u) rep->aiSkipMap[len++] = '|';
                    for (unsigned q = 0; q <= need; ++q) rep->aiSkipMap[len + q] = piece[q];
                }
            }
            continue;
        }

        // the destination's own two fields must be writable before the plan is kept
        if (!PageWritable(rowVa + kRowNameOff, kStrWordsSize) ||
            !PageWritable(rowVa + kRowImageOff, kStrWordsSize) ||
            (g_kindBytes != 0u && !PageWritable(rowVa + kRowByte30Off, 2u))) {
            rep->why = "row_fields_read_only";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
        rp.fillName = true;

        // THE COMPANION ROW'S LEVEL AND ITS NEUTRAL GEAR PLACEHOLDERS (`airow`, section 3c).
        // Planned here like every other write, on this module's own fail-closed terms:
        //
        //   * only when the operator turned `airow` on - with the key OFF nothing below runs, so
        //     no engine call, no read of the formatter's slot and no writer call of any kind is
        //     reachable from it (the compiled default is OFF);
        //   * only for a row this update resolved as a TRACKED COMPANION row (`rp.companion >= 0`).
        //     The host's own place is -1 by construction, and the engine's own DATA row never
        //     reaches this code at all (it `continue`s above), so the host's row cannot receive a
        //     companion's level or gear;
        //   * the level VALUE is `g_ai[k].level` - the persisted setting - and the TEXT is the
        //     engine's own (see `ConfiguredLevelText`); the gear is ONE neutral member constant.
        //     Nothing here reads a race, a hero or a roll: there is no such key in the schema.
        //
        // A formatter that is not the analysed engine's own (`level_formatter_unavailable`) refuses
        // the WHOLE update by name - before a single byte is written - while a formatter that
        // merely produced no text costs this row its level only (the field is left exactly as the
        // engine wrote it) and is counted.
        rp.fillAi = false;
        rp.aiLevelUnits = 0u;
        rp.aiCells = 0u;
        rp.aiGear = kAiNeutralGearFallback;   // no cell is written without `fillAi`; the fallback is
        rp.aiGearSrc = kGearSrcNone;          // the honest "nothing was chosen" placeholder
        if (g_aiRow != 0u && rp.companion >= 0) {
            // Refuse the whole update before calling the formatter if its target is not
            // the companion's row; no engine call or row write occurs on refusal.
            if (!g_aiRowTargetCheck(*plan, rp)) {
                rep->why = "ai_row_host_place";
                rep->code = kGuardScenarioRows;
                return kGuardScenarioRows;
            }
            if (!g_formatTextIntact()) {
                rep->why = "level_formatter_unavailable";
                rep->code = kGuardRangeChecked;
                return kGuardRangeChecked;
            }
            if (!PageWritable(rowVa + kRowIdentSpanOff, kRowIdentSpanSize)) {
                rep->why = "ai_span_read_only";
                rep->code = kGuardRangeChecked;
                return kGuardRangeChecked;
            }
            const unsigned c = (unsigned)rp.companion;
            rp.fillAi = true;
            rp.aiLevelUnits = ConfiguredLevelText(c);
            rp.aiCells = kWargearCells;
            // WHICH neutral gear member the seven cells take, decided HERE, in the plan, before the
            // commit writes anything: the composed overlay member when the operator has installed
            // it, the engine's own neutral "?" otherwise (`GearMemberForUpdate`). The member is a
            // property of the UPDATE, not of the row, so both companion rows take the same one -
            // and `gear_src` on the AI_ROW line says which.
            //
            // This row plan chooses a neutral member. Item ordinals depend on
            // the runtime catalogue and are not inferred from archive ordering here.
            rp.aiGear = GearMemberForUpdate(&rp.aiGearSrc);
            ++plan->aiRows;
            plan->aiCells += kWargearCells;
        }

        // Plan the native DATA byte pair only for rows this update owns and only
        // when kindbytes is enabled. The disabled path leaves both bytes untouched.
        if (g_kindBytes != 0u) {
            rp.fillKind = true;
            rp.kind30 = kDataRowByte30;
            rp.kind31 = kDataRowByte31;
            // Keep RANDOM's neutral portrait visible while its selection affordance is
            // disabled. The occupied-row byte stays native DATA; CUSTOM remains editable.
            if (rp.companion >= 0 && (unsigned)rp.companion < kCompanionRows &&
                g_productSessionStateGood && g_productSessionPresentationAi &&
                g_productSessionState.global_mode == LSS_MODE_AI &&
                (g_productSessionState.slots[rp.companion].fields & LSS_SLOT_HAS_KIND) != 0u &&
                g_productSessionState.slots[rp.companion].kind == LSS_SLOT_AI_RANDOM)
                rp.kind30 = 0u;
            ++plan->kindPlanned;
        } else {
            rp.fillKind = false;
            rp.kind30 = 0; rp.kind31 = 0;
        }

        // THE IDENTITY RE-APPLY, planned here like every other write, on THIS module's own
        // fail-closed terms. `fillIdent` records the PLACE-BASED intent, exactly as
        // `fillImage` records "there is a value to write": it is set only when
        //
        //   * the `kindbytes` adapter is on - without it this row's place is not an adaptible
        //     one at all, the empty-row contract is unchanged byte for byte, and the
        //     ownership flag below is CLEARED (so a baseline run cannot inherit it);
        //   * this row occupies the host's OWN published place (row 0), which is what the
        //     captured host identity belongs to and nothing else does; and
        //   * the row is one the module is ENTITLED to write the identity into: the engine
        //     published it as its own placeholder in THIS update (`identPlace`, i.e. the
        //     `+0x31 == 1` the engine's empty setter always writes - the first all-placeholder
        //     publish after the visibility turn), or a PREVIOUS update of this module already
        //     filled this place (`g_adaptedHostPlace` - every later publish, whose row now
        //     carries the engine's DATA-kind pair from the module's own write). The engine's
        //     own DATA row satisfies NEITHER, even when it sits at index 0: the module never
        //     fills it, so the flag is not set by it.
        //
        // The CAPTURE is read separately, in the commit, where this update's capture has
        // already been resolved - so a row can be "the place" (fillIdent) on an update in
        // which nothing was captured, and then NOT ONE byte is written (see VpFillCommit).
        // That makes "a field that was not captured is left exactly as the engine wrote it" a
        // property of the write condition rather than of a caller's discipline.
        //
        // THE DATA-ROW RULE IS UNTOUCHED BY THIS: this branch is only reached for a row that is
        // NOT the engine's data row (the data row `continue`s above, planning nothing), so the
        // identity re-apply reaches row 0 only because the adapter's own path made that row a
        // placeholder again - the engine's DATA row is still read-only in every field.
        const bool identPlace = (g_kindBytes != 0u) && (rp.wasByte31 == kEmptyRowByte31);
        if (identPlace) g_adaptedHostPlace = true;
        rp.adaption = identPlace || g_adaptedHostPlace;
        rp.fillIdent = (g_kindBytes != 0u) && (rp.publishIndex == 0u) && rp.adaption;
        if (rp.fillIdent) {
            rp.identSrcVa = (unsigned)(ULONG_PTR)g_identLevelW;
            rp.identUnits = g_identLevelUnits;
            // THE DESTINATION is proved writable before the plan is kept, for the same reason
            // the name/image fields are: the commit hands these addresses to the engine's own
            // writers without a second check.
            if (!PageWritable(rowVa + kRowIdentSpanOff, kRowIdentSpanSize)) {
                rep->why = "ident_span_read_only";
                rep->code = kGuardRangeChecked;
                return kGuardRangeChecked;
            }
            ++plan->identPlanned;
        } else {
            // No identity write is planned for this row: either it is not the host's published
            // place, or the place is not one this module adapted. The engine's own DATA row
            // never even reaches this branch (it `continue`s above), so nothing here can plan a
            // write into it.
            rp.identSrcVa = 0; rp.identUnits = 0;
        }
    }

    // --- the log's own view of WHERE the names came from ------------------------
    // Only the companions' rows are ever WRITTEN now, and every one of them comes from the
    // tracked table; the map above is the human-readable form of exactly that. The name the
    // engine's own data row carries is copied into the report HERE, at the end of the row
    // pass, because that is where it is known.
    lstrcpynA(rep->hostName, plan->hostName, sizeof(rep->hostName));

    // --- the portrait source ---------------------------------------------------
    // Preference order: (1) the engine's own data row IN THIS VECTOR, captured now;
    // (2) the value captured off a data row in an earlier update of this lobby. With
    // neither, the +0x14 field is left alone and the fill line's per-row labels say so
    // (`image_row=[...]=empty`); since the per-row portraits landed, this captured value is
    // the HOST's own path only - a companion row takes its tracked entry's art instead.
    if (imageSrcRow != 0u) {
        StrWords imageNow;
        unsigned chars = 0;
        if (ReadStrWords(imageSrcRow + kRowImageOff, &imageNow) == true &&
            CheckNarrowText(imageNow, &chars) == kTextOk && chars <= kMaxPortraitChars &&
            PageCovers(imageNow.begin, chars + 1u)) {
            for (unsigned i = 0; i < chars; ++i)
                g_portrait[i] = *(const char*)(ULONG_PTR)(imageNow.begin + i);
            g_portrait[chars] = '\0';
            g_portraitChars = chars;
            g_portraitValid = true;
            ++g_portraitCaptures;
            g_portraitSrc = "engine_data_row";
            plan->nativeHostPortraitCaptured = (plan->dataRows >= 1u && plan->dataRows <= 3u) &&
                plan->hostRow >= 0 && imageSrcRow == plan->row[plan->hostRow].rowVa;
            ++g_dataRowsSeen;
        }
    } else if (plan->dataRowVa != 0u) {
        ++g_dataRowsSeen;
    }

    if (g_portraitValid && g_portraitChars > 0u) {
        if (!PageCovers((unsigned)(ULONG_PTR)g_portrait, g_portraitChars + 1u)) {
            rep->why = "portrait_source_unreadable";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
    }

    // Capture level text (+0x20), gem and badge (+0x88/+0x94), seven gear cells
    // (+0x34 + k*0x0C), and ints (+0x2C/+0xA0) from the engine DATA row. The
    // visible empty-row publisher omits these fields; commit uses engine writers
    // to restore captured values without writing the DATA row.
    //
    // WHAT MAKES IT FAIL-CLOSED. The whole identity span is proved READABLE in one check
    // before a single field of it is touched; a span that is not readable in this image is a
    // REFUSAL with a name (`ident_span_unreadable`), never a zero read. Inside a readable
    // span each field is captured on its own terms with the module's existing bounded copy
    // helpers, and a field that is absent, empty, malformed, over-long or unreadable is
    // recorded as NOT CAPTURED and is then left EXACTLY as the engine wrote it - the module
    // never blanks a row, never truncates a value and never invents one. `identValid` is the
    // master gate: it is set only by a capture that really happened, and the per-row plan
    // derives `fillIdent` from it.
    //
    // WHAT PERSISTS, AND WHY IT MUST. The engine's DATA row appears in the publishes BEFORE its
    // visibility turn and not in the ones after it, while the visible lobby is drawn from the
    // LATTER. Knowledge therefore has to outlive the update that produced it: a capture that
    // carries a field SETS that field's flag, and a later capture that carries nothing (a
    // publish with no data row of its own, or one whose DATA row has lost the field) leaves the
    // knowledge alone instead of clearing it. A publish that never captured anything at all
    // still re-applies what is known, and a field that was never captured anywhere is still
    // never written.
    plan->identRow = 0u;
    plan->identValid = 0u;
    plan->identPublishRow = 0u;
    plan->identTextKnown = g_identTextValid;
    plan->identIntsKnown = g_identIntsValid;
    rep->identRow = 0u; rep->identLevelChars = 0u; rep->identGemChars = 0u;
    rep->identBadgeChars = 0u; rep->identWargearOn = 0u; rep->identWargearMask = 0u;
    rep->ident2C = 0u; rep->identA0 = 0u; rep->identInts = 0u; rep->identText = 0u;
    rep->identLevel[0] = '\0';
    if (imageSrcRow != 0u && plan->hostRow >= 0) {
        const unsigned identRowIdx = (unsigned)plan->hostRow;
        // ONE readability proof for the whole span, before anything in it is read
        if (!PageCovers(imageSrcRow + kRowIdentSpanOff, kRowIdentSpanSize)) {
            rep->why = "ident_span_unreadable";
            rep->code = kGuardRangeChecked;
            return kGuardRangeChecked;
        }
        const char* verdict = 0;

        // (1) THE LEVEL TEXT (+0x20): the engine's own `Level %1RANK%` wide string. It is a
        //     TEXT field, so a capture that carries none leaves both the target's +0x20 AND the
        //     module's own knowledge alone; a capture that DOES carry one replaces both.
        {
            wchar_t wide[kMaxLevelTextUnits + 1u];
            unsigned units = 0u;
            const int v = CaptureWideField(imageSrcRow + kRowLevelOff, wide, kMaxLevelTextUnits,
                                           &units, &verdict);
            if (v == kTextOk && units != 0u) {
                for (unsigned i = 0; i <= units; ++i) g_identLevelW[i] = wide[i];
                g_identLevelUnits = units;
                WideToAscii(g_identLevelW, g_identLevelUnits, g_identLevelA, sizeof(g_identLevelA));
                g_identTextValid = true;
            } else if (v != kTextEmpty) {
                // Anything but "the engine wrote nothing here" is a field this module will not
                // use: the knowledge it already has (if any) stays, and `IDENTITY` prints it.
            }
        }

        // (2) THE LEVEL GEM AND BADGE (+0x88 / +0x94): narrow `img://` paths, each captured
        //     independently - one of them being absent does not cost the other, and neither an
        //     absent one takes away what an earlier update already read.
        {
            char narrow[kMaxIdentChars + 1u];
            unsigned chars = 0u;
            if (CaptureNarrowField(imageSrcRow + kRowGemOff, narrow, kMaxIdentChars, &chars,
                                   &verdict) == kTextOk && chars != 0u) {
                for (unsigned i = 0; i <= chars; ++i) g_identGem[i] = narrow[i];
                g_identGemChars = chars;
            }
            chars = 0u;
            if (CaptureNarrowField(imageSrcRow + kRowBadgeOff, narrow, kMaxIdentChars, &chars,
                                   &verdict) == kTextOk && chars != 0u) {
                for (unsigned i = 0; i <= chars; ++i) g_identBadge[i] = narrow[i];
                g_identBadgeChars = chars;
            }
        }

        // (3) THE SEVEN WARGEAR CELLS: each its own field, with its own length and flag. An id
        //     of 0xFFFF resolves to no item object and leaves its cell EMPTY, so SOME cells
        //     being absent is the engine's own normal state - a re-apply writes only the ones
        //     that were captured, and a cell with no captured value is never blanked. A cell
        //     that WAS captured keeps its value across a later publish that carries none.
        for (unsigned k = 0; k < kWargearCells; ++k) {
            const unsigned cellVa = imageSrcRow + kRowWargearBase + k * kRowWargearStride;
            char narrow[kMaxIdentChars + 1u];
            unsigned chars = 0u;
            if (CaptureNarrowField(cellVa, narrow, kMaxIdentChars, &chars, &verdict) == kTextOk &&
                chars != 0u) {
                for (unsigned i = 0; i <= chars; ++i) g_identCell[k][i] = narrow[i];
                g_identCellChars[k] = chars;
            }
        }

        // (4) THE TWO INTS: `+0x2C` and `+0xA0` are 4-byte fields of the same row (the span
        //     check above covers both). They are read with the module's own guarded read as a
        //     PAIR; an unreadable one leaves both as they were known.
        unsigned word2C = 0, wordA0 = 0;
        if (ReadU32(imageSrcRow + kRowWord2COff, &word2C) &&
            ReadU32(imageSrcRow + kRowWordA0Off, &wordA0)) {
            g_identWord2C = word2C;
            g_identWordA0 = wordA0;
            g_identIntsValid = true;
        }

        ++g_identCaptures;
        g_identSrcRow = imageSrcRow;
        g_identKnown = true;
        plan->identRow = identRowIdx;
        plan->identTextKnown = g_identTextValid;
        plan->identIntsKnown = g_identIntsValid;
        // THE PLACE THE RE-APPLY MAY TARGET. The captured identity is the host's, and the
        // adapter publishes the host at row 0 - so the gate is "row 0, and it must NOT be a
        // data row": whenever this update carries the engine's own data row, the publish place
        // is that row (which is never written, in any field) and no re-apply is planned.
        plan->identPublishRow = 0u;
        plan->identValid = g_identKnown ? 1u : 0u;
        if (plan->dataRows != 0u) plan->identPublishRow = identRowIdx;
    }
    // THE LOG'S OWN VIEW of the identity the module holds, whether or not this update refreshed
    // it: what `IDENTITY` prints is what a re-apply on THIS publish would write.
    rep->identRow = plan->identRow;
    rep->identLevelChars = g_identTextValid ? g_identLevelUnits : 0u;
    rep->identGemChars = g_identGemChars;
    rep->identBadgeChars = g_identBadgeChars;
    rep->ident2C = g_identIntsValid ? g_identWord2C : 0u;
    rep->identA0 = g_identIntsValid ? g_identWordA0 : 0u;
    rep->identInts = g_identIntsValid ? 1u : 0u;
    rep->identText = g_identTextValid ? 1u : 0u;
    {
        unsigned cellsOn = 0u, mask = 0u;
        for (unsigned k = 0; k < kWargearCells; ++k) {
            if (g_identCellChars[k] != 0u) { ++cellsOn; mask |= (1u << k); }
        }
        rep->identWargearOn = cellsOn;
        rep->identWargearMask = mask;
    }
    if (g_identTextValid) lstrcpynA(rep->identLevel, g_identLevelA, sizeof(rep->identLevel));

    // --- the image plan, per row: THE ROW'S OWN PORTRAIT, and the distinctness proof ------
    //
    // Preserve the host's native portrait; choose companion art per row.
    //
    // Companion rows use their tracked, distinct art. The host uses its captured
    // path by default or the configured host token; rows with neither source
    // retain their engine image without an invented path.
    //
    // THE ACCEPTANCE PROPERTY, enforced here for the WHOLE update, AND SCOPED TO CONCRETE
    // IDENTITIES: no two OCCUPIED rows may carry the same CONCRETE portrait string. It is decided
    // on the FINAL value each occupied row will hold - the table's own path for a companion row,
    // the declared host art or the engine's captured path on the host's place - and the comparison
    // is over the STRINGS, so two distinct buffers holding one path are still a collision; nothing
    // is written, so the visible party can never be published with two identical portraits. THE ONE
    // EXEMPT FINAL VALUE is the neutral member (`PortraitIsNeutral`): it is a placeholder, not an
    // identity, and both `AI_RANDOM` companions carry it on purpose. THE VERDICT NAMES THE SIDE
    // THAT LOST:
    //   * a clash between the configured HOST art and a companion entry is this module's own
    //     doing - it chose both values - so it refuses as `host_portrait_collision`;
    //   * a clash against the engine's own UNTOUCHED DATA row is the one input this module does
    //     not choose, and it stays `portrait_row_collision` (a genuine, useful refusal);
    //   * the table's own pairwise check above makes a companion/companion CONCRETE clash
    //     unreachable, while the neutral pair is allowed through by the exemption.
    {
        unsigned rowImgSrc[3] = { 0u, 0u, 0u };
        unsigned rowImgChars[3] = { 0u, 0u, 0u };
        // ... and which rows took the ENGINE's own captured path (the host's place, when this
        // update re-applies his identity there): the log labels them from THIS fact rather than
        // from a pointer comparison, which would mislabel a row whose table entry happened to be
        // the same buffer (the self-test's collision case drives exactly that).
        bool rowHostEngine[3] = { false, false, false };
        for (unsigned i = 0; i < plan->rowCeiling; ++i) {
            VpRowPlan& rp = plan->row[i];
            if (!RowPortraitOccupied(rp)) continue;
            if (rp.fillName) {
                // THE HOST'S OWN PUBLISHED PLACE is the one filled row that resolved NO table
                // entry (`RowIdentity` leaves `portrait` 0 for it, and a companion row always
                // carries one - `CompanionTableCheck` refuses a table without). With the
                // `hosthero` key set, THIS module declares its art; that is the whole fix for a
                // host whose engine-built row draws the wrong hero, and it is labelled
                // `host_chosen` so the log distinguishes it from the companion rows' `table`.
                if (rp.imgSrc == 0u && rp.imgSrcChars == 0u && g_hostHero != kHostHeroNone) {
                    rp.imgSrc = (unsigned)(ULONG_PTR)HostHeroPath(g_hostHero);
                    rp.imgSrcChars = HostHeroChars(g_hostHero);
                    rp.fillImage = true;
                    rp.hostArt = true;
                    lstrcpynA(rp.imgSrcKind, kHostArtKindChosen, sizeof(rp.imgSrcKind));
                } else if (rp.imgSrc != 0u && rp.imgSrcChars != 0u) {
                    rp.fillImage = true;
                    lstrcpynA(rp.imgSrcKind, "table", sizeof(rp.imgSrcKind));
                } else if (g_portraitValid && g_portraitChars > 0u) {
                    // Use the host's captured path only when one was captured.
                    rp.imgSrc = (unsigned)(ULONG_PTR)g_portrait;
                    rp.imgSrcChars = g_portraitChars;
                    rp.fillImage = true;
                    lstrcpynA(rp.imgSrcKind, "engine_data_row", sizeof(rp.imgSrcKind));
                } else {
                    rp.fillImage = false;
                    rep->imagesSkipped = 1;
                }
                // THE CONFIGURED AI_CUSTOM PORTRAIT - the one field of the AI_CUSTOM row class
                // that is not the neutral AI_RANDOM avatar (`PRODUCT_REQUIREMENTS.md` 15.1/17.3).
                // It is resolved ONLY for a row the SAME call that resolved the row's NAME called
                // a TRACKED COMPANION row (`rp.companion >= 0`), so the HOST's own published place
                // - which is `-1` by construction, before the `hosthero` key above ever ran - can
                // never receive a companion's hero art, and a companion's art can never come from
                // another companion's record.
                //
                // A REFUSAL HERE NAMES ITS CAUSE AND LEAVES THE VALUE ALONE. Two states are worth
                // naming rather than skipping silently, and both end with `imgSrc` exactly as the
                // tracked table set it (the neutral avatar, or nothing):
                //   * the stored index is outside the steerable roster - a value the parser
                //     refuses at load time, kept here as the plan's own ward because a table and a
                //     record can drift; the row then draws the NEUTRAL avatar, which is honest for
                //     an identity this build cannot name;
                //   * the table carries no art for that index - an art-less entry would be a lie
                //     about the configured hero, never a reason to draw nothing concrete.
                // ... and THE COHERENCE RULE (`AiCustomCoherenceReason`) is the third kind of
                // refusal this branch can produce, computed here and consulted BELOW the two above
                // so each keeps its own name: a value outside the roster, or an art-less entry, is
                // not a coherence question and must not be reported as one. When it refuses, the
                // row keeps the NEUTRAL avatar the tracked table gave it - the same fail-closed
                // shape as the other two, and NOT ONE writer call for the configured art.
                // With no declaration anywhere and the key OFF not one of these branches is
                // reachable: `imgSrc`, `imgSrcKind` and the byte count stay exactly what they are
                // today. With a DECLARED kind the gate opens even when the enabler is off, because
                // a declaration that was refused has to reach the log BY NAME (`ai_custom_enabler_off`
                // is the difference between "the operator declared AI_CUSTOM and this build may not
                // draw it" and a row that merely looks neutral).
                if (rp.companion >= 0 && AiKindSurfaceActive()) {
                    unsigned reason = 0u;
                    if ((unsigned)rp.companion >= kCompanionRows) {
                        reason = 2u;                       // outside the companion records
                    } else {
                        // Consult each slot's own kind before resolving its presentation.
                        reason = AiKindWriteVerdict(rp.companion);
                        const int hero = g_ai[rp.companion].customHero;
                        if (reason == 0u && g_ai[rp.companion].customHeroSet && hero != kHostHeroNone) {
                            const char* art = AiCustomHeroPath(hero);
                            const unsigned artChars = art ? HostHeroCharsForPath(art) : 0u;
                            const unsigned coherence = AiCustomCoherenceReason(rp.companion, hero);
                            if (hero < 0 || (unsigned)hero >= kAiCustomHeroCount) reason = 2u;
                            else if (!art || artChars == 0u) reason = 1u;
                            else if (coherence != 0u) reason = coherence;
                            else {
                                rp.imgSrc = (unsigned)(ULONG_PTR)art;
                                rp.imgSrcChars = artChars;
                                rp.fillImage = true;
                                lstrcpynA(rp.imgSrcKind, "ai_custom", sizeof(rp.imgSrcKind));
                            }
                        }
                    }
                    rp.aiCustomReason = reason;
                    if (reason != 0u) ++rep->aiCustomRefused;
                }
            } else {
                // The engine's own DATA row (the host's). With the `hosthero` key at its compiled
                // default it is NEVER written in any field, so the value it will draw is the one
                // the ENGINE put there; with a token set, its `+0x14` ALONE takes the art this
                // module declares - the only field of a DATA row this module ever writes, and
                // only because the operator asked for it in writing. Either way the row counts as
                // OCCUPIED, so the value it will draw is the one that enters the distinctness
                // check below (`rowImgSrc`/`rowImgChars` are overwritten from the plan when this
                // update writes the row), otherwise a host whose art equalled a companion's would
                // slip through and the panel would draw two identical portraits.
                rp.fillImage = false;
                unsigned chars = 0u;
                StrWords imageNow;
                // THE HOST'S OWN DATA ROW, when the operator declared an art for him. Planned
                // like every other write, and labelled `host_chosen` so the refusal below can
                // tell "this module chose it" from "the engine chose it".
                const bool hostArtHere = (plan->hostRow == (int)i) && (g_hostHero != kHostHeroNone);
                if (hostArtHere) {
                    rp.imgSrc = (unsigned)(ULONG_PTR)HostHeroPath(g_hostHero);
                    rp.imgSrcChars = HostHeroChars(g_hostHero);
                    rp.fillImage = true;
                    rp.hostArt = true;
                    lstrcpynA(rp.imgSrcKind, kHostArtKindChosen, sizeof(rp.imgSrcKind));
                }
                if (ReadStrWords(rp.rowVa + kRowImageOff, &imageNow) &&
                    CheckNarrowText(imageNow, &chars) == kTextOk && chars != 0u) {
                    rowImgSrc[i] = imageNow.begin;
                    rowImgChars[i] = chars;
                }
            }
            if (rp.fillImage) {
                rowImgSrc[i] = rp.imgSrc;
                rowImgChars[i] = rp.imgSrcChars;
                rowHostEngine[i] = (lstrcmpA(rp.imgSrcKind, "engine_data_row") == 0);
            }
        }
        for (unsigned i = 0; i < plan->rowCeiling; ++i) {
            if (!RowPortraitOccupied(plan->row[i]) || rowImgChars[i] == 0u) continue;
            // THE DISTINCTNESS RULE IS SCOPED TO CONCRETE IDENTITIES. A row whose FINAL art IS the
            // neutral member (`kNeutralPortraitAsset`, compared as that ONE constant) carries no
            // identity at all: both companions are `AI_RANDOM` in the lobby, so they legitimately
            // draw the SAME neutral avatar, and a host row that happened to carry the neutral
            // member too would clash with nobody's identity either. Such a row enters no pair.
            // Every CONCRETE row still enters every pair, so two equal concrete arts - and a
            // concrete companion art equal to the host's captured art - refuse exactly as before.
            // The test is the shared `PortraitIsNeutral`, never a pattern or a hero-name list.
            if (PortraitIsNeutral((const char*)(ULONG_PTR)rowImgSrc[i])) continue;
            for (unsigned j = 0; j < i; ++j) {
                // THE TWO STRINGS, compared as strings: the lengths agreeing first is only an
                // optimisation, never the test - two different values cannot be equal, but two
                // EQUAL values must be caught whatever their buffers' own capacities happen to be
                // (the engine's captured value and a table literal are compared here, and they are
                // not even the module's own bounded buffer in the same way).
                if (rowImgChars[j] != rowImgChars[i]) continue;
                if (lstrcmpA((const char*)(ULONG_PTR)rowImgSrc[j],
                             (const char*)(ULONG_PTR)rowImgSrc[i]) != 0) continue;
                // THE OTHER HALF OF THE EXEMPTION, and it is needed: a NEUTRAL row never reaches
                // this pair (it skipped above), but a CONCRETE row may still be compared against a
                // neutral one - and the neutral one carries no identity to clash with, so that
                // pair is skipped here. A concrete/concrete pair reaches neither skip.
                if (PortraitIsNeutral((const char*)(ULONG_PTR)rowImgSrc[j])) continue;
                // Native HOST art and coherent product CUSTOM choices may name
                // the same hero. No host row or slot ownership is changed here.
                const VpRowPlan& left = plan->row[j];
                const VpRowPlan& right = plan->row[i];
                const bool multiHumanActive = twoHumanActive || threeHumanActive;
                if (multiHumanActive && left.wasByte31 == kDataRowByte31 && !left.hostArt &&
                    right.wasByte31 == kDataRowByte31 && !right.hostArt) {
                    continue;
                }
                const int leftCustom = left.fillName && left.fillImage &&
                    lstrcmpA(left.imgSrcKind, kAiCustomArtKind) == 0 ? left.companion : -1;
                const int rightCustom = right.fillName && right.fillImage &&
                    lstrcmpA(right.imgSrcKind, kAiCustomArtKind) == 0 ? right.companion : -1;
                const bool leftNativeRow = ((int)j == plan->hostPlace) ||
                    (multiHumanActive && left.wasByte31 == kDataRowByte31);
                const bool leftNativeHost = leftNativeRow && left.companion < 0 &&
                    !left.hostArt && (rowHostEngine[j] || left.wasByte31 == kDataRowByte31) &&
                    (!left.fillImage || lstrcmpA(left.imgSrcKind, "engine_data_row") == 0);
                const bool rightNativeRow = ((int)i == plan->hostPlace) ||
                    (multiHumanActive && right.wasByte31 == kDataRowByte31);
                const bool rightNativeHost = rightNativeRow && right.companion < 0 &&
                    !right.hostArt && (rowHostEngine[i] || right.wasByte31 == kDataRowByte31) &&
                    (!right.fillImage || lstrcmpA(right.imgSrcKind, "engine_data_row") == 0);
                if (ProductRepeatedCustomPortraitAllowed(leftCustom, leftNativeHost,
                        rightCustom, rightNativeHost, (const char*)(ULONG_PTR)rowImgSrc[i]))
                    continue;
                // WHICH SIDE CHOSE THE VALUE. A row whose art this module set (`hostArt`: the
                // `hosthero` key) means the module itself put one of the two colliding strings
                // there, so the refusal below must say so instead of blaming the engine.
                if (plan->row[j].hostArt || plan->row[i].hostArt) ++rep->hostCollisions;
                // ... and NAME the two entries, once, for the refusal line: a bounded
                // `host:farseer vs companion:AI Companion 2` is what makes the classification
                // checkable against the config file rather than merely plausible.
                if (rep->collision[0] == '\0') {
                    char left[64];
                    char right[64];
                    CollisionEntryLabel(plan->row[j], left, sizeof(left));
                    CollisionEntryLabel(plan->row[i], right, sizeof(right));
                    _snprintf(rep->collision, kCollisionDetailMax - 1u, "%s vs %s", left, right);
                    rep->collision[kCollisionDetailMax - 1u] = '\0';
                }
                ++rep->portraitCollisions;
            }
        }
        unsigned imgWrites = 0u, imgChars = 0u;
        for (unsigned i = 0; i < plan->rowCeiling; ++i) {
            if (!plan->row[i].fillImage) continue;
            ++imgWrites;
            imgChars += plan->row[i].imgSrcChars;
        }
        rep->imgWrites = imgWrites;
        rep->imgChars = imgChars;
        // THE PER-ROW SOURCE, for the fill line AND the refusal line: which row took the table's
        // own art, which one took the art THIS MODULE DECLARED for the host (`hosthero`), which one
        // kept the engine's captured path, which one keeps the engine's OWN `+0x14` because it is
        // the DATA row (read, never written), and which was left alone with no value at all.
        // Written BEFORE the collision refusal below, so a refusal shows WHICH rows were about to
        // share one portrait - the same reason the row map is built first.
        for (unsigned i = 0; i < plan->rowCeiling; ++i) {
            if (!RowPortraitOccupied(plan->row[i])) { rep->imageRow[i] = "none"; continue; }
            if (plan->row[i].hostArt) { rep->imageRow[i] = kHostArtKindChosen; continue; }
            if (plan->row[i].wasByte31 == kDataRowByte31) { rep->imageRow[i] = "engine"; continue; }
            if (!plan->row[i].fillImage) { rep->imageRow[i] = "empty"; continue; }
            // ... and the AI_CUSTOM row class has a label of its own, for the same reason
            // `host_chosen` has one: a reader of the fill line must be able to tell a CONFIGURED
            // companion portrait from the neutral `table` avatar the AI_RANDOM rows carry, and
            // from the host's own declared or captured value.
            if (lstrcmpA(plan->row[i].imgSrcKind, "ai_custom") == 0) {
                rep->imageRow[i] = kAiCustomArtKind;
                continue;
            }
            rep->imageRow[i] = rowHostEngine[i] ? "engine_data_row" : "table";
        }
        if (rep->portraitCollisions != 0u) {
            // THE ACCEPTANCE PROPERTY, enforced - AND SCOPED TO CONCRETE IDENTITIES: two OCCUPIED
            // rows would carry the same CONCRETE portrait string, so this whole update is refused
            // and NOT ONE byte is written. The per-row labels above name the two rows and their
            // sources in the refusal line.
            //
            // A row whose final art IS the neutral member never counts here (see the pair walk
            // above): the two `AI_RANDOM` companions legitimately share ONE neutral avatar, and a
            // neutral placeholder is not an identity. That exemption is exactly one string wide -
            // `kNeutralPortraitAsset`, tested by `PortraitIsNeutral` - and it does not touch the
            // concrete pairs, which is what makes the shipped two-neutral-companion table fill
            // while any repeated CONCRETE art still refuses.
            //
            // THE VERDICT NAMES WHO CHOSE THE CLASHING VALUE. `hostCollisions != 0` means one of
            // the two rows carries the art the `hosthero` key made THIS MODULE declare, so the
            // module chose both sides and must say so (`host_portrait_collision`, with
            // `collision=[host:<token> vs companion:<name>]` naming both entries). With the key
            // unset no row carries a module-declared host art at all, so the only way a collision
            // can happen is the engine's own untouched DATA row against a companion entry - the
            // input this module does not choose, and that stays `portrait_row_collision`.
            if (rep->hostCollisions != 0u) {
                rep->why = "host_portrait_collision";
            } else {
                rep->why = "portrait_row_collision";
            }
            rep->code = kGuardScenarioRows;
            return kGuardScenarioRows;
        }
    }

    // --- the log's own source string ------------------------------------------
    // The per-row labels are the evidence; `imageSource` is the whole-update summary the older
    // lines print ("none" when nothing was planned), kept so a reader of the existing lines sees
    // the same field they always did.
    rep->imageSource = (rep->imgWrites != 0u) ? "per_row" : "none";
    // The CONFIGURED PORTRAIT's own per-companion verdict, gathered from the SAME plan the writes
    // come from: which companion took its configured hero's art, and where a configured portrait
    // could not be drawn, WHICH reason refused it. A companion whose row this update does not fill
    // (or the host's place, `-1`) contributes nothing, so the map is a statement about writes.
    // THE GATE IS THE SURFACE'S, NOT THE ENABLER'S (`AiKindSurfaceActive`): a slot that DECLARED a
    // kind reports its verdict even with `aicustom=0`, and with no declaration and the key off the
    // loop still contributes nothing at all - every `aiCustomReason` is 0 and no row is labelled
    // `ai_custom`, so the shipped store's report is byte-identical.
    if (AiKindSurfaceActive()) {
        for (unsigned i = 0; i < plan->rowCeiling; ++i) {
            const VpRowPlan& rp = plan->row[i];
            if (!rp.fillName || rp.companion < 0) continue;
            const unsigned c = (unsigned)rp.companion;
            if (c >= kCompanionRows) continue;
            if (rp.aiCustomReason == 0u) {
                if (lstrcmpA(rp.imgSrcKind, "ai_custom") == 0) {
                    rep->aiCustomWhy[c] = "ai_custom";
                    ++rep->aiCustomWrites;
                }
            } else if (rp.aiCustomReason <= kAiCustomRefusalCount) {
                rep->aiCustomWhy[c] = kAiCustomRefusals[rp.aiCustomReason - 1u];
            } else {
                rep->aiCustomWhy[c] = "ai_custom_unknown_reason";
            }
        }
    }
    return kVpOk;
}

// Commit each planned field through its native writer once; optional
// kind-byte writes remain limited to owned rows.
//
// WHAT IS RE-APPLIED, AND WHERE. The host's own row (`fillIdent`) also gets back the
// identity the engine itself authored in its DATA arm: the level text (`+0x20`) and the two
// ints (`+0x2C`, `+0xA0`) that make the level readable, and the gem, the badge and the seven
// wargear cells (`+0x88`, `+0x94`, `+0x34 + k*0x0C`) that make the wargear draw. Every write
// uses the ENGINE'S OWN writer - the wide assign for the wide field, the narrow assign for
// the narrow ones, a plain dword store for the two ints - and every write is inside the
// plan's own gate, so "nothing was captured" means "not one of those bytes was touched".
int VpFillCommit(VpPlan* plan, VpReport* rep) {
    unsigned filled = 0, names = 0, images = 0, kinds = 0;
    unsigned identFields = 0, identCells = 0, identStores = 0;
    unsigned hostImages = 0;   // the rows that took the art the `hosthero` key declared
    unsigned aiRows = 0, aiLevels = 0, aiCells = 0;   // the `airow` presentation (companion rows)
    char aiMap[kAiRowMapMax];      // `<row>:<companion>` per companion row, in published order
    unsigned aiMapLen = 0u;
    aiMap[0] = '\0';
    rep->aiRowsWritten = 0u; rep->aiLevelWrites = 0u; rep->aiCellWrites = 0u;
    rep->aiRowMap[0] = '\0';
    rep->aiHostPlaceWrites = 0u;
    rep->aiSource = (g_aiRow != 0u) ? "engine_formattext" : "none";
    // ... and the neutral gear member's own resolution, filled in at the write below: `none` until
    // a companion row is actually given the cells.
    rep->aiGear = kGearSrcNone;
    rep->aiGearSrc = kGearSrcNone;
    for (unsigned c = 0; c < kCompanionRows; ++c) rep->aiLevelUnits[c] = 0u;
    for (unsigned i = 0; i < plan->rowCeiling; ++i) {
        VpRowPlan& rp = plan->row[i];
        if (!rp.fillName) {
            // THE HOST'S OWN DATA ROW: it reaches this branch with `hostArt` set only when the
            // operator's `hosthero` token named an art for it, and then exactly ONE field of it is
            // written - its `+0x14`, through the engine's own narrow writer. Every other field of
            // the engine's own row is still untouched (the identity re-apply below never reaches
            // it: this branch returns to the loop before it). With the key at its compiled default
            // `hostArt` is false, so not one byte of a DATA row is written - the baseline promise.
            if (rp.hostArt && rp.fillImage && rp.imgSrc != 0u && rp.imgSrcChars != 0u) {
                NarrowAssignCall(rp.imgSrc, rp.rowVa + kRowImageOff, g_narrowTarget);
                ++images;
                ++hostImages;
            }
            continue;
        }
        WideAssignCall(rp.nameSrcVa, rp.rowVa + kRowNameOff, g_wideTarget);
        ++names;
        if (rp.fillImage && rp.imgSrc != 0u && rp.imgSrcChars != 0u) {
            // THIS ROW'S OWN PORTRAIT: the k-th companion's tracked art, the engine's own captured
            // path on the host's place, or - under the `hosthero` key - the art this module
            // declared for the host. The value is the plan's, not a module-wide buffer, so the row
            // cannot be handed another row's art here.
            NarrowAssignCall(rp.imgSrc, rp.rowVa + kRowImageOff, g_narrowTarget);
            ++images;
            if (rp.hostArt) ++hostImages;
        }
        if (rp.fillIdent) {
            // THE HOST'S IDENTITY. Two conditions, and BOTH are needed: the row is the place
            // the engine's own identity was captured FOR, and the module really holds that
            // identity (`g_identKnown`). With nothing ever captured, nothing below runs.
            //
            // THE STRUCTURAL TRIPWIRE, kept here rather than left implicit: a row may only take
            // the identity when the plan recorded it as the engine's own placeholder or as the
            // module's own adapted place - so a row that is neither (the engine's freshly built
            // DATA row, whatever index it sits at) can never reach these writes, even if a
            // later change to the gate above got it wrong. When the tripwire is the only thing
            // that saved the row, the write counter does not move and `IDENTITY` says so.
            const bool haveSource = g_identKnown &&
                                    (rp.publishIndex == plan->identPublishRow) &&
                                    rp.adaption;
            if (haveSource) {
                // (1) the level text, through the engine's own WIDE assign (the same writer the
                //     engine's DATA arm used for it at 0x0048FBC7), and only when the capture
                //     really carried a text.
                if (plan->identTextKnown && rp.identUnits != 0u) {
                    WideAssignCall(rp.identSrcVa, rp.rowVa + kRowLevelOff, g_wideTarget);
                    ++identFields;
                }
                // (2) the gem and the badge, each only when it was captured non-empty.
                if (g_identGemChars != 0u) {
                    NarrowAssignCall((unsigned)(ULONG_PTR)g_identGem, rp.rowVa + kRowGemOff,
                                     g_narrowTarget);
                    ++identFields;
                }
                if (g_identBadgeChars != 0u) {
                    NarrowAssignCall((unsigned)(ULONG_PTR)g_identBadge, rp.rowVa + kRowBadgeOff,
                                     g_narrowTarget);
                    ++identFields;
                }
                // (3) the seven wargear cells, k-th to k-th, in the engine's own cell order
                //     (`+0x34 + k*0x0C`) and each only when its own cell was captured. A cell
                //     with no captured value is NOT written and is NOT blanked.
                for (unsigned k = 0; k < kWargearCells; ++k) {
                    if (g_identCellChars[k] == 0u) continue;
                    NarrowAssignCall((unsigned)(ULONG_PTR)g_identCell[k],
                                     rp.rowVa + kRowWargearBase + k * kRowWargearStride,
                                     g_narrowTarget);
                    ++identFields;
                    ++identCells;
                }
                // (4) the two ints: the engine publishes both as doubles from the payload
                //     record, but the DTO field itself is a plain int, so these are two 4-byte
                //     stores and NOT engine calls. They are written only when the capture read
                //     them, and only into THIS row.
                if (plan->identIntsKnown) {
                    *(unsigned*)(ULONG_PTR)(rp.rowVa + kRowWord2COff) = g_identWord2C;
                    *(unsigned*)(ULONG_PTR)(rp.rowVa + kRowWordA0Off) = g_identWordA0;
                    identStores += 2u;   // ONE STORE PER FIELD: `+0x2C` and `+0xA0`, 4 bytes each
                }
            }
        }
        if (rp.fillAi) {
            // THE AI COMPANION ROW'S OWN PRESENTATION. Every value written here is either the
            // engine's own formatted level (produced by the engine's own formatter for THIS
            // companion's persisted number, see `ConfiguredLevelText`) or the module's ONE neutral
            // gear member - and this branch is reachable only for a row the same resolution called
            // a tracked companion row, so the host's row can never take either.
            if (rp.aiLevelUnits != 0u && rp.companion >= 0 &&
                (unsigned)rp.companion < kCompanionRows) {
                WideAssignCall((unsigned)(ULONG_PTR)g_aiLevelW[rp.companion],
                               rp.rowVa + kRowLevelOff, g_wideTarget);
                ++aiLevels;
            }
            // Commit the seven gear cells in native cell order through engine writers.
            for (unsigned k = 0; k < rp.aiCells; ++k) {
                NarrowAssignCall((unsigned)(ULONG_PTR)rp.aiGear,
                                 rp.rowVa + kRowWargearBase + k * kRowWargearStride,
                                 g_narrowTarget);
                ++aiCells;
            }
            if (g_productSessionRequired != 0u && g_productSessionStateGood &&
                g_productSessionState.global_mode == LSS_MODE_AI &&
                rp.companion >= 0 && (unsigned)rp.companion < kCompanionRows) {
                if (AiKindIsAi(g_ai[rp.companion].kind) &&
                    PageWritable(rp.rowVa + kRowIdentSpanOff, kRowIdentSpanSize)) {
                    NarrowAssignCall((unsigned)(ULONG_PTR)"", rp.rowVa + kRowGemOff, g_narrowTarget);
                    NarrowAssignCall((unsigned)(ULONG_PTR)"", rp.rowVa + kRowBadgeOff, g_narrowTarget);
                    *(unsigned*)(ULONG_PTR)(rp.rowVa + kRowWordA0Off) = 0u;
                }
            }
            ++aiRows;
            // ... and the resolution the plan made, recorded for the log in the same place the write
            // happened, so `gear=` can never name a member this update did not write.
            rep->aiGear = rp.aiGear;
            rep->aiGearSrc = rp.aiGearSrc;
            // Count any attempted companion-presentation write to the host place at commit.
            if (plan->hostPlace >= 0 && (int)rp.publishIndex == plan->hostPlace)
                ++rep->aiHostPlaceWrites;
            // THE ROW THIS COMPANION'S PRESENTATION WENT TO, recorded as it is written (see
            // `VpReport::aiRowMap`): the published index and the companion index, appended in
            // vector order. Bounded by `kAiRowMapMax`; a piece that would not fit whole is dropped
            // rather than truncated mid-number, and `rows=` on the AI_ROW line still counts the
            // writes, so the two can never contradict each other silently.
            {
                char piece[16];
                _snprintf(piece, sizeof(piece) - 1u, "%s%u:%d", (aiMapLen != 0u) ? "|" : "",
                          rp.publishIndex, rp.companion);
                piece[sizeof(piece) - 1u] = '\0';
                const unsigned need = (unsigned)lstrlenA(piece);
                if (aiMapLen + need + 1u <= kAiRowMapMax) {
                    for (unsigned q = 0; q <= need; ++q) aiMap[aiMapLen + q] = piece[q];
                    aiMapLen += need;
                }
            }
            if (rp.companion >= 0 && (unsigned)rp.companion < kCompanionRows)
                rep->aiLevelUnits[rp.companion] = rp.aiLevelUnits;
        }
        if (rp.fillKind) {
            // The ONLY place this module ever writes these two bytes, and only for a row
            // the plan already holds: the switch is off => fillKind is false => no store.
            *(unsigned char*)(ULONG_PTR)(rp.rowVa + kRowByte30Off) = (unsigned char)rp.kind30;
            *(unsigned char*)(ULONG_PTR)(rp.rowVa + kRowByte31Off) = (unsigned char)rp.kind31;
            ++kinds;
        }
        ++filled;
    }
    rep->filled = filled;
    rep->namesWritten = names;
    rep->imagesWritten = images;
    rep->kindWritten = kinds;
    // THE HOST'S OWN ART, counted apart from the companions' so the log can say how many rows took
    // the DECLARED value rather than the engine's own (`images` counts every `+0x14` write).
    rep->hostArtWrites = hostImages;
    // THE AI COMPANION ROWS' OWN COUNTERS: `rows` moved only when a companion row planned the
    // presentation, `levels` is how many of them really got a text (a formatter that produced
    // nothing costs a row its level, never its cells), and `cells` is the writer calls behind it.
    rep->aiRowsWritten = aiRows;
    rep->aiLevelWrites = aiLevels;
    rep->aiCellWrites = aiCells;
    lstrcpynA(rep->aiRowMap, aiMap, sizeof(rep->aiRowMap));
    g_aiRowsWritten += aiRows;
    g_aiLevelWrites += aiLevels;
    g_aiCellWrites += aiCells;
    rep->identWrites = identFields + (identStores != 0u ? 1u : 0u);
    // `ident_stores` counts the 4-byte SCALAR STORES this module made on the host's row - TWO
    // when both `+0x2C` and `+0xA0` are written - and `ident_bytes` the bytes they moved, so
    // neither reading of the IDENTITY line's counters is ambiguous.
    rep->identStores = identStores;
    rep->identBytes = identStores * 4u;
    // The row the identity went to is the plan's own publish row, and it is only ever a row
    // that was NOT a data row (the planning gate above). Recorded for the log, not resolved
    // here: the value came from the capture, and this line only reports it. It is left 0 when
    // nothing was written, which is exactly what `ident_writes=0` says.
    rep->identRowWritten = 0u;
    for (unsigned i = 0; i < plan->rowCeiling; ++i) {
        if (plan->row[i].fillIdent) { rep->identRowWritten = plan->row[i].publishIndex; break; }
    }
    if (identFields + identStores != 0u) ++g_identUpdates;
    g_identCellsWritten += identCells;
    return kVpOk;
}

#if defined(LSS_UNIFIED_RUNTIME)
bool ReadHostLobbyContext(unsigned hero, lss::lobby::HostLobbyContext* out) {
    lss::runtime::LastStandInterfaceProviderLease provider;
    if (!provider.available() || !provider.providers().read_host_lobby_context) return false;
    return provider.providers().read_host_lobby_context(hero, out) == 1;
}

// Capture only the row path already copied by VpFillPlan from the engine DATA
// producer. DTO writes below never modify that native source or these caches.
bool PrepareHostLobbyDraw(const VpPlan& plan, const lss::lobby::HostLobbyContext& before,
                          lss::lobby::HostLobbyDraw* draw, unsigned* selectedLevel,
                          const char** reason) {
    *reason = "host_row_unavailable";
    if (!draw || plan.hostPlace < 0 || (unsigned)plan.hostPlace >= plan.rowCeiling) return false;
    const VpRowPlan& row = plan.row[plan.hostPlace];
    if (plan.dataRows >= 1u && plan.dataRows <= 3u) {
        g_hostLobbyHero = lss::lobby::kHostLobbyNoHero;
        if (plan.hostRow != plan.hostPlace || !plan.nativeHostPortraitCaptured ||
            !g_portraitValid || g_hostHero != kHostHeroNone) {
            *reason = "native_portrait_unavailable"; return false;
        }
        lss::lobby::HostLobbyPortrait roster[lss::kHeroCount];
        if (AiCustomHeroTableWhy()) {
            *reason = "portrait_roster_invalid"; return false;
        }
        for (unsigned i = 0u; i < lss::kHeroCount; ++i) {
            roster[i].hero = i;
            roster[i].path = lss::HeroPortrait(i);
        }
        g_hostLobbyHero = lss::lobby::HostLobbyHeroFromPortrait(g_portrait, roster, lss::kHeroCount);
        g_hostLobbyCapture = before;
        if (g_hostLobbyHero == lss::lobby::kHostLobbyNoHero) {
            *reason = "native_portrait_unknown_or_ambiguous"; return false;
        }
    } else if (plan.dataRows != 0u || !row.fillIdent || row.companion >= 0 ||
               !lss::lobby::HostLobbySameSelectionEpoch(before, g_hostLobbyCapture)) {
        *reason = "host_place_or_capture_stale"; return false;
    }
    lss::lobby::HostLobbyContext current = {}, confirmed = {};
    *reason = "profile_provider_unavailable";
    if (g_hostLobbyHero >= lss::kHeroCount || !ReadHostLobbyContext(g_hostLobbyHero, &current) ||
        !lss::lobby::HostLobbySameEpoch(before, current)) return false;
    *reason = "profile_absent_invalid_or_without_cells";
    if (!lss::lobby::HostLobbyProfileApplies(current, g_hostLobbyCapture, g_hostLobbyHero)) return false;
    *reason = "host_row_unwritable";
    if (!PageWritable(row.rowVa + kRowIdentSpanOff, kRowIdentSpanSize)) return false;
    *reason = "gear_art_unavailable";
    if (!lss::runtime::BuildHostLobbyGearImages(g_hostLobbyHero, current.ordinals,
                                                current.count, current.cells, draw)) return false;
    draw->rankGem[0] = '\0';
    draw->rankBadge[0] = '\0';
    (void)lss::FormatHeroRankArt(g_hostLobbyHero, current.level, draw->rankGem, sizeof(draw->rankGem),
                                 draw->rankBadge, sizeof(draw->rankBadge));
    *reason = "level_formatter_unavailable";
    if (!g_formatTextIntact()) return false;
    for (unsigned i = 0u; i < lss::lobby::kHostLobbyLevelCap; ++i) draw->level[i] = L'\0';
    if (!g_formatText(draw->level, kLevelFormatCap, kLevelFormatLocId, (int)current.level)) return false;
    draw->level[lss::lobby::kHostLobbyLevelCap - 1u] = L'\0';
    const unsigned units = WideUnits(draw->level);
    if (!units || units > kMaxLevelTextUnits) return false;
    *reason = "profile_changed";
    if (!ReadHostLobbyContext(g_hostLobbyHero, &confirmed) ||
        memcmp(&current, &confirmed, sizeof(current)) != 0) return false;
    *selectedLevel = current.level;
    *reason = "projected";
    return true;
}

struct HostLobbyWriterContext { unsigned row; };
void HostLobbyWriteLevel(void* raw, const wchar_t* level) {
    const HostLobbyWriterContext* context = (const HostLobbyWriterContext*)raw;
    WideAssignCall((unsigned)(ULONG_PTR)level, context->row + kRowLevelOff, g_wideTarget);
}
void HostLobbyWriteGear(void* raw, unsigned cell, const char* art) {
    const HostLobbyWriterContext* context = (const HostLobbyWriterContext*)raw;
    NarrowAssignCall((unsigned)(ULONG_PTR)art,
                     context->row + kRowWargearBase + cell * kRowWargearStride, g_narrowTarget);
}
void HostLobbyWriteRank(void* raw, const char* gem, const char* badge) {
    const HostLobbyWriterContext* context = (const HostLobbyWriterContext*)raw;
    NarrowAssignCall((unsigned)(ULONG_PTR)gem, context->row + kRowGemOff, g_narrowTarget);
    NarrowAssignCall((unsigned)(ULONG_PTR)badge, context->row + kRowBadgeOff, g_narrowTarget);
}

void TraceHostLobbyProjection(const lss::lobby::HostLobbyContext& context,
                              const VpPlan& plan, const char* reason, unsigned selectedLevel) {
    // A bounded optional diagnostic records the actual native portrait and the
    // resolved hero, without making release behavior depend on logging.
    static unsigned count = 0u, lastSerial = ~0u, lastHero = ~0u, lastRevision = ~0u;
    static const char* lastReason = 0;
    if (count >= 64u || (lastReason == reason && lastSerial == context.open_serial &&
        lastHero == g_hostLobbyHero && lastRevision == context.revision)) return;
    lastReason = reason; lastSerial = context.open_serial; lastHero = g_hostLobbyHero;
    lastRevision = context.revision; ++count;
    Log("HOST_LOBBY_PROJECTION outcome=%s mode=%u generation=%u serial=%u revision=%u "
        "native_data=%u portrait=\"%s\" hero=%u host_place=%d selected_level=%u",
        reason, context.mode, context.generation, context.open_serial, context.revision,
        plan.nativeHostPortraitCaptured ? 1u : 0u, g_portraitValid ? g_portrait : "(unavailable)",
        g_hostLobbyHero, plan.hostPlace, selectedLevel);
}

void ProjectGuestLobbyDataRow(const VpPlan& plan) {
    lss::runtime::LastStandInterfaceProviderLease provider;
    if (!provider.available()) return;
    if (provider.providers().record_projected_party_row_hero) {
        provider.providers().record_projected_party_row_hero(0u, g_hostLobbyHero);
    }
    const bool guestEligible = g_productSessionRequired != 0u && !g_productSessionTestSeam &&
        g_productSessionStateGood && g_productSessionState.global_mode == LSS_MODE_AI &&
        (plan.dataRows == 2u || plan.dataRows == 3u) &&
        (g_productSessionPresentationAi || g_guestEditableStandDown);
    if (!guestEligible) {
        if (provider.providers().record_projected_party_row_hero) {
            provider.providers().record_projected_party_row_hero(1u, lss::lobby::kHostLobbyNoHero);
            provider.providers().record_projected_party_row_hero(2u, lss::lobby::kHostLobbyNoHero);
        }
        return;
    }
    if (AiCustomHeroTableWhy()) return;
    lss::lobby::HostLobbyPortrait roster[lss::kHeroCount];
    for (unsigned i = 0u; i < lss::kHeroCount; ++i) {
        roster[i].hero = i;
        roster[i].path = lss::HeroPortrait(i);
    }
    unsigned guestSlotIdx = 0u;
    for (unsigned i = 0u; i < plan.rowCeiling && guestSlotIdx < 2u; ++i) {
        if (plan.row[i].wasByte31 != kDataRowByte31 || (int)i == plan.hostRow) continue;
        const unsigned curGuestSlot = guestSlotIdx++;
        const unsigned guestRowVa = plan.row[i].rowVa;
        StrWords imageNow;
        unsigned chars = 0u;
        if (!PageCovers(guestRowVa + kRowImageOff, kStrWordsSize) ||
            ReadStrWords(guestRowVa + kRowImageOff, &imageNow) != true ||
            CheckNarrowText(imageNow, &chars) != kTextOk || chars == 0u ||
            chars > kMaxPortraitChars || !PageCovers(imageNow.begin, chars + 1u)) {
            if (provider.providers().record_projected_party_row_hero) {
                provider.providers().record_projected_party_row_hero(1u + curGuestSlot, lss::lobby::kHostLobbyNoHero);
            }
            continue;
        }
        char guestPortrait[kMaxPortraitChars + 1u];
        for (unsigned k = 0u; k < chars; ++k)
            guestPortrait[k] = *(const char*)(ULONG_PTR)(imageNow.begin + k);
        guestPortrait[chars] = '\0';
        const unsigned guestHero = lss::lobby::HostLobbyHeroFromPortrait(
            guestPortrait, roster, lss::kHeroCount);
        if (provider.providers().record_projected_party_row_hero) {
            provider.providers().record_projected_party_row_hero(1u + curGuestSlot, guestHero);
        }
        if (guestHero >= lss::kHeroCount) continue;
        auto readGuestContext = [&](unsigned heroId, lss::lobby::HostLobbyContext* outCtx) -> int {
            if (provider.providers().read_guest_lobby_context_at) {
                return provider.providers().read_guest_lobby_context_at(curGuestSlot, heroId, outCtx);
            }
            return (curGuestSlot == 0u && provider.providers().read_guest_lobby_context)
                ? provider.providers().read_guest_lobby_context(heroId, outCtx)
                : 0;
        };
        lss::lobby::HostLobbyContext current = {}, confirmed = {};
        if (readGuestContext(guestHero, &current) != 1 ||
            current.mode != g_productSessionState.global_mode ||
            current.generation != g_productSessionState.generation ||
            current.profile_valid != 1u ||
            !PageWritable(guestRowVa + kRowIdentSpanOff, kRowIdentSpanSize)) {
            continue;
        }
        lss::lobby::HostLobbyDraw guestDraw = {};
        if (!lss::runtime::BuildHostLobbyGearImages(guestHero, current.ordinals,
                                                    current.count, current.cells, &guestDraw) ||
            !g_formatTextIntact()) {
            continue;
        }
        (void)lss::FormatHeroRankArt(guestHero, current.level, guestDraw.rankGem,
                                     sizeof(guestDraw.rankGem), guestDraw.rankBadge,
                                     sizeof(guestDraw.rankBadge));
        for (unsigned j = 0u; j < lss::lobby::kHostLobbyLevelCap; ++j) guestDraw.level[j] = L'\0';
        if (!g_formatText(guestDraw.level, kLevelFormatCap, kLevelFormatLocId, (int)current.level))
            continue;
        guestDraw.level[lss::lobby::kHostLobbyLevelCap - 1u] = L'\0';
        const unsigned units = WideUnits(guestDraw.level);
        if (!units || units > kMaxLevelTextUnits) continue;
        if (readGuestContext(guestHero, &confirmed) != 1 ||
            memcmp(&current, &confirmed, sizeof(current)) != 0) {
            continue;
        }
        HostLobbyWriterContext target = { guestRowVa };
        const lss::lobby::HostLobbyWriters writers = {
            &target, &HostLobbyWriteLevel, &HostLobbyWriteGear, &HostLobbyWriteRank
        };
        (void)lss::lobby::PublishHostLobbyDraw(guestDraw, writers);
    }
    while (guestSlotIdx < 2u) {
        if (provider.providers().record_projected_party_row_hero) {
            provider.providers().record_projected_party_row_hero(1u + guestSlotIdx, lss::lobby::kHostLobbyNoHero);
        }
        ++guestSlotIdx;
    }
}
#endif

// The whole fill, in one place: the handler calls it, and the self-tests call it
// directly so every guard can be driven without a game.
int VpFillRun(const unsigned long* frame, VpPlan* planOut, VpReport* repOut) {
    const bool productSessionFresh = RefreshProductSession();
#if defined(LSS_UNIFIED_RUNTIME)
    lss::lobby::HostLobbyContext hostContext = {};
    bool hostContextAvailable = false;
#endif
    VpPlan plan = {};
    VpReport rep = {};
    // Initialize the aggregates before a guard can copy them, including array tails.
    // The explicit fields below retain the existing sentinel and named defaults.
    for (unsigned i = 0; i < 3u; ++i) {
        plan.row[i].rowVa = 0; plan.row[i].emptyIndex = 0; plan.row[i].nameSrcVa = 0;
        plan.row[i].nameUnits = 0; plan.row[i].fillName = false; plan.row[i].fillImage = false;
        plan.row[i].emptyNameOnly = false;
        plan.row[i].fillKind = false; plan.row[i].kind30 = 0; plan.row[i].kind31 = 0;
        plan.row[i].hostArt = false;
        plan.row[i].wasByte30 = 0; plan.row[i].wasByte31 = 0; plan.row[i].wasNameUnits = 0;
        plan.row[i].wasName[0] = '\0'; plan.row[i].srcName[0] = '\0';
        plan.row[i].fillIdent = false; plan.row[i].publishIndex = 0; plan.row[i].identUnits = 0;
        plan.row[i].identSrcVa = 0; plan.row[i].adaption = false;
        plan.row[i].companion = -1; plan.row[i].fillAi = false;
        plan.row[i].aiLevelUnits = 0; plan.row[i].aiCells = 0;
        plan.row[i].aiCustomReason = 0;
        // A refused update reports no per-row skip as committed.
        plan.row[i].skipped = false; plan.row[i].skipWhy = 0;
    }
    plan.descriptorVa = 0; plan.descBegin = 0; plan.descEnd = 0; plan.descCap = 0; plan.rows = 0;
    plan.rowCeiling = 0; plan.gi = 0; plan.slotsVa = 0; plan.slotCount = 0;
    plan.dataRows = 0; plan.emptyRows = 0; plan.dataRowVa = 0; plan.histSum = 0;
    plan.gm = 0; plan.recCount = 0; plan.elCount = 0; plan.recCap = 0; plan.elCap = 0;
    plan.kindPlanned = 0; plan.rowsEmpty = 0; plan.hostRow = -1; plan.hostPlace = -1;
    plan.slotsSum = 0;
    plan.identPlanned = 0; plan.identRow = 0; plan.identValid = 0; plan.identPublishRow = 0;
    plan.identTextKnown = false; plan.identIntsKnown = false;
    plan.aiRows = 0; plan.aiCells = 0;
    plan.rowmap[0] = '\0'; plan.hostName[0] = '\0';
    rep.code = kVpOk; rep.why = "ok"; rep.call = g_tailCalls; rep.descriptorVa = 0; rep.rows = 0;
    rep.descBegin = 0; rep.descEnd = 0; rep.descCap = 0;
    rep.filled = 0; rep.namesWritten = 0; rep.imagesWritten = 0; rep.imagesSkipped = 0;
    rep.kindWritten = 0;
    rep.imageSource = "none"; rep.nameSource = kNameSourceNone; rep.firstWasUnits = 0;
    for (unsigned i = 0; i < 3u; ++i) rep.imageRow[i] = "none";
    rep.imgWrites = 0; rep.imgChars = 0; rep.portraitCollisions = 0;
    rep.hostArtWrites = 0; rep.hostCollisions = 0; rep.collision[0] = '\0';
    rep.gm = 0; rep.recCount = 0; rep.elCount = 0; rep.recCap = 0; rep.elCap = 0;
    rep.dataRows = 0; rep.emptyRows = 0; rep.histSum = 0; rep.srcRow = 0;
    rep.slotsSum = 0; rep.hostRow = -1; rep.hostPlace = -1;
    rep.rowmap[0] = '\0'; rep.hostName[0] = '\0';
    for (unsigned i = 0; i < 3u; ++i) { rep.emptyIdx[i] = 0u; rep.rowName[i][0] = '\0'; }
    rep.firstWasText[0] = '\0'; rep.firstNewText[0] = '\0';
    rep.firstByte30 = 0; rep.firstByte31 = 0; rep.noPartialWrite = 0;
    rep.identRow = 0; rep.identLevelChars = 0; rep.identGemChars = 0; rep.identBadgeChars = 0;
    rep.identWargearOn = 0; rep.identWargearMask = 0; rep.ident2C = 0; rep.identA0 = 0;
    rep.identInts = 0; rep.identText = 0; rep.identWrites = 0; rep.identRowWritten = 0;
    rep.identStores = 0; rep.identBytes = 0; rep.identLevel[0] = '\0';
    rep.aiRowsWritten = 0; rep.aiLevelWrites = 0; rep.aiCellWrites = 0; rep.aiSource = "none";
    rep.aiGear = kGearSrcNone; rep.aiGearSrc = kGearSrcNone;
    rep.aiRowMap[0] = '\0'; rep.aiHostPlaceWrites = 0;
    // Report row skips only after the guarded update admits them.
    rep.aiSkips = 0; rep.aiSkipMap[0] = '\0';
    rep.aiCustomWrites = 0; rep.aiCustomRefused = 0;
    for (unsigned c = 0; c < kCompanionRows; ++c) rep.aiLevelUnits[c] = 0u;
    // The configured-portrait verdicts start as "there was nothing to refuse": a companion with no
    // configured hero is exactly that, and its token is the `none` spelling rather than a stale
    // record from a previous update.
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        rep.aiCustomWhy[c] = "drawable";
        rep.aiCustomHero[c] = AiCustomHeroToken(g_ai[c].customHero);
    }

    if (g_productSessionRequired != 0u &&
        (!productSessionFresh || !g_productSessionStateGood ||
         (g_productSessionState.global_mode != LSS_MODE_AI &&
          g_productSessionState.global_mode != LSS_MODE_SOLO))) {
        rep.why = (!productSessionFresh || !g_productSessionStateGood)
                  ? g_productSessionFailure : "product_mode_not_local";
        rep.code = kGuardProductSessionState;
        CountGuard(kGuardProductSessionState);
        if (repOut) *repOut = rep;
        if (planOut) *planOut = plan;
        return kGuardProductSessionState;
    }

    if (g_inFill) {
        // The latch is taken by VpTailHit, so a direct nested call from a self-test
        // sees it too.
        ++g_reentrant;
        rep.why = "nested_fill";
        rep.code = kGuardOneWritePerUpdate;
        CountGuard(kGuardOneWritePerUpdate);
        if (repOut) *repOut = rep;
        if (planOut) *planOut = plan;
        return kGuardOneWritePerUpdate;
    }
    g_inFill = true;
#if defined(LSS_UNIFIED_RUNTIME)
    // Hold the existing reentry latch while the UI owner revalidates/copies
    // settings and while the engine's localizer and string writers run.
    hostContextAvailable = g_productSessionRequired != 0u &&
        !g_productSessionTestSeam && productSessionFresh && g_productSessionStateGood &&
        ((g_productSessionState.phase == LSS_SESSION_EDITABLE &&
          g_productSessionState.start_kind == LSS_START_NONE) ||
         LssSessionAllowsLocalWritesV1(&g_productSessionState)) &&
        (g_productSessionState.global_mode == LSS_MODE_SOLO ||
         g_productSessionState.global_mode == LSS_MODE_AI) &&
        ReadHostLobbyContext(lss::lobby::kHostLobbyNoHero, &hostContext) &&
        hostContext.mode == g_productSessionState.global_mode &&
        hostContext.generation == g_productSessionState.generation;
    if (hostContextAvailable && (!g_hostLobbyEpochKnown ||
        !lss::lobby::HostLobbySameSelectionEpoch(hostContext, g_hostLobbyCapture)))
        ResetHostLobbyCapture(hostContext);
#endif
    const int code = VpFillPlan(frame, &plan, &rep);
    if (code == kVpOk) {
        // The native DATA capture precedes every transient DTO write. Resolve
        // the complete host display before committing either of its fields.
#if defined(LSS_UNIFIED_RUNTIME)
        lss::lobby::HostLobbyDraw hostDraw = {};
        unsigned hostSelectedLevel = 0u;
        const char* hostReason = hostContextAvailable ? "solo_data_row_unavailable" :
            "host_context_unavailable";
        const bool hostDrawReady = hostContextAvailable &&
            (g_productSessionPresentationAi || plan.dataRows == 1u ||
             (g_guestEditableStandDown && g_productSessionState.global_mode == LSS_MODE_AI &&
              (plan.dataRows == 2u || plan.dataRows == 3u))) &&
            PrepareHostLobbyDraw(plan, hostContext, &hostDraw, &hostSelectedLevel, &hostReason);
        // SOLO keeps the engine's rows and commits only the eight host fields;
        // the existing placeholder adapter remains exclusive to product AI.
        if (g_productSessionRequired == 0u || g_productSessionPresentationAi)
            VpFillCommit(&plan, &rep);
        if (hostDrawReady) {
            HostLobbyWriterContext target = { plan.row[plan.hostPlace].rowVa };
            const lss::lobby::HostLobbyWriters writers = {
                &target, &HostLobbyWriteLevel, &HostLobbyWriteGear, &HostLobbyWriteRank
            };
            if (!lss::lobby::PublishHostLobbyDraw(hostDraw, writers)) hostReason = "draw_invalid";
        }
        ProjectGuestLobbyDataRow(plan);
        if (g_productSessionRequired != 0u && !g_productSessionTestSeam &&
            g_productSessionStateGood && (g_productSessionState.global_mode == LSS_MODE_AI ||
            g_productSessionState.global_mode == LSS_MODE_SOLO)) {
            if (!hostContextAvailable) {
                hostContext.mode = g_productSessionState.global_mode;
                hostContext.generation = g_productSessionState.generation;
            }
            TraceHostLobbyProjection(hostContext, plan, hostReason, hostSelectedLevel);
        }
#else
        VpFillCommit(&plan, &rep);
#endif
        rep.rows = plan.rows;
        rep.descBegin = plan.descBegin; rep.descEnd = plan.descEnd; rep.descCap = plan.descCap;
        rep.dataRows = plan.dataRows; rep.emptyRows = plan.emptyRows;
        ++g_fills;
        g_rowsFilled += rep.filled;
        g_namesWritten += rep.namesWritten;
        g_imagesWritten += rep.imagesWritten;
        g_kindsWritten += rep.kindWritten;
        g_hostArtRows += rep.hostArtWrites;
        for (unsigned i = 0; i < plan.rowCeiling; ++i) {
            if (!plan.row[i].fillImage) continue;
            if (lstrcmpA(plan.row[i].imgSrcKind, "table") == 0) ++g_imageRowsTable;
            else if (lstrcmpA(plan.row[i].imgSrcKind, "engine_data_row") == 0) ++g_imageRowsEngine;
        }
        if (rep.filled != 0u) {
            for (unsigned i = 0; i < plan.rowCeiling; ++i) {
                if (!plan.row[i].fillName) continue;
                lstrcpynA(rep.firstNewText, plan.row[i].srcName, sizeof(rep.firstNewText));
                break;
            }
        }
    } else {
        rep.code = code;
        rep.rows = plan.rows;
        rep.descBegin = plan.descBegin; rep.descEnd = plan.descEnd; rep.descCap = plan.descCap;
        rep.recCount = plan.recCount; rep.elCount = plan.elCount;
        rep.recCap = plan.recCap; rep.elCap = plan.elCap;
        rep.dataRows = plan.dataRows; rep.emptyRows = plan.emptyRows;
        // A REFUSED update plans nothing to write, so its own image view is cleared here - the
        // per-row labels the refusal line prints are the PLAN's ("what it would have written"),
        // and no counter may claim a portrait write that the commit never made.
        rep.imgWrites = 0;
        rep.imgChars = 0;
        if (rep.portraitCollisions != 0u) g_portraitCollisions += rep.portraitCollisions;
        CountGuard(code);
        // Count refusals that discard an already-planned row separately from refusals
        // before planning; neither path commits a write.
        if (plan.row[0].fillName || plan.rowsEmpty != 0u) {
            CountGuard(kGuardNoPartialWrite);
            rep.noPartialWrite = 1;
        }
    }
    g_inFill = false;

    if (repOut) *repOut = rep;
    if (planOut) *planOut = plan;
    return code;
}

// ===========================================================================
// 10. the handler, and the ABI the emitted stub calls
// ===========================================================================
// The stub pushes EBP and calls this function with that single cdecl argument. The
// executed-stub self-test drives the REAL bytes with EBP set to a synthetic frame, so
// the argument order is proved on this CPU, not assumed.
extern "C" void __cdecl VpTailHandler(const unsigned long* frame) {
    ++g_tailCalls;
    VpReport rep;
    VpPlan plan;
    const int code = VpFillRun(frame, &plan, &rep);

    if (code == kVpOk) {
        if (g_fills <= 12u || (g_fills % 200u) == 0u) {
            Log("FILL call=%u rows=%u empty=%u data=%u filled=%u names=%u images=%u kind_written=%u "
                "image_source=%s host_portrait_source=%s image_row=[%s|%s|%s] img_chars=%u collided=%u "
                "host_art=%s host_art_src=%s host_art_written=%u "
                "name_source=%s host_row=%d host_place=%d host_name=\"%s\" rowmap=[%s] "
                "wrote=[%s|%s|%s] desc=0x%08X begin=0x%08X end=0x%08X cap=0x%08X gm=0x%08X "
                "rec=%u/%u el=%u/%u hist=%u kindbytes=%u row0_was=\"%s\" b30=%u b31=%u slots=%u "
                "ident_writes=%u ident_row=%u ident_stores=%u ident_bytes=%u",
                g_tailCalls, rep.rows, rep.emptyRows, rep.dataRows, rep.filled, rep.namesWritten,
                rep.imagesWritten, rep.kindWritten, rep.imageSource, g_portraitSrc,
                rep.imageRow[0], rep.imageRow[1], rep.imageRow[2], rep.imgChars,
                rep.portraitCollisions,
                HostHeroToken(g_hostHero), g_hostHeroSrc, rep.hostArtWrites,
                rep.nameSource,
                rep.hostRow, rep.hostPlace, rep.hostName, rep.rowmap,
                rep.rowName[0], rep.rowName[1], rep.rowName[2],
                rep.descriptorVa, rep.descBegin, rep.descEnd, rep.descCap, rep.gm, rep.recCount,
                rep.recCap, rep.elCount, rep.elCap, rep.histSum, g_kindBytes, rep.firstWasText,
                rep.firstByte30, rep.firstByte31, rep.slotsSum,
                rep.identWrites, rep.identRowWritten, rep.identStores, rep.identBytes);
        }
        // THE IDENTITY LINE, once per update, in the module's own key=value style: what the
        // engine's DATA row carried (and therefore what CAN be re-applied) and what this update
        // actually wrote back. A field the engine left empty is visible here as 0 / an empty
        // string, which is the whole point of printing it - "wargear=0" is a MEASUREMENT, not a
        // guess, and `wargear_mask` says WHICH of the seven cells had a value.
        Log("IDENTITY call=%u src_row=%u valid=%u level=\"%s\" level_units=%u gem=%u badge=%u "
            "wargear=%u wargear_mask=0x%02X ints2c=0x%X intsA0=0x%X ints=%u text=%u "
            "ident_writes=%u ident_row=%u ident_stores=%u ident_bytes=%u ident_src=0x%08X",
            g_tailCalls, rep.identRow, g_identKnown ? 1u : 0u, rep.identLevel, rep.identLevelChars,
            rep.identGemChars, rep.identBadgeChars, rep.identWargearOn, rep.identWargearMask,
            rep.ident2C, rep.identA0, rep.identInts, rep.identText, rep.identWrites,
            rep.identRowWritten, rep.identStores, rep.identBytes, (unsigned)(ULONG_PTR)g_identLevelW);
        // THE AI COMPANION ROWS' OWN LINE, and only while the key is on: what the two companion
        // rows now carry and what THIS update wrote into them. `level1`/`level2` are the ENGINE'S
        // OWN formatted texts (the same call and loc id the DATA arm uses, from `ai<N>.level`) and
        // `gear` is the ONE neutral member all seven cells take (17.5). `unitsN=0` is the honest
        // "the formatter produced nothing for this companion": that row's `+0x20` was left exactly
        // as the engine wrote it - never blanked, never invented. Nothing on this line can be a
        // rolled race or hero: the schema has no such key and this branch reads none.
        if (g_aiRow != 0u) {
            Log("AI_ROW call=%u airow=%u airow_src=%s rows=%u levels=%u cells=%u gear=\"%s\" "
                "gear_src=%s gear_fallback=\"%s\" cells_per_row=%u ai_row=[%s] host_place=%d "
                "host_place_writes=%u "
                "level1=\"%s\" units1=%u src1=%s level2=\"%s\" units2=%u src2=%s "
                "level_form=engine_formattext formatter=%s no_source=%u",
                g_tailCalls, g_aiRow, g_aiRowSrc, rep.aiRowsWritten, rep.aiLevelWrites,
                rep.aiCellWrites, rep.aiGear, rep.aiGearSrc, kAiNeutralGearFallback, kWargearCells,
                rep.aiRowMap, rep.hostPlace, rep.aiHostPlaceWrites,
                g_aiLevelA[0], rep.aiLevelUnits[0], g_ai[0].levelSrc,
                g_aiLevelA[1], rep.aiLevelUnits[1], g_ai[1].levelSrc,
                rep.aiSource, g_aiLevelNoSource);
        }
        // THE CONFIGURED AI_CUSTOM PORTRAIT's own line, and only while its key is on: which
        // companion row drew the CONFIGURED hero's art this update, which token that hero is, and -
        // where a configured portrait could NOT be drawn - the name of the branch that refused it.
        // This is the line that makes the mode's own field falsifiable from a case's log: the
        // neutral avatar on a configured row and a portrait on an unconfigured one are both
        // visible here as the states they are, and `refused=` counts the companions whose
        // configured art this update could not produce (each with its reason named beside it).
        // ... and the gate is the SURFACE's (`AiKindSurfaceActive`), so a slot that DECLARED a kind
        // prints this line even with the enabler off - `ai_custom_enabler_off` is a fact an operator
        // has to be able to read, and the shipped store's log keeps the line exactly as before.
        if (AiKindSurfaceActive()) {
            char whyMap[kAiCustomMapMax];
            unsigned whyLen = 0u;
            whyMap[0] = '\0';
            for (unsigned c = 0; c < kCompanionRows; ++c) {
                const char* why = rep.aiCustomWhy[c] ? rep.aiCustomWhy[c] : "?";
                char piece[64];
                _snprintf(piece, sizeof(piece) - 1u, "%s%u:%s", (c == 0u) ? "" : "|", c + 1u, why);
                piece[sizeof(piece) - 1u] = '\0';
                const unsigned n = (unsigned)lstrlenA(piece);
                if (whyLen + n + 1u >= sizeof(whyMap)) break;
                for (unsigned i = 0; i <= n; ++i) whyMap[whyLen + i] = piece[i];
                whyLen += n;
            }
            // ... and the MATCH-SIDE identity the coherence rule compares it against, per companion:
            // `idxN` is the TOKEN's own canonical roster index, `idN` is
            // what `ai<N>.hero` - the MATCH's key, which this module READS and never writes - says,
            // and `id_srcN` is the rule that produced it. A refusal of the coherence rule therefore
            // names BOTH sides on ONE line (`hero1=chaos_sorcerer idx1=4 id1=3` is "the lobby would
            // draw roster 4 while the match will spawn roster 3"), which is the whole point of
            // having four distinct refusal names rather than one.
            char idText1[64], idText2[64];
            AiHeroIdLogText(0u, idText1, sizeof(idText1));
            AiHeroIdLogText(1u, idText2, sizeof(idText2));
            Log("AI_CUSTOM call=%u aicustom=%u aicustom_src=%s hero_table=%s writes=%u refused=%u "
                "ai_custom=[%s] hero1=%s hero2=%s idx1=%d idx2=%d id1=%s id2=%s id_src1=%s "
                "id_src2=%s kind1=%s kind2=%s art1=\"%s\" art2=\"%s\" skipped=%u ai_skip=[%s] "
                "(the configured hero's own "
                "art, from the "
                "STEERABLE roster, drawn only while it AGREES with `ai<N>.hero` - the MATCH's own "
                "key - on one engine roster index; a refused companion keeps the neutral avatar "
                "and not one byte of it is written; `skipped=` counts the rows an `OPEN`/`HUMAN` "
                "declaration left EXACTLY as vanilla published them, each named in `ai_skip=` as "
                "<row>:<companion>:<KIND>)",
                g_tailCalls, g_aiCustom, g_aiCustomSrc, "steerable_roster", rep.aiCustomWrites,
                rep.aiCustomRefused, whyMap, rep.aiCustomHero[0], rep.aiCustomHero[1],
                g_ai[0].customHero, g_ai[1].customHero, idText1, idText2,
                g_ai[0].heroIdSrc, g_ai[1].heroIdSrc,
                AiKindToken(AiEffectiveKind(0u)), AiKindToken(AiEffectiveKind(1u)),
                AiCustomArtOrNone(0), AiCustomArtOrNone(1), rep.aiSkips, rep.aiSkipMap);
        }
    } else if (g_tailCalls <= 8u || (g_tailCalls % 500u) == 0u) {
        // A REFUSAL IS NEVER SILENT. The guard name AND the sub-branch that refused, the
        // descriptor this module derived (its pointer, its three words and the row count),
        // the participant model as it was actually measured (gm + both layers' count and
        // capacity), the counted-histogram sum, the row kinds, and the ROW MAP as far as the
        // refusal allowed it to be built - so a reader sees which row was about to take which
        // companion name when the update was declined.
        Log("REFUSED guard=%s why=%s call=%u frame=0x%08X desc=0x%08X begin=0x%08X cap=0x%08X "
            "rows=%u data=%u empty=%u gm=0x%08X rec=%u/%u el=%u/%u hist=%u src_row=%u "
            "skipped=%u ai_skip=[%s] "
            "image_row=[%s|%s|%s] collided=%u host_collided=%u collision=[%s] "
            "host_art=%s host_art_src=%s host_art_written=0 "
            "host_row=%d host_place=%d host_name=\"%s\" rowmap=[%s] would_write=[%s|%s|%s] slots=%u "
            "kindbytes=%u airow=%u ident_writes=0 level=\"%s\" wargear=%u ints=%u text=%u "
            "(nothing was written)",
            GuardName(code), rep.why ? rep.why : "unspecified", g_tailCalls,
            (unsigned)(ULONG_PTR)frame, rep.descriptorVa, rep.descBegin, rep.descCap, rep.rows,
            rep.dataRows, rep.emptyRows, rep.gm, rep.recCount, rep.recCap, rep.elCount,
            rep.elCap, rep.histSum, rep.srcRow, rep.aiSkips, rep.aiSkipMap,
            rep.imageRow[0], rep.imageRow[1], rep.imageRow[2], rep.portraitCollisions,
            rep.hostCollisions, rep.collision,
            HostHeroToken(g_hostHero), g_hostHeroSrc,
            rep.hostRow, rep.hostPlace, rep.hostName, rep.rowmap,
            rep.rowName[0], rep.rowName[1], rep.rowName[2], rep.slotsSum, g_kindBytes,
            g_aiRow,
            rep.identLevel, rep.identWargearOn, rep.identInts, rep.identText);
    }
}

// ===========================================================================
// 11. patch machinery
// ===========================================================================
unsigned char g_saved[kSiteSteal];
void* g_stub = 0;
const unsigned char* g_site = (const unsigned char*)kSiteVa;

bool SiteBytesMatch()   { return BytesMatch(kSiteVa, kSiteBytes, kSiteSteal); }

// `8D 45 E8` is `lea eax,[ebp+disp8]`: modrm 0x45 is mod=01 / reg=EAX / rm=EBP, so the
// base register is EBP and the displacement is the SIGNED byte 0xE8 = -24. This function
// is the whole of "the descriptor's location is read off the instruction rather than
// assumed": it decodes that displacement instead of trusting kWrapDescDisp.
bool LeaNamesDescriptor(unsigned va) {
    if (!PageCovers(va, 3u)) return false;
    const unsigned char* p = (const unsigned char*)(ULONG_PTR)va;
    if (p[0] != 0x8D) return false;                 // lea r32, m
    if (p[1] != kWrapLeaModRm) return false;        // mod=01, reg=EAX, rm=EBP
    const int disp = (int)(signed char)p[2];
    return (unsigned)(-disp) == kWrapDescDisp;      // ... and it is exactly -0x18
}

// THE DERIVATION CHAIN, as bytes. Four hands, one address: the vector is ZEROED at
// 0x004900C2, handed to the PRODUCER at 0x004900D0 (which runs the fillers, which run the
// renderer, which appends the rows), handed to the PUBLISHER by the very bytes this module
// replays (its own window), and handed to the DESTRUCTOR at 0x004900EC. Two of those three
// `lea` instructions are checked here as well as the window's own, so the claim "this
// module's frame offset is the engine's descriptor" cannot survive a moved frame.
bool DescriptorDerivationIntact() {
    if (!BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) return false;
    if (!LeaNamesDescriptor(kSiteVa)) return false;
    if (!BytesMatch(kSiteVa + 4u, kWrapPushArg1Bytes, sizeof(kWrapPushArg1Bytes))) return false;
    if (!BytesMatch(kWrapZeroVa, kWrapZeroBytes, sizeof(kWrapZeroBytes))) return false;
    if (!LeaNamesDescriptor(kWrapLeaDispatcherVa)) return false;
    if (!CallTargetIs(kWrapDispatcherCallVa, kDispatcherVa)) return false;
    if (!LeaNamesDescriptor(kWrapLeaDtorVa)) return false;
    if (!CallTargetIs(kWrapDtorCallVa, kWrapDtorVa)) return false;
    return true;
}

// The engine's own instruction after this window must still be the publisher call, and the
// call BEFORE it must still be the producer: that pair is what makes this window the point
// where the rows exist and the publisher has not read them yet.
bool ExitsIntact() {
    return BytesMatch(kResumeVa, kResumeBytes, sizeof(kResumeBytes)) &&
           CallTargetIs(kResumeVa, kPublisherVa) &&
           CallTargetIs(kWrapDispatcherCallVa, kDispatcherVa);
}

// The writer's entry bytes: a drifted build must never be handed a call.
bool WritersIntact() {
    return BytesMatch(kWideAssignVa, kWideAssignBytes, sizeof(kWideAssignBytes)) &&
           BytesMatch(kNarrowAssignVa, kNarrowAssignBytes, sizeof(kNarrowAssignBytes));
}

// THE LEVEL FORMATTER'S OWN PRODUCER, as bytes: the DATA arm's call instruction must still read
// the slot this module reads, so "the engine's own formatter" is a measurement rather than a
// name. Checked at install beside the two writers (this is the third engine routine the fill
// calls, and the only one the `airow` presentation adds).
bool FormatCallSiteIntact() {
    return BytesMatch(kFormatTextCallVa, kFormatTextCallBytes, sizeof(kFormatTextCallBytes));
}

// THE GAME-STATE-OWNED WINDOWS, IN THE TWO STATES THAT ARE ACTUALLY POSSIBLE.
//
// An game-state telemetry window can contain original bytes or a five-byte jump to a
// committed readable executable stub. Other byte/target shapes refuse.
//
// The two ACCEPTED states, both READ from the process bytes:
//   * ORIGINAL - the engine's own five bytes are still at the window: the game-state telemetry is absent,
//     refused or failed closed. Allowed, and logged as such; nothing here needs it present.
//   * DETACHED - the window carries a 5-byte `E9 rel32` whose target is a COMMITTED, READABLE
//     and EXECUTABLE page (the game-state telemetry's own stub). Allowed, and logged with its target.
// Everything else - a different patch, a short or garbage jump, a target that is not a
// committed/readable/executable page - is FOREIGN and refuses under the existing
// `site_signature` guard, naming the window, the bytes it read and the bytes it wanted.
//
// DISJOINTNESS is the safety property and it is UNCHANGED: this module's own seven-byte window at
// 0x004900DC and ANY game-state-owned window must never overlap. It is evaluated BEFORE any byte is
// read, so no byte pattern can ever make an overlap acceptable, and the static verifier proves the
// same property against EVERY window in the game-state telemetry's build profile rather than only the pinned
// ones.
bool GameStateWindowDisjoint(unsigned va, unsigned len) {
    return (kSiteVa + kSiteSteal <= va) || (va + len <= kSiteVa);
}

// ... over the WHOLE table, so a window added to it cannot escape the property.
bool GameStateWindowsDisjoint() {
    for (unsigned w = 0; w < kGameStateWindowCount; ++w)
        if (!GameStateWindowDisjoint(kGameStateWindows[w].va, kGameStateWindows[w].len)) return false;
    return true;
}

enum GameStateWindowState {
    kGameStateWindowForeign  = 0,   // refuse: neither the original bytes nor a usable jump
    kGameStateWindowOriginal = 1,   // the engine's own bytes: the game-state telemetry is absent
    kGameStateWindowDetached = 2    // a 5-byte E9 rel32 into a readable, executable page
};

const char* GameStateWindowStateName(GameStateWindowState st) {
    switch (st) {
        case kGameStateWindowOriginal: return "original";
        case kGameStateWindowDetached: return "detached";
        default:                      return "foreign";
    }
}

// A jump target this module is willing to treat as the game-state telemetry's own stub: the page must be
// COMMITTED, READABLE and EXECUTABLE at the target itself, proved through this module's own two
// page guards - so "a readable data page" and "an executable but unreadable page" are refusals
// rather than assumptions.
bool GameStateStubTargetOk(unsigned va) {
    return PageCovers(va, 1u) && PageExecutable(va, 1u);
}

// The classification itself, over bytes that are READ. The caller passes the address, the
// original bytes and the window length, so the self-test can drive the SAME logic on a synthetic
// page and every entry of kGameStateWindows is only one of its callers. The target is computed
// exactly as the CPU computes it, 32-bit wrap included. No engine function is called and no byte
// is written.
GameStateWindowState ClassifyGameStateWindow(unsigned va, const unsigned char* original, unsigned len,
                                           unsigned* targetOut) {
    if (targetOut) *targetOut = 0u;
    if (va == 0u || !original || len != 5u) return kGameStateWindowForeign;   // `E9 rel32` is 5 bytes
    if (BytesMatch(va, original, len)) return kGameStateWindowOriginal;
    unsigned char op = 0;
    if (!ReadU8(va, &op)) return kGameStateWindowForeign;              // unreadable window
    if (op != 0xE9u) return kGameStateWindowForeign;                   // not the game-state telemetry's jump
    unsigned rel = 0;
    if (!ReadU32(va + 1u, &rel)) return kGameStateWindowForeign;       // unreadable/short jump
    const unsigned target = va + 5u + rel;
    if (!GameStateStubTargetOk(target)) return kGameStateWindowForeign; // not a callable page
    if (targetOut) *targetOut = target;
    return kGameStateWindowDetached;
}

// ONE window of the table, classified: disjointness FIRST (the safety property is decided before
// any byte is read), then the bytes. The game-state telemetry's absence is not this module's failure, and its
// presence is one of the two states above rather than a byte pattern this module can pin.
GameStateWindowState InspectGameStateWindow(const GameStateWindow& win, unsigned* targetOut) {
    if (targetOut) *targetOut = 0u;
    if (!GameStateWindowDisjoint(win.va, win.len)) return kGameStateWindowForeign;
    return ClassifyGameStateWindow(win.va, win.original, win.len, targetOut);
}

// The sentence that follows the measured state in the log line - the SAME line shape for every
// window of the table, so a reader of the next case's log sees each window's state and what it
// means without a second lookup.
const char* GameStateWindowNote(GameStateWindowState st) {
    switch (st) {
        case kGameStateWindowDetached:
            return "(detached: the game-state telemetry holds this window with its own 5-byte jump into its "
                   "stub - the configuration this module is built for)";
        case kGameStateWindowOriginal:
            return "(original: the engine's own five bytes are still here - the game-state telemetry is "
                   "absent, refused or failed closed; allowed, this module does not depend on it)";
        default:
            return "(foreign: neither of the two states above - refused by name below)";
    }
}

// The renderer's own facts: the TWO APPENDS that put the rows into the descriptor this module
// fills. They are what "the rows already exist" means, and they are re-read here rather than taken
// from the design notes.
//
// The renderer's ENTRY (0x0048F78D) is deliberately NOT pinned here: it is one of the game-state telemetry's
// own windows (`rt43_renderer_entry`, five bytes), so the install loop CLASSIFIES it against
// kGameStateWindows instead - pinning it as bytes is exactly what aborted case `bm4pe2c` while the
// game-state telemetry was installed. Neither append is an game-state telemetry site (they are 0x0048FC9F and 0x0048FD00;
// the game-state telemetry's nearest windows there are 0x0048F9A5 and 0x0048FD18), so both keep their pins and
// the appender they must name is still checked, call target and all.
bool RendererFactsIntact() {
    return CallTargetIs(kAppendDataRowVa, kAppenderVa) &&
           CallTargetIs(kAppendPadRowVa, kAppenderVa);
}

void* AllocNear(unsigned target, unsigned size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    for (unsigned delta = gran; delta < 0x70000000u; delta += gran) {
        void* p = VirtualAlloc((void*)(target - delta), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
        p = VirtualAlloc((void*)(target + delta), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return 0;
}

// The ONLY writer this module has to engine CODE. Every call site targets kSiteVa (the
// static verifier counts them: patch, restore, uninstall), and every write is followed
// by a cache flush.
bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    for (unsigned i = 0; i < len; ++i) ((unsigned char*)dst)[i] = ((const unsigned char*)src)[i];
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    VirtualProtect(dst, len, old, &old);
    return true;
}

// ===========================================================================
// 12. the stub, byte for byte
// ===========================================================================
// Stack walk, exactly (E = ESP at the site, B = the block base pushfd+pushad leave
// behind, B = E-36):
//
//   off  0  pushfd            ESP = E-4
//   off  1  pushad            ESP = B
//   off  2  push ebp          ESP = B-4   <- the ONE cdecl argument
//   off  3  mov eax, handler
//   off  8  call eax          its return address is popped by the call itself
//   off 10  add esp, 4        ESP = B     <- the argument is dropped again
//   off 13  popad             ESP = E-4, every register restored (EBP included)
//   off 14  popfd             ESP = E, the engine's own flags
//   off 15  the seven stolen bytes, verbatim, with the engine's own ECX
//   off 22  jmp 0x0048FD24    the engine's own next instruction
unsigned BuildStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                    //  0 pushfd
    out[n++] = 0x60;                                    //  1 pushad
    out[n++] = 0x55;                                    //  2 push ebp (the frame)
    out[n++] = 0xB8;                                    //  3 mov eax, <handler>
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&VpTailHandler;
    n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                   //  8 call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;  // 10 add esp, 4
    out[n++] = 0x61;                                    // 13 popad
    out[n++] = 0x9D;                                    // 14 popfd
    for (unsigned i = 0; i < kSiteSteal; ++i) out[n++] = kSiteBytes[i];   // 15..21
    out[n++] = 0xE9;                                    // 22 jmp <resume>
    { const int rel = (int)(kResumeVa - (stubVa + n + 4u)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

// A rel32 field of the emitted stub, decoded back: does the field at `fieldOff`
// (whose instruction ends at fieldOff+4) land exactly on `want`? The arithmetic is
// 32-bit and therefore wraps, which is what makes an allocation on the far side of the
// address space work instead of being rejected by a range test.
bool Rel32LandsOn(const unsigned char* stub, unsigned fieldOff, unsigned stubVa, unsigned want) {
    unsigned rel = 0;
    for (unsigned k = 0; k < 4u; ++k) rel |= (unsigned)stub[fieldOff + k] << (8 * k);
    return (unsigned)(stubVa + fieldOff + 4u + rel) == want;
}

bool StubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;
    if (stub[i++] != 0x60) return false;
    if (stub[i++] != 0x55) return false;
    if (stub[i++] != 0xB8) return false;
    unsigned handler = 0;
    for (unsigned k = 0; k < 4u; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&VpTailHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 || stub[i++] != 0x04) return false;
    if (stub[i++] != 0x61) return false;
    if (stub[i++] != 0x9D) return false;
    for (unsigned k = 0; k < kSiteSteal; ++k) if (stub[i++] != kSiteBytes[k]) return false;
    if (stub[i++] != 0xE9) return false;
    const unsigned field = i; i += kStubRelFieldSize;
    if (i != len) return false;
    if (field != kStubOffJmpField) return false;
    return Rel32LandsOn(stub, field, stubVa, kResumeVa);
}

// An exact ESP model of the emitted bytes: pushfd 4, pushad 32, `push ebp` 4, the call
// returns to the same ESP, `add esp,4` drops the argument, popad 32, popfd 4 - and then
// THE SEVEN REPLAYED BYTES, which are `lea eax,[ebp-0x18] ; push eax ; push [ebp+8]`:
// eight bytes of ARGUMENTS. The handler is called with ESP four below its own argument,
// and the continuation (the publisher call this stub jumps to) is entered with ESP EIGHT
// BELOW the site's entry ESP - which is exactly the stack the engine's own fall-through
// leaves for `call 0x0048FF09`. That subtraction is modelled here; the VALUES of the two
// pushed dwords are proved by the executed-stub check, on this CPU.
int StubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[64];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildStub(code, stubVa);
    const unsigned entryEsp = 0x00200000u;
    unsigned esp = entryEsp;
    unsigned i = 0;
    int rc = 0;
    if (code[i] != 0x9C) rc = 1; else { esp -= 4u; i += 1; }
    if (!rc) { if (code[i] != 0x60) rc = 2; else { esp -= 32u; i += 1; } }
    if (!rc) { if (code[i] != 0x55) rc = 3; else { esp -= 4u; i += 1; } }
    if (!rc) {
        if (code[i] != 0xB8) rc = 4;
        else {
            unsigned h = 0;
            for (unsigned k = 0; k < 4u; ++k) h |= (unsigned)code[i + 1u + k] << (8 * k);
            if (h != (unsigned)(ULONG_PTR)&VpTailHandler) rc = 5;
            i += 5;
        }
    }
    if (!rc) {
        if (code[i] != 0xFF || code[i + 1u] != 0xD0) rc = 6;
        else { if (esp != entryEsp - 40u) rc = 7; i += 2; }
    }
    if (!rc) {
        if (code[i] != 0x83 || code[i + 1u] != 0xC4 || code[i + 2u] != 0x04) rc = 8;
        else { esp += 4u; i += 3; }
    }
    if (!rc) { if (code[i] != 0x61) rc = 9; else { esp += 32u; i += 1; } }
    if (!rc) { if (code[i] != 0x9D) rc = 10; else { esp += 4u; i += 1; } }
    if (!rc) {
        for (unsigned k = 0; k < kSiteSteal; ++k) if (code[i + k] != kSiteBytes[k]) rc = 11;
        i += kSiteSteal;
        esp -= 8u;                       // the two pushes the replay leaves for the publisher
    }
    if (!rc) { if (code[i] != 0xE9) rc = 12; i += 5; }
    if (!rc && i != len) rc = 13;
    if (!rc && esp != entryEsp - 8u) rc = 14;
    if (!rc && !StubFieldsConsistent(code, stubVa, len)) rc = 15;
    if (!rc && StubFieldsConsistent(code, stubVa + 0x1000u, len)) rc = 16;
    if (!rc && StubFieldsConsistent(code, stubVa, len - 1u)) rc = 17;
    if (rc && detail && cap) {
        const char* m = nullptr;
        switch (rc) {
            case 1: m = "stub_pushfd;"; break;
            case 2: m = "stub_pushad;"; break;
            case 3: m = "stub_push_ebp;"; break;
            case 4: case 5: m = "stub_handler_operand;"; break;
            case 6: case 7: m = "stub_call_frame;"; break;
            case 8: m = "stub_add_esp;"; break;
            case 9: m = "stub_popad;"; break;
            case 10: m = "stub_popfd;"; break;
            case 11: m = "stub_replay;"; break;
            case 12: case 13: m = "stub_jmp;"; break;
            case 14: m = "stub_argument_stack;"; break;
            default: m = "stub_fields;"; break;
        }
        lstrcpynA(detail, m, cap);
    }
    return rc ? 0 : 1;
}

// ===========================================================================
// 13. install / uninstall
// ===========================================================================
void Uninstall();
bool Install() {
    LogInit();
    LoadConfig();
    LogConfig();
    // Report whether the selected standalone log is inside the module directory;
    // other Steam paths are refused before a log is created or armed.
    Log("LOBBY_PARTY LOG_BOUNDARY own_dir_steam=%u path=\"%s\" (a path carrying \\steamapps\\ or "
        "\\steam\\ is refused UNLESS it is inside this module's own directory; every other Steam path is refused before any write)",
        g_logOwnDirSteam, g_logPath[0] ? g_logPath : "(none)");
    // THE AI IDENTITY FILE IS READ HERE TOO, ONCE, AT INSTALL - and ONLY here: it is never read on
    // the hook path, and it is a SEPARATE file from the switch carrier so that neither can change
    // the other's meaning (3c). `LogAiConfig` states the effective level, the configured AI_CUSTOM
    // identity and loadout, and the source of each, on every install.
    LoadAiConfig();
    LogAiConfig();
    // This call's own state, never a previous call's: a later install with the switch on must
    // not still report DISABLED from an earlier one (the self-test host drives both in turn).
    g_disabled = false;

    if (g_productSessionConfigInvalid) {
        g_disabled = true;
        ++g_refusals;
        Log("LOBBY_PARTY REFUSED guard=product_session_config detail=%s (the product opt-in is present "
            "but malformed; no hook is installed and no lobby row is written)",
            g_productSessionConfigSrc);
        return false;
    }

    if (g_enable == 0u) {
        g_disabled = true;
        Log("DISABLED src=%s site=0x%08X (the compiled default is OFF and the switch is not on: no "
            "site was read, no byte was patched, no stub was allocated)", g_enableSrc, kSiteVa);
        return true;      // not a refusal: the operator did not ask for the fill
    }

    // ---- image guard: the analysed image, PE fields AND the file's SHA-256 --------------
    if (!PeIdentityOk()) {
        ++g_refusals;
        Log("ABORT guard=%s identity mismatch: moduleBase=0x%08X (want 0x%08X) machine=0x%04X "
            "(want 0x%04X) TimeDateStamp=0x%08X (want 0x%08X) SizeOfImage=0x%08X (want 0x%08X)",
            GuardName(kGuardImageSha256), g_seenBase, kImageBase, g_seenMachine, kMachineI386,
            g_seenTimeStamp, kTimeDateStamp, g_seenSizeOfImage, kSizeOfImage);
        CountGuard(kGuardImageSha256);
        return false;
    }
    if (!MainModuleSha256()) {
        ++g_refusals;
        Log("ABORT guard=%s sha256=%s want=%s src=%s (the running image is not the analysed build; "
            "NOTHING is installed)", GuardName(kGuardImageSha256),
            g_seenSha256[0] ? g_seenSha256 : "(none)", kExeSha256, g_shaSrc);
        CountGuard(kGuardImageSha256);
        return false;
    }

    // ---- patch guard: every byte this module depends on --------------------------------
    // The site bytes, the derivation chain that says WHERE the descriptor is at that site,
    // the two call instructions that make it the right point in time, the game-state telemetry's pin,
    // and the two engine writers.
    if (!SiteBytesMatch()) {
        ++g_refusals;
        char got[VP_HEX_CAP(kSiteSteal)], win[VP_HEX_CAP(16u)];
        HexLine(kSiteVa, kSiteSteal, got, sizeof(got));
        HexLine(kSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT guard=%s site bytes differ: base=0x%08X site=0x%08X read=[%s] "
            "want=[8D 45 E8 50 FF 75 08]", GuardName(kGuardSiteSignature), g_seenBase, kSiteVa, got);
        Log("ABORT site page detail: 16 bytes at 0x%08X = [%s]", kSiteVa & ~0x0Fu, win);
        CountGuard(kGuardSiteSignature);
        return false;
    }
    if (!DescriptorDerivationIntact()) {
        ++g_refusals;
        char a[VP_HEX_CAP(3u)], b[VP_HEX_CAP(3u)], c[VP_HEX_CAP(3u)];
        char d[VP_HEX_CAP(sizeof(kWrapZeroBytes))];
        HexLine(kSiteVa, 3u, a, sizeof(a));
        HexLine(kWrapLeaDispatcherVa, 3u, b, sizeof(b));
        HexLine(kWrapLeaDtorVa, 3u, c, sizeof(c));
        HexLine(kWrapZeroVa, sizeof(kWrapZeroBytes), d, sizeof(d));
        Log("ABORT guard=%s the descriptor derivation does not hold: window@0x%08X read=[%s] "
            "want=[8D 45 E8] (lea eax,[ebp-0x%X]); producer-lea@0x%08X read=[%s]; dtor-lea@0x%08X "
            "read=[%s]; zero@0x%08X read=[%s] want=[89 45 E8 89 45 EC]; dispatcher-call@0x%08X -> "
            "0x%08X (want 0x%08X); dtor-call@0x%08X -> 0x%08X (want 0x%08X) - the module does NOT "
            "know where the row vector is in this image and installs NOTHING",
            GuardName(kGuardSiteSignature), kSiteVa, a, kWrapDescDisp, kWrapLeaDispatcherVa, b,
            kWrapLeaDtorVa, c, kWrapZeroVa, d, kWrapDispatcherCallVa,
            CallTargetOf(kWrapDispatcherCallVa), kDispatcherVa, kWrapDtorCallVa,
            CallTargetOf(kWrapDtorCallVa), kWrapDtorVa);
        CountGuard(kGuardSiteSignature);
        return false;
    }
    if (!ExitsIntact()) {
        ++g_refusals;
        char a[VP_HEX_CAP(sizeof(kResumeBytes))];
        HexLine(kResumeVa, sizeof(kResumeBytes), a, sizeof(a));
        Log("ABORT guard=%s the window's neighbours changed: 0x%08X read=[%s] want=[E8 21 FE FF FF] "
            "-> 0x%08X (the publisher, want 0x%08X); the producer call 0x%08X -> 0x%08X (want "
            "0x%08X)", GuardName(kGuardSiteSignature), kResumeVa, a, CallTargetOf(kResumeVa),
            kPublisherVa, kWrapDispatcherCallVa, CallTargetOf(kWrapDispatcherCallVa), kDispatcherVa);
        CountGuard(kGuardSiteSignature);
        return false;
    }
    // ---- THE GAME-STATE-OWNED WINDOWS, ONE LOG LINE EACH -------------------------
    // Every window of kGameStateWindows is CLASSIFIED, never pinned: the engine's own bytes (the
    // game-state telemetry absent, refused or failed closed) and a 5-byte `E9 rel32` into a readable,
    // executable page (the game-state telemetry installed - the configuration this module is built for) both
    // pass; anything else, and any overlap with this module's own window, refuses by name. The log
    // line is written for EVERY window BEFORE any refusal, so the next case's log states each
    // window's measured state even when a later window is the one that refuses.
    for (unsigned w = 0; w < kGameStateWindowCount; ++w) {
        const GameStateWindow& win = kGameStateWindows[w];
        // Every game-state-owned window this module pins is `kGameStateWindowSteal` bytes, because
        // the game-state telemetry's own patch is a 5-byte `E9 rel32`. A table entry of any other width is a
        // source defect, and it refuses here - which is also what makes the dump buffer below
        // provably big enough for every window this loop can reach.
        if (win.va == 0u || win.original == 0 || win.len != kGameStateWindowSteal) {
            ++g_refusals;
            Log("ABORT guard=%s game-state-owned window #%u of %u is malformed: va=0x%08X len=%u "
                "(every game-state-owned window is %u bytes - the game-state telemetry's own `E9 rel32`)",
                GuardName(kGuardSiteSignature), w, kGameStateWindowCount, win.va, win.len,
                kGameStateWindowSteal);
            CountGuard(kGuardSiteSignature);
            return false;
        }
        unsigned gameStateTarget = 0u;
        const GameStateWindowState gameStateState = InspectGameStateWindow(win, &gameStateTarget);
        const unsigned disjoint = GameStateWindowDisjoint(win.va, win.len) ? 1u : 0u;
        // The capacity is `VP_HEX_CAP(...)`: two characters per byte, the separator between them
        // and the terminator. The old literal here was one byte short and silently dropped the
        // LAST byte - case `bm4pe2c`'s abort line read `read=[E9 6E 08 88 ]`, four of five bytes.
        char got[VP_HEX_CAP(kGameStateWindowSteal)];
        HexLine(win.va, win.len, got, sizeof(got));
        Log("GAME_STATE_TAIL site=0x%08X state=%s target=0x%08X disjoint=%u bytes=[%s] %s",
            win.va, GameStateWindowStateName(gameStateState), gameStateTarget, disjoint, got,
            GameStateWindowNote(gameStateState));
        if (disjoint != 0u && gameStateState != kGameStateWindowForeign) continue;
        ++g_refusals;
        if (disjoint == 0u) {
            // THE SAFETY PROPERTY, named as its own refusal: the two hooks would patch the same
            // bytes, which no byte pattern can make acceptable.
            Log("ABORT guard=%s game-state-owned window 0x%08X [0x%08X,0x%08X) OVERLAPS this "
                "module's site 0x%08X [0x%08X,0x%08X): the game-state telemetry's own window and this module's "
                "window are NOT disjoint, so NOTHING is installed",
                GuardName(kGuardSiteSignature), win.va, win.va, win.va + win.len, kSiteVa, kSiteVa,
                kSiteVa + kSiteSteal);
        } else {
            char want[VP_HEX_CAP(kGameStateWindowSteal)];
            BytesHex(win.original, win.len, want, sizeof(want));
            Log("ABORT guard=%s game-state-owned window 0x%08X is neither its pinned %u bytes nor a "
                "5-byte E9 rel32 into a readable, committed-executable page: read=[%s] want=[%s] "
                "or [E9 rel32 -> executable]; game-state telemetry=[0x%08X,0x%08X) module=[0x%08X,0x%08X) "
                "disjoint=%u", GuardName(kGuardSiteSignature), win.va, win.len, got, want, win.va,
                win.va + win.len, kSiteVa, kSiteVa + kSiteSteal, disjoint);
        }
        CountGuard(kGuardSiteSignature);
        return false;
    }
    // ---- THE RENDERER'S OWN APPENDS --------------------------------------------
    // The renderer's entry is NOT pinned here any more: it is one of the game-state telemetry's own windows
    // and the loop above classified it (`rt43_renderer_entry`, 0x0048F78D). What must still hold
    // as BYTES is the pair of appends that put the rows into the descriptor this module fills -
    // they are not game-state telemetry sites, so nothing may move them.
    if (!RendererFactsIntact()) {
        ++g_refusals;
        Log("ABORT guard=%s the renderer's appends moved: 0x%08X -> 0x%08X and 0x%08X -> 0x%08X "
            "(both want the appender 0x%08X): the rows this module fills would not be the renderer's "
            "own. (The renderer's entry 0x%08X is an game-state-owned window and is CLASSIFIED, not "
            "pinned - see its GAME_STATE_TAIL line above.)", GuardName(kGuardSiteSignature),
            kAppendDataRowVa, CallTargetOf(kAppendDataRowVa), kAppendPadRowVa,
            CallTargetOf(kAppendPadRowVa), kAppenderVa, kRendererEntryVa);
        CountGuard(kGuardSiteSignature);
        return false;
    }
    if (!WritersIntact()) {
        ++g_refusals;
        char a[VP_HEX_CAP(6u)], b[VP_HEX_CAP(6u)];
        HexLine(kWideAssignVa, sizeof(kWideAssignBytes), a, sizeof(a));
        HexLine(kNarrowAssignVa, sizeof(kNarrowAssignBytes), b, sizeof(b));
        Log("ABORT guard=%s the engine's writers are not the analysed bytes: wide@0x%08X read=[%s] "
            "want=[56 FF 15 74 7F F8]; narrow@0x%08X read=[%s] want=[8B C1 56 8D 70 01]",
            GuardName(kGuardSiteSignature), kWideAssignVa, a, kNarrowAssignVa, b);
        CountGuard(kGuardSiteSignature);
        return false;
    }
    // THE THIRD ENGINE ROUTINE the fill can call: the DATA arm's own formatter call. It is checked
    // here whether or not `airow` is on, because "the engine's own call still reads the slot this
    // module reads" is a property of the IMAGE, not of a switch - and the fill re-checks it per
    // update before it uses it.
    if (!FormatCallSiteIntact()) {
        ++g_refusals;
        char a[VP_HEX_CAP(6u)];
        HexLine(kFormatTextCallVa, sizeof(kFormatTextCallBytes), a, sizeof(a));
        Log("ABORT guard=%s the DATA arm's formatter call moved: 0x%08X read=[%s] want=[FF 15 24 75 "
            "F8 00] (Localizer::FormatText through [0x%08X]): this module will not call a formatter "
            "it cannot point at", GuardName(kGuardSiteSignature), kFormatTextCallVa, a,
            kFormatTextSlotVa);
        CountGuard(kGuardSiteSignature);
        return false;
    }
    g_siteVerified = true;

    for (unsigned i = 0; i < kSiteSteal; ++i) g_saved[i] = g_site[i];

    unsigned char* stub = (unsigned char*)AllocNear(kSiteVa, 0x100);
    if (!stub) { ++g_refusals; CountGuard(kGuardSiteSignature); Log("ABORT could not allocate a stub near the site"); return false; }
    unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    unsigned len = BuildStub(stub, stubVa);
    if (!StubFieldsConsistent(stub, stubVa, len)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ++g_refusals;
        CountGuard(kGuardSiteSignature);
        Log("ABORT stub rel32 fields do not resolve (stub=0x%08X site=0x%08X len=%u)", stubVa, kSiteVa, len);
        return false;
    }

    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)(stubVa - (kSiteVa + 5u));
#if defined(LSS_UNIFIED_RUNTIME)
    g_stub = stub;
    g_installed = true; // retain custody if a patch attempt has an ambiguous result
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        VirtualFree(stub, 0, MEM_RELEASE);
#endif
        ++g_refusals;
        CountGuard(kGuardSiteSignature);
        Log("ABORT could not patch the site");
        return false;
    }

    unsigned char back[kSiteSteal];
    for (unsigned i = 0; i < kSiteSteal; ++i) back[i] = g_site[i];
    for (unsigned i = 0; i < kSiteSteal; ++i) {
        if (back[i] != patch[i]) {
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
#if !defined(LSS_UNIFIED_RUNTIME)
            VirtualFree(stub, 0, MEM_RELEASE);
#endif
            ++g_refusals;
            CountGuard(kGuardSiteSignature);
            Log("ABORT read-back verification failed; the site was restored");
            return false;
        }
    }

    g_stub = stub;
    g_installed = true;
    Log("INSTALLED site=0x%08X steal=%u resume=0x%08X stub=0x%08X len=%u handler=0x%08X "
        "descriptor=EBP-0x%X (decoded from the site's own `8D 45 E8`) producer=0x%08X "
        "publisher=0x%08X game_state_window=0x%08X+%u (disjoint, pinned, never moved) "
        "wide=0x%08X narrow=0x%08X identity=sha256_ok", kSiteVa, kSiteSteal, kResumeVa, stubVa,
        len, (unsigned)(ULONG_PTR)&VpTailHandler, kWrapDescDisp, kDispatcherVa, kPublisherVa,
        kGameStateTailVa, kGameStateTailSteal, kWideAssignVa, kNarrowAssignVa);
    // The fields this module deliberately does NOT write, stated once so a reader of the
    // run log never has to infer it from the absence of a write.
    Log("NOT_WRITTEN +0x0C (Localizer::LocString): the engine's own empty row already carries a "
        "VALID LocString there (both words readable, vptr 0x%08X), the only value the engine's own "
        "data row puts there is the fixed localisation id GetString(9099222), and producing one "
        "would mean calling [0x%08X] - a by-value call whose return buffer is a HIDDEN POINTER and "
        "whose body carries its own SEH frame. Refused, not faked. It is NOT written under either "
        "switch.", kLocStringDllBaseVa + 0x8350u, kLocGetStringSlotVa);
    if (g_kindBytes == 0u) {
        Log("NOT_WRITTEN +0x30/+0x31: the row KIND pair is left EXACTLY as the engine wrote it "
            "(kindbytes=0). +0x31 is the kind (1 = the engine's empty row, 0 = its data row) and "
            "+0x30 is its uid-lookup result. Both are read and logged on every fill "
            "(`[lobby_party] kindbytes=1` in lss\\lobby_party_config.ini).");
    } else {
        Log("KINDBYTES ON (kindbytes=1): every row this update fills also takes the "
            "engine's own DATA-row pair +0x30:=%u +0x31:=%u instead of the empty-row "
            "pair it was built with. Nothing else changes and +0x0C is still never written.",
            kDataRowByte30, kDataRowByte31);
    }
    Log("IMAGE_SOURCE: the +0x14 portrait is now PER ROW. A companion row takes ITS OWN tracked "
        "entry's art (`hero_xs_*` - a real archive member, one per row, and no two entries may "
        "share one), and the HOST's own published place takes the engine's OWN captured path, "
        "unchanged. No two OCCUPIED rows may carry the same "
        "portrait string: the table's own entries are checked pairwise (`portrait_table_duplicate`) "
        "and the whole update is refused by name - `portrait_row_collision` when the engine's own "
        "untouched DATA row would collide with a companion's, and `host_portrait_collision` when "
        "the art the `hosthero` key made THIS MODULE declare for the host's row would. A row with "
        "no value at all is still left alone, with `image_row=[...]=empty` in the fill line.");
    // Optional host portrait override read from configuration.
    if (g_hostHero == kHostHeroNone) {
        Log("HOST_ART hosthero=%s src=%s raw=\"%s\": the host's own row keeps the ENGINE's +0x14 "
            "(read, re-applied when it is the published place, never replaced). This is the "
            "compiled default: `[lobby_party] hosthero=<token>` in lss\\lobby_party_config.ini is the "
            "only way this module ever writes that row's portrait.",
            HostHeroToken(g_hostHero), g_hostHeroSrc, g_hostHeroRaw);
    } else {
        Log("HOST_ART hosthero=%s src=%s art=\"%s\" chars=%u: the row this module resolves as the "
            "HOST's place takes THIS declared art through the engine's own narrow writer. It is a "
            "PRESENTATION CHOICE overriding the engine's default (FUN_00479700 / 0x0048A55D). Malformed and unknown "
            "tokens write nothing at all.",
            HostHeroToken(g_hostHero), g_hostHeroSrc, HostHeroPath(g_hostHero),
            HostHeroChars(g_hostHero));
    }
    return true;
}

void LogSummary() {
    if (!g_tailCalls && !g_installed && !g_disabled) return;
    Log("SUMMARY tail_calls=%u fills=%u rows_filled=%u names=%u images=%u kind_bytes_written=%u "
        "image_no_source_updates=%u data_rows_seen=%u portrait_captures=%u reentrant_refused=%u "
        "hist_baseline=%u first_layers=%u/%u kindbytes=%u ident_captures=%u ident_updates=%u "
        "ident_cells_written=%u image_rows_table=%u image_rows_engine=%u portrait_collisions=%u "
        "host_art=%s host_art_rows=%u "
        "sha256=%s site_verified=%u installed=%u "
        "disabled=%u refusals=%u",
        g_tailCalls, g_fills, g_rowsFilled, g_namesWritten, g_imagesWritten, g_kindsWritten,
        g_imageNoSource, g_dataRowsSeen, g_portraitCaptures, g_reentrant,
        g_histBaselineSet ? g_histBaseline : 0u, g_firstRecCount, g_firstElCount, g_kindBytes,
        g_identCaptures, g_identUpdates, g_identCellsWritten,
        g_imageRowsTable, g_imageRowsEngine, g_portraitCollisions,
        HostHeroToken(g_hostHero), g_hostArtRows,
        g_shaOk ? "ok" : "not_checked",
        g_siteVerified ? 1u : 0u, g_installed ? 1u : 0u, g_disabled ? 1u : 0u, g_refusals);
    Log("VP_GUARDS image_sha256=%u site_signature=%u vector_count=%u roster_counts=%u "
        "scenario_rows=%u participant_invariant=%u one_write_per_update=%u range_checked=%u "
        "row_bound=%u no_partial_write=%u frame_unreadable=%u session_count_unreadable=%u "
        "session_count_not_zero=%u session_zero=%u session_calls=%u",
        g_guardCounts[kGuardImageSha256], g_guardCounts[kGuardSiteSignature],
        g_guardCounts[kGuardVectorCount], g_guardCounts[kGuardRosterCounts],
        g_guardCounts[kGuardScenarioRows], g_guardCounts[kGuardParticipantInvariant],
        g_guardCounts[kGuardOneWritePerUpdate], g_guardCounts[kGuardRangeChecked],
        g_guardCounts[kGuardRowBound], g_guardCounts[kGuardNoPartialWrite],
        g_guardCounts[kGuardFrameUnreadable], g_guardCounts[kGuardSessionUnreadable],
        g_guardCounts[kGuardSessionNotZero], g_sessionShapeZero, g_sessionShapeCalls);
}

void Uninstall() {
    if (!g_installed) { LogSummary(); return; }
    LogSummary();
    WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
    if (g_stub) VirtualFree(g_stub, 0, MEM_RELEASE);
    g_stub = 0;
    g_installed = false;
    Log("UNINSTALLED original bytes restored at 0x%08X", kSiteVa);
}

// ===========================================================================
// 14. the synthetic writers: the engine's own conventions, on this CPU
// ===========================================================================
// Synthetic writers exercise the full fill using the engine calling conventions:
// ESI = wide source or ECX = narrow source, [esp+4] = destination, ret 4.
// Their destination uses the same three-word string-object layout.
unsigned g_synthWideCalls = 0, g_synthNarrowCalls = 0;
unsigned g_synthLastWideDest = 0, g_synthLastNarrowDest = 0;
// The last few (dest, src) pairs of each writer, so a failure can say exactly what the
// engine's-convention call delivered instead of only that something was wrong.
unsigned g_synthWideLog[4][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 } };
unsigned g_synthNarrowLog[4][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 } };
bool     g_synthReenter = false;
const unsigned long* g_synthReenterFrame = 0;
int      g_synthReenterGuard = 0;
unsigned g_synthWideLengths[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };

// A SEQUENCE POINT FOR THE SELF-TEST'S READBACKS. The counters and the synthetic engine's rows are
// ordinary objects, so an optimising build may hoist a read of either ACROSS the whole `SynthRun`
// call - and a readback that reports the state from BEFORE the update is worse than no readback at
// all, because it looks like a measurement. `VpObserve` is `noinline` and takes the addresses, so
// a read placed after it cannot be moved before it: the compiler has to assume the call may write
// through them. It is called at every place the self-test reads state back after an update.
__attribute__((noinline)) void VpObserve(const void* a, const void* b, const void* c) {
    static volatile const void* sink;
    sink = a; sink = b; sink = c;
    if (sink == (const void*)1) sink = 0;   // unreachable: keeps the stores observable
}

extern "C" void __cdecl SynthWideRecord(unsigned dest, const wchar_t* src) {
    (void)src;
    ++g_synthWideCalls;
    g_synthLastWideDest = dest;
    g_synthWideLog[(g_synthWideCalls - 1u) & 3u][0] = dest;
    g_synthWideLog[(g_synthWideCalls - 1u) & 3u][1] = (unsigned)(ULONG_PTR)src;
    if (g_synthReenter && g_synthReenterFrame) {
        VpReport rep;
        VpPlan plan;
        g_synthReenterGuard = VpFillRun(g_synthReenterFrame, &plan, &rep);
    }
}

extern "C" void __cdecl SynthNarrowRecord(unsigned dest, const char* src) {
    (void)src;
    ++g_synthNarrowCalls;
    g_synthLastNarrowDest = dest;
    g_synthNarrowLog[(g_synthNarrowCalls - 1u) & 3u][0] = dest;
    g_synthNarrowLog[(g_synthNarrowCalls - 1u) & 3u][1] = (unsigned)(ULONG_PTR)src;
    if (g_synthReenter && g_synthReenterFrame) {
        VpReport rep;
        VpPlan plan;
        g_synthReenterGuard = VpFillRun(g_synthReenterFrame, &plan, &rep);
    }
}

// The emitted wide writer (41 bytes):
//   0  8B 44 24 04   mov eax,[esp+4]        ; the destination object
//   4  89 30         mov [eax],esi          ; begin  = src
//   6  89 F2         mov edx,esi
//   8  66 83 3A 00   cmp word ptr [edx],0
//  12  74 05         je 19
//  14  83 C2 02      add edx,2
//  17  EB F5         jmp 8
//  19  89 50 04      mov [eax+4],edx        ; end    = src + len
//  22  83 C2 02      add edx,2
//  25  89 50 08      mov [eax+8],edx        ; cap    = end + 2
//  28  56            push esi               ; cdecl argument 2
//  29  50            push eax               ; cdecl argument 1
//  30  E8 <rel32>    call SynthWideRecord
//  35  83 C4 08      add esp,8
//  38  C2 04 00      ret 4
unsigned BuildSynthWideWriter(unsigned char* out, unsigned va) {
    unsigned n = 0;
    out[n++] = 0x8B; out[n++] = 0x44; out[n++] = 0x24; out[n++] = 0x04;
    out[n++] = 0x89; out[n++] = 0x30;
    out[n++] = 0x89; out[n++] = 0xF2;
    out[n++] = 0x66; out[n++] = 0x83; out[n++] = 0x3A; out[n++] = 0x00;
    out[n++] = 0x74; out[n++] = 0x05;
    out[n++] = 0x83; out[n++] = 0xC2; out[n++] = 0x02;
    out[n++] = 0xEB; out[n++] = 0xF5;
    out[n++] = 0x89; out[n++] = 0x50; out[n++] = 0x04;
    out[n++] = 0x83; out[n++] = 0xC2; out[n++] = 0x02;
    out[n++] = 0x89; out[n++] = 0x50; out[n++] = 0x08;
    out[n++] = 0x56;
    out[n++] = 0x50;
    out[n++] = 0xE8;
    { const int rel = (int)((unsigned)(ULONG_PTR)&SynthWideRecord - (va + n + 4u)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;
    out[n++] = 0xC2; out[n++] = 0x04; out[n++] = 0x00;
    return n;
}

// The emitted narrow writer (36 bytes), same skeleton with BYTE units and ECX = src:
//   0  8B 44 24 04   mov eax,[esp+4]
//   4  89 08         mov [eax],ecx
//   6  89 CA         mov edx,ecx
//   8  80 3A 00      cmp byte ptr [edx],0
//  11  74 03         je 16            <- THREE, not five: this loop's step is one byte
//  13  42            inc edx             (`inc edx`), where the wide writer's `add edx,2`
//  14  EB F8         jmp 8               is three
//  16  89 50 04      mov [eax+4],edx
//  19  42            inc edx
//  20  89 50 08      mov [eax+8],edx
//  23  51            push ecx
//  24  50            push eax
//  25  E8 <rel32>    call SynthNarrowRecord
//  30  83 C4 08      add esp,8
//  33  C2 04 00      ret 4
//
// The relative operand begins after its opcode; patch the operand only.
unsigned BuildSynthNarrowWriter(unsigned char* out, unsigned va) {
    unsigned n = 0;
    out[n++] = 0x8B; out[n++] = 0x44; out[n++] = 0x24; out[n++] = 0x04;
    out[n++] = 0x89; out[n++] = 0x08;
    out[n++] = 0x89; out[n++] = 0xCA;
    out[n++] = 0x80; out[n++] = 0x3A; out[n++] = 0x00;
    out[n++] = 0x74; out[n++] = 0x03;
    out[n++] = 0x42;
    out[n++] = 0xEB; out[n++] = 0xF8;
    out[n++] = 0x89; out[n++] = 0x50; out[n++] = 0x04;
    out[n++] = 0x42;
    out[n++] = 0x89; out[n++] = 0x50; out[n++] = 0x08;
    out[n++] = 0x51;
    out[n++] = 0x50;
    out[n++] = 0xE8;
    { const int rel = (int)((unsigned)(ULONG_PTR)&SynthNarrowRecord - (va + n + 4u)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;
    out[n++] = 0xC2; out[n++] = 0x04; out[n++] = 0x00;
    return n;
}

// Every byte of both emitted writers, positionally, with the branch displacements checked
// as arithmetic rather than as constants: `je` must land on the `mov [eax+4],edx` and the
// backward `jmp` must land on the `cmp`. Checking only the rel32 fields and the lengths -
// which is what this module did first - does NOT catch a wrong loop displacement.
bool SynthWriterBytesOk(const unsigned char* w, bool narrow) {
    const unsigned copyMov = narrow ? 0x08u : 0x30u;   // mov [eax],ecx vs mov [eax],esi
    if (w[0] != 0x8B || w[1] != 0x44 || w[2] != 0x24 || w[3] != 0x04) return false;
    if (w[4] != 0x89 || w[5] != copyMov) return false;
    if (narrow) {
        if (w[6] != 0x89 || w[7] != 0xCA) return false;
        if (w[8] != 0x80 || w[9] != 0x3A || w[10] != 0x00) return false;
        if (w[11] != 0x74 || w[12] != 0x03) return false;            // je 13+3 == 16
        if (w[13] != 0x42) return false;
        if (w[14] != 0xEB || (signed char)w[15] != -8) return false; // jmp 16-8 == 8
        if (w[16] != 0x89 || w[17] != 0x50 || w[18] != 0x04) return false;
        if (w[19] != 0x42) return false;
        if (w[20] != 0x89 || w[21] != 0x50 || w[22] != 0x08) return false;
        if (w[23] != 0x51 || w[24] != 0x50 || w[25] != 0xE8) return false;
        if (w[30] != 0x83 || w[31] != 0xC4 || w[32] != 0x08) return false;
        if (w[33] != 0xC2 || w[34] != 0x04 || w[35] != 0x00) return false;
        return true;
    }
    if (w[6] != 0x89 || w[7] != 0xF2) return false;
    if (w[8] != 0x66 || w[9] != 0x83 || w[10] != 0x3A || w[11] != 0x00) return false;
    if (w[12] != 0x74 || w[13] != 0x05) return false;                // je 14+5 == 19
    if (w[14] != 0x83 || w[15] != 0xC2 || w[16] != 0x02) return false;
    if (w[17] != 0xEB || (signed char)w[18] != -11) return false;    // jmp 19-11 == 8
    if (w[19] != 0x89 || w[20] != 0x50 || w[21] != 0x04) return false;
    if (w[22] != 0x83 || w[23] != 0xC2 || w[24] != 0x02) return false;
    if (w[25] != 0x89 || w[26] != 0x50 || w[27] != 0x08) return false;
    if (w[28] != 0x56 || w[29] != 0x50 || w[30] != 0xE8) return false;
    if (w[35] != 0x83 || w[36] != 0xC4 || w[37] != 0x08) return false;
    if (w[38] != 0xC2 || w[39] != 0x04 || w[40] != 0x00) return false;
    return true;
}

// ===========================================================================
// 15. the synthetic engine: a descriptor, a slot table, the invariant vectors
// ===========================================================================
const unsigned kSynthCanaryBytes = 64u;
// The "panel" word the wrapper's second push hands the publisher: it lives at [frame+8] and
// is what the executed-stub check must find on the stack at the continuation.
const unsigned kSynthPanel = 0x50A0E100u;

// Build a synthetic wrapper frame whose descriptor occupies the native
// publisher frame offset; decoys must not be mistaken for that descriptor.
struct SynthEnv {
    unsigned char rootPad[kGiRootOffset];                 // so root+0x118 == gi
    unsigned char gi[kGiSlotsPtr + 8u + 8u];              // +0x810 slots, +0x814 count
    unsigned char slots[kSlotCountMax * kSlotStride];
    unsigned char gm[0x328u + 8u];                        // +0x0C/+0x10/+0x14 and +0x320/+0x324/+0x328
    unsigned char wrapFrame[0x40u];                       // EBP's frame: [0x00] = EBP-0x18 = the descriptor
    unsigned char decoyDesc[0x10u];                       // the DECOY at the old (frame+0x0C) slot
    unsigned char decoyRows[3u * kRowStride];
    unsigned char before[kSynthCanaryBytes];
    unsigned char rows[3u * kRowStride];
    unsigned char after[kSynthCanaryBytes];
};
SynthEnv g_env;
SynthEnv g_pristine;

wchar_t g_wasName[3][32];        // the "Invite Friend?" placeholder each empty row carries
wchar_t g_dataName[32];          // the DATA row's own name (the host's, as the engine built it)
wchar_t g_slotName[8][32];       // the participants' names, as the tracked module writes them
wchar_t g_decoyName[32];
char    g_slotRace[8][16];
char    g_dataImage[kMaxPortraitChars + 1u];
char    g_decoyImage[kMaxPortraitChars + 1u];
char    g_emptyByte = 0;
unsigned char g_garbage = 0xCD;

// Seed synthetic row identity fields using the native string and gear layouts.
const unsigned kSynthCellsOn = 3u;
wchar_t g_dataLevel[32];
char    g_dataGem[kMaxIdentChars + 1u];
char    g_dataBadge[kMaxIdentChars + 1u];
char    g_dataCell[kWargearCells][kMaxIdentChars + 1u];
// THE SENTINELS. Row 0 of every synthetic layout carries DISTINCT identity values, chosen so
// that no assertion can pass by accident: a level text the DATA row never has, one gem/badge
// pair and seven cells that are all non-empty and all different from the DATA row's, and two
// ints that are neither of the DATA row's. On a data-row layout the module must not touch any
// of them (its own capture, and the "a re-apply never goes to a data row" rule); on the
// all-placeholder layout the re-apply must overwrite them with the CAPTURED values - so
// "left alone" and "re-applied" are both decided by comparing against these bytes.
wchar_t g_sentLevel[32];
char    g_sentGem[kMaxIdentChars + 1u];
char    g_sentBadge[kMaxIdentChars + 1u];
char    g_sentCell[kWargearCells][kMaxIdentChars + 1u];
const unsigned kSentWord2C = 0x5EED002Cu;
const unsigned kSentWordA0 = 0x5EED00A0u;
const unsigned kDataWord2C = 1u;      // the measured host row's own +0x2C
const unsigned kDataWordA0 = 2u;      // ... and its +0xA0 (the measured elite level)
// A well-formed EMPTY wide string object for a row that carries no level text.
wchar_t g_emptyLevel[2] = { 0, 0 };
// A well-formed EMPTY narrow string object for an identity field a caller did not ask for:
// `begin == end` on a readable byte, which the module's own reader classifies as `empty`
// (verdict `empty`) and never as a value - so a capture taken from such a row reports the
// field as ABSENT rather than reading whatever happened to be in memory.
char g_emptyIdent[2] = { 0, 0 };
// The pointer tables the row builder indexes by cell, so the cells are written from one place.
const char* const g_dataCells[kWargearCells] = {
    g_dataCell[0], g_dataCell[1], g_dataCell[2], g_dataCell[3],
    g_dataCell[4], g_dataCell[5], g_dataCell[6],
};
const char* const g_sentCells[kWargearCells] = {
    g_sentCell[0], g_sentCell[1], g_sentCell[2], g_sentCell[3],
    g_sentCell[4], g_sentCell[5], g_sentCell[6],
};
const char* const g_emptyCells[kWargearCells] = {
    g_emptyIdent, g_emptyIdent, g_emptyIdent, g_emptyIdent,
    g_emptyIdent, g_emptyIdent, g_emptyIdent,
};

// Model a local host, companion slots and native mission-owned slots.
const unsigned kTypesAllComputer = 0u;
const unsigned kTypesMeasuredLobby = 1u;
// The two states of the engine's participant model this module must accept: EMPTY while the
// lobby renders (the measured state) and BUILT once the table exists.
const unsigned kLayersEmpty = 0u;
const unsigned kLayersBuilt = 8u;
const unsigned kCapsWant = kParticipantRows;

unsigned EnvRoot()      { return (unsigned)(ULONG_PTR)&g_env.rootPad[0]; }
unsigned EnvGi()        { return EnvRoot() + kGiRootOffset; }
unsigned EnvSlots()     { return (unsigned)(ULONG_PTR)&g_env.slots[0]; }
unsigned EnvGm()        { return (unsigned)(ULONG_PTR)&g_env.gm[0]; }
unsigned EnvFrame()     { return (unsigned)(ULONG_PTR)&g_env.wrapFrame[kWrapDescDisp]; }
unsigned EnvPanel()     { return (unsigned)(ULONG_PTR)&g_env.wrapFrame[kWrapDescDisp + 8u]; }
unsigned EnvDesc()      { return (unsigned)(ULONG_PTR)&g_env.wrapFrame[0]; }
unsigned EnvDecoyDesc() { return (unsigned)(ULONG_PTR)&g_env.decoyDesc[0]; }
unsigned EnvDecoyRow(unsigned i) { return (unsigned)(ULONG_PTR)&g_env.decoyRows[0] + i * kRowStride; }
unsigned EnvRows()      { return (unsigned)(ULONG_PTR)&g_env.rows[0]; }
unsigned EnvRow(unsigned i) { return EnvRows() + i * kRowStride; }

// Every write these helpers perform goes into the PRISTINE image as well. The reason is
// the negative cases: a test that deliberately breaks one field (a slot count, a uid, a
// descriptor word) does so AFTER the environment was built, and the "the module wrote
// nothing" comparison must then be against the broken state - otherwise the test's own
// mutation reads as a write by the module.
void PutU32(unsigned va, unsigned v) {
    *(unsigned*)(ULONG_PTR)va = v;
    const unsigned base = (unsigned)(ULONG_PTR)&g_env;
    if (va >= base && va + 4u <= base + sizeof(g_env))
        *(unsigned*)(ULONG_PTR)((unsigned char*)&g_pristine + (va - base)) = v;
}
void PutU8(unsigned va, unsigned char v) {
    *(unsigned char*)(ULONG_PTR)va = v;
    const unsigned base = (unsigned)(ULONG_PTR)&g_env;
    if (va >= base && va + 1u <= base + sizeof(g_env))
        *(unsigned char*)(ULONG_PTR)((unsigned char*)&g_pristine + (va - base)) = v;
}

// A string object {begin, end, cap} over a module-owned buffer.
void PutStrWords(unsigned objVa, unsigned begin, unsigned end, unsigned cap) {
    PutU32(objVa + 0u, begin);
    PutU32(objVa + 4u, end);
    PutU32(objVa + 8u, cap);
}

// Writes a bounded ASCII string into a synthetic wide buffer (the engine's own
// `basic_string<wchar_t>` payloads in this environment).
void SynthFillWide(wchar_t* dst, unsigned capUnits, const char* ascii) {
    unsigned i = 0;
    for (; ascii[i] && i + 1u < capUnits; ++i) dst[i] = (wchar_t)(unsigned char)ascii[i];
    dst[i] = L'\0';
}

unsigned WideLen(const wchar_t* s) {
    unsigned n = 0;
    while (n < 64u && s[n]) ++n;
    return n;
}

// --- the identity fields of ONE synthetic row --------------------------------------------
// `PutRowIdentity` writes all eleven of them (the wide level text, the gem, the badge, the
// seven cells and the two ints) in the engine's own `{begin,end,cap}` shape, so a synthetic
// row looks to the capture exactly like the engine's DATA row does.
void PutRowIdentity(unsigned rowVa, const wchar_t* level, const char* gem, const char* badge,
                    const char* const* cells, unsigned word2C, unsigned wordA0) {
    // `level == 0` means "this row carries no level text", and then the wide object is left as
    // a well-formed EMPTY one rather than pointed at an arbitrary buffer.
    if (level != 0) {
        PutStrWords(rowVa + kRowLevelOff, (unsigned)(ULONG_PTR)level,
                    (unsigned)(ULONG_PTR)(level + WideLen(level)),
                    (unsigned)(ULONG_PTR)(level + 32u));
    } else {
        PutStrWords(rowVa + kRowLevelOff, (unsigned)(ULONG_PTR)g_emptyLevel,
                    (unsigned)(ULONG_PTR)g_emptyLevel,
                    (unsigned)(ULONG_PTR)(g_emptyLevel + 2u));
    }
    PutStrWords(rowVa + kRowGemOff, (unsigned)(ULONG_PTR)gem,
                (unsigned)(ULONG_PTR)(gem + lstrlenA(gem)),
                (unsigned)(ULONG_PTR)(gem + kMaxIdentChars + 1u));
    PutStrWords(rowVa + kRowBadgeOff, (unsigned)(ULONG_PTR)badge,
                (unsigned)(ULONG_PTR)(badge + lstrlenA(badge)),
                (unsigned)(ULONG_PTR)(badge + kMaxIdentChars + 1u));
    for (unsigned k = 0; k < kWargearCells; ++k) {
        const unsigned cell = rowVa + kRowWargearBase + k * kRowWargearStride;
        const char* s = cells[k];
        PutStrWords(cell, (unsigned)(ULONG_PTR)s, (unsigned)(ULONG_PTR)(s + lstrlenA(s)),
                    (unsigned)(ULONG_PTR)(s + kMaxIdentChars + 1u));
    }
    PutU32(rowVa + kRowWord2COff, word2C);
    PutU32(rowVa + kRowWordA0Off, wordA0);
}

// Builds the whole synthetic engine.
//   `rowKind[i]`: 0 = an empty row, 1 = the engine's own data row.
//   `rows`: how many rows the descriptor holds.
//   `slotCountOverride`: the GameInfo slot count (+0x814).
//   `layerCount`: the records AND elements COUNT. The capacities are always the engine's
//     eight, so `kLayersEmpty` is the measured lobby state (0/0 with caps 8/8) and
//     `kLayersBuilt` is the state after the participant table exists.
//   `typePattern`: kTypesAllComputer (slot 0 = type 0, slots 1-7 = type 1) or
//     kTypesMeasuredLobby (0,1,8,7,7,7,7,7 - the measured lobby table).
//   `identMode`: whether the NON-data rows carry the SENTINEL identity (`kIdentSentinels`).
//     The default `kIdentBlind` leaves an empty row's identity fields at zero, which is what
//     every pre-existing case relies on. THE DATA ROW is NOT optional: it always carries its
//     own `+0x2C = 1` / `+0xA0 = 2` (the builder has always written `+0x2C`, and one case
//     asserts it), and the measured level text, gem, badge and wargear cells when
//     `kIdentDataRow` is added - the shape the identity capture reads.
const unsigned kIdentBlind = 0u;
const unsigned kIdentDataRow = 1u;
const unsigned kIdentSentinels = 2u;
const unsigned kIdentBoth = kIdentDataRow | kIdentSentinels;
void SynthBuild(const unsigned* rowKind, unsigned rows, unsigned slotCountOverride,
                unsigned layerCount, unsigned typePattern, unsigned identMode = kIdentBlind) {
    for (unsigned i = 0; i < sizeof(g_env); ++i) ((unsigned char*)&g_env)[i] = 0xCD;
    for (unsigned i = 0; i < sizeof(g_env); ++i) ((unsigned char*)&g_env)[i] = 0x00;
    for (unsigned i = 0; i < 3u; ++i) SynthFillWide(g_wasName[i], 32u, "Invite Friend?");
    SynthFillWide(g_decoyName, 32u, "DECOY-MUST-NOT-BE-READ");
    for (unsigned i = 0; i < 8u; ++i) {
        char leaf[32];
        if (i == 0u) lstrcpynA(leaf, "HostPlayer", sizeof(leaf));
        else if (i == 1u) lstrcpynA(leaf, "AI Companion 1", sizeof(leaf));
        else if (i == 2u) lstrcpynA(leaf, "AI Companion 2", sizeof(leaf));
        else lstrcpynA(leaf, "AI Companion", sizeof(leaf));
        SynthFillWide(g_slotName[i], 32u, leaf);
        lstrcpynA(g_slotRace[i], "space_marine", sizeof(g_slotRace[i]));
    }
    lstrcpynA(g_dataImage, "generic\\fe\\game_setup\\heroes\\hero_test", sizeof(g_dataImage));
    lstrcpynA(g_decoyImage, "generic\\fe\\game_setup\\heroes\\decoy", sizeof(g_decoyImage));
    // THE DATA ROW'S IDENTITY: a wide `Level N` (the engine formats it with loc id 9122797),
    // the gem/badge pair and the seven wargear cells. THREE cells are left EMPTY on purpose -
    // an item id of 0xFFFF resolves to no object and the engine leaves that cell alone, so a
    // re-apply must write the three that exist and must not touch the four that do not.
    SynthFillWide(g_dataLevel, 32u, "Level 20");
    lstrcpynA(g_dataGem, "img://DATA:UI\\Textures\\generic\\level_gem", sizeof(g_dataGem));
    lstrcpynA(g_dataBadge, "img://DATA:UI\\Textures\\generic\\level_badge", sizeof(g_dataBadge));
    for (unsigned k = 0; k < kWargearCells; ++k) {
        if (k < kSynthCellsOn) {
            char cell[64];
            _snprintf(cell, sizeof(cell) - 1u, "img://DATA:UI\\Textures\\wargear\\cell%u", k);
            cell[sizeof(cell) - 1u] = '\0';
            lstrcpynA(g_dataCell[k], cell, sizeof(g_dataCell[k]));
        } else {
            g_dataCell[k][0] = '\0';
        }
    }
    // THE SENTINELS row 0 carries on EVERY layout: deliberately different from the DATA row's
    // values in every field, so "the module wrote the captured identity here" and "the module
    // left this row alone" are both decided by comparing against bytes that cannot be confused
    // with the captured ones.
    SynthFillWide(g_sentLevel, 32u, "SENTINEL LEVEL");
    lstrcpynA(g_sentGem, "img://DATA:UI\\Textures\\sentinel_gem", sizeof(g_sentGem));
    lstrcpynA(g_sentBadge, "img://DATA:UI\\Textures\\sentinel_badge", sizeof(g_sentBadge));
    for (unsigned k = 0; k < kWargearCells; ++k) {
        char cell[64];
        _snprintf(cell, sizeof(cell) - 1u, "img://DATA:UI\\Textures\\sentinel%u", k);
        cell[sizeof(cell) - 1u] = '\0';
        lstrcpynA(g_sentCell[k], cell, sizeof(g_sentCell[k]));
    }

    // the GameInfo and its slot table
    PutU32(EnvGi() + kGiSlotsPtr, EnvSlots());
    PutU32(EnvGi() + kGiSlotCount, slotCountOverride);
    static const unsigned kMeasuredTypes[8] = { 0u, 1u, 8u, 7u, 7u, 7u, 7u, 7u };
    for (unsigned i = 0; i < 8u; ++i) {
        const unsigned slot = EnvSlots() + i * kSlotStride;
        const unsigned type = (typePattern == kTypesMeasuredLobby) ? kMeasuredTypes[i]
                                                                   : ((i == 0u) ? 0u : 1u);
        PutU32(slot + kSlotType, type);
        PutStrWords(slot + kSlotWideName, (unsigned)(ULONG_PTR)g_slotName[i],
                    (unsigned)(ULONG_PTR)(g_slotName[i] + WideLen(g_slotName[i])),
                    (unsigned)(ULONG_PTR)(g_slotName[i] + 32u));
        PutStrWords(slot + kSlotRaceName, (unsigned)(ULONG_PTR)g_slotRace[i],
                    (unsigned)(ULONG_PTR)(g_slotRace[i] + lstrlenA(g_slotRace[i])),
                    (unsigned)(ULONG_PTR)(g_slotRace[i] + 16u));
        PutU32(slot + kSlotUidLo, kNoUid);
        PutU32(slot + kSlotUidHi, kNoUid);
    }

    // the participant model: both layers' COUNT and CAPACITY, at the engine's own offsets
    PutU32(EnvGm() + kRecordsFirstOff, layerCount ? (EnvGm() + 0x100u) : 0u);
    PutU32(EnvGm() + kRecordsCountOff, layerCount);
    PutU32(EnvGm() + kRecordsCapOff, kCapsWant);
    PutU32(EnvGm() + kElementsFirstOff, layerCount ? (EnvGm() + 0x200u) : 0u);
    PutU32(EnvGm() + kElementsCountOff, layerCount);
    PutU32(EnvGm() + kElementsCapOff, kCapsWant);

    // THE WRAPPER'S FRAME: [frame-0x18] is the descriptor, [frame+8] is the panel the
    // window pushes as the publisher's arg1, and [frame+0x0C] is the DECOY.
    PutU32(EnvFrame() + 0x0Cu, EnvDecoyDesc());            // the OLD offset: a decoy, never read
    PutU32(EnvFrame() + kFrameArg1Offset, kSynthPanel);    // [ebp+8]: what `push [ebp+8]` reads
    PutU32(EnvDesc() + kDescBeginOff, EnvRows());
    PutU32(EnvDesc() + kDescEndOff, EnvRows() + rows * kRowStride);
    PutU32(EnvDesc() + kDescCapOff, EnvRows() + 3u * kRowStride);
    // the decoy descriptor: a three-row vector over the decoy rows
    PutU32(EnvDecoyDesc() + kDescBeginOff, EnvDecoyRow(0));
    PutU32(EnvDecoyDesc() + kDescEndOff, EnvDecoyRow(3));
    PutU32(EnvDecoyDesc() + kDescCapOff, EnvDecoyRow(3));
    for (unsigned i = 0; i < 3u; ++i) {
        PutStrWords(EnvDecoyRow(i) + kRowNameOff, (unsigned)(ULONG_PTR)g_decoyName,
                    (unsigned)(ULONG_PTR)(g_decoyName + WideLen(g_decoyName)),
                    (unsigned)(ULONG_PTR)(g_decoyName + 32u));
        PutStrWords(EnvDecoyRow(i) + kRowImageOff, (unsigned)(ULONG_PTR)g_decoyImage,
                    (unsigned)(ULONG_PTR)(g_decoyImage + lstrlenA(g_decoyImage)),
                    (unsigned)(ULONG_PTR)(g_decoyImage + kMaxPortraitChars + 1u));
        PutU8(EnvDecoyRow(i) + kRowByte30Off, 0u);
        PutU8(EnvDecoyRow(i) + kRowByte31Off, 1u);         // fillable, if anything ever read it
    }

    // the rows themselves: the engine's own two kinds
    for (unsigned i = 0; i < 3u; ++i) {
        const unsigned row = EnvRow(i);
        const bool data = (i < rows) && (rowKind[i] == 1u);
        PutStrWords(row + kRowNameOff, (unsigned)(ULONG_PTR)g_wasName[i],
                    (unsigned)(ULONG_PTR)(g_wasName[i] + 14u),
                    (unsigned)(ULONG_PTR)(g_wasName[i] + 32u));
        PutU32(row + kRowLocOff, 0x222C8350u);          // the LocString's vptr word
        PutU32(row + kRowLocOff + 4u, 0x222CB444u);     // ... and its imp word
        // THE ROW'S IDENTITY FIELDS. The DATA row always carries its OWN two ints - the builder
        // has always written `+0x2C`, and one case asserts it - and it additionally carries the
        // measured level text, gem, badge and wargear cells when the caller asks for them, which
        // is the shape the identity CAPTURE reads. A non-data row only carries anything when the
        // caller asks for the SENTINELS; with the default nothing here runs at all, so an empty
        // row's identity fields stay zero and every pre-existing assertion keeps its meaning.
        if (data) {
            const bool rich = (identMode & kIdentDataRow) != 0u;
            PutRowIdentity(row, rich ? g_dataLevel : 0, rich ? g_dataGem : g_emptyIdent,
                           rich ? g_dataBadge : g_emptyIdent,
                           rich ? g_dataCells : g_emptyCells, kDataWord2C, kDataWordA0);
        } else if (identMode & kIdentSentinels) {
            PutRowIdentity(row, g_sentLevel, g_sentGem, g_sentBadge, g_sentCells,
                           kSentWord2C, kSentWordA0);
        }
        if (data) {
            // THE ENGINE'S OWN DATA ROW: the participant's own name in +0x00 (a padding row
            // carries the localized placeholder), a real portrait path in +0x14, and the
            // kind pair inverted (0/1 instead of 1/0).
            SynthFillWide(g_dataName, 32u, "HostPlayer");
            PutStrWords(row + kRowNameOff, (unsigned)(ULONG_PTR)g_dataName,
                        (unsigned)(ULONG_PTR)(g_dataName + WideLen(g_dataName)),
                        (unsigned)(ULONG_PTR)(g_dataName + 32u));
            PutStrWords(row + kRowImageOff, (unsigned)(ULONG_PTR)g_dataImage,
                        (unsigned)(ULONG_PTR)(g_dataImage + lstrlenA(g_dataImage)),
                        (unsigned)(ULONG_PTR)(g_dataImage + kMaxPortraitChars + 1u));
            // (`+0x2C` and `+0xA0` are the two identity ints written by PutRowIdentity above.)
            PutU8(row + kRowByte30Off, 1u);
            PutU8(row + kRowByte31Off, 0u);
        } else {
            PutStrWords(row + kRowImageOff, (unsigned)(ULONG_PTR)&g_emptyByte,
                        (unsigned)(ULONG_PTR)&g_emptyByte,
                        (unsigned)(ULONG_PTR)(&g_emptyByte + 1u));
            PutU8(row + kRowByte30Off, 0u);
            PutU8(row + kRowByte31Off, 1u);
        }
    }
    g_pristine = g_env;
}

// Give the human-row fixture distinct sentinel identity and portrait values,
// then require all kRowStride bytes to remain engine-owned.
wchar_t g_humanName[32];
char    g_humanArt[kMaxPortraitChars + 1u];
const char* const kHumanRowName = "RealPlayer-TWO";
const char* const kHumanRowArt  = "generic\\fe\\game_setup\\heroes\\hero_player_own";
void PutHumanRow(unsigned rowVa) {
    SynthFillWide(g_humanName, 32u, kHumanRowName);
    lstrcpynA(g_humanArt, kHumanRowArt, sizeof(g_humanArt));
    PutStrWords(rowVa + kRowNameOff, (unsigned)(ULONG_PTR)g_humanName,
                (unsigned)(ULONG_PTR)(g_humanName + WideLen(g_humanName)),
                (unsigned)(ULONG_PTR)(g_humanName + 32u));
    PutStrWords(rowVa + kRowImageOff, (unsigned)(ULONG_PTR)g_humanArt,
                (unsigned)(ULONG_PTR)(g_humanArt + lstrlenA(g_humanArt)),
                (unsigned)(ULONG_PTR)(g_humanArt + kMaxPortraitChars + 1u));
    // ... and the row stays an EMPTY row of the engine's own kind: `+0x30 = 0` / `+0x31 = 1` is
    // the pair the publisher pushes as the SWF's `isInvite`, and it is the state the skip must
    // leave untouched - the difference between `Invite Friend?` and an occupied row.
    PutU8(rowVa + kRowByte30Off, 0u);
    PutU8(rowVa + kRowByte31Off, 1u);
}

// The fake readers, so the fill's identity source is the synthetic table.
unsigned FakeRoot() { return EnvRoot(); }
unsigned FakeRootNone() { return 0u; }
unsigned FakeGm() { return EnvGm(); }
// The participant CENSUS route, behind a seam like the two readers above: the census is a
// consistency check the self-test drives through the synthetic GameInfo, and one case makes it
// prove the root itself unreadable. The uid pair the first revisions compared against is NOT
// read any more: the fill path takes no slot identity at all (see row mapping guard).
// The site's own instruction bytes are the ENGINE's; in this host they are not mapped, so the
// plan reads this seam. One self-test case flips it to prove the refusal branch by name.
bool FakeSiteResumeOk()    { return true; }
bool FakeSiteResumeBroken() { return false; }

// --- THE ENGINE'S FORMATTER, AS THE SYNTHETIC ENGINE ---------------------------------------
// The formatter the fill calls in this host: `__stdcall`, the engine's own four arguments, and
// the engine's own contract - it writes the level text into the caller's buffer and returns
// whether it produced one. Its OUTPUT depends on the arguments exactly as the engine's does (the
// loc id decides the words, the value decides the digits), so the self-test can prove that the
// module passes the ENGINE'S OWN loc id and cap and the COMPANION'S OWN configured number; a
// build that passed another id, another cap or another companion's level cannot produce the text
// the cases assert. `g_synthFormatCalls`/`Last*` keep the arguments for the assertions.
unsigned g_synthFormatCalls = 0;
int      g_synthFormatLastId = 0, g_synthFormatLastValue = 0;
unsigned g_synthFormatLastCap = 0;
bool __stdcall SynthFormatText(wchar_t* buf, unsigned cap, int locId, int value) {
    ++g_synthFormatCalls;
    g_synthFormatLastId = locId;
    g_synthFormatLastValue = value;
    g_synthFormatLastCap = cap;
    if (buf == 0 || cap < 16u) return false;
    buf[0] = L'\0';
    if (locId != kLevelFormatLocId) return false;        // the engine has no such string
    if (value < 1 || value > 20) return false;           // the engine's own level range
    static const wchar_t kWord[] = L"Level ";
    unsigned n = 0u;
    for (unsigned i = 0; kWord[i] && n + 1u < cap; ++i) buf[n++] = kWord[i];
    wchar_t digits[4];
    unsigned d = 0u;
    unsigned v = (unsigned)value;
    if (v >= 10u) digits[d++] = (wchar_t)(L'0' + (v / 10u) % 10u);
    digits[d++] = (wchar_t)(L'0' + v % 10u);
    for (unsigned i = 0; i < d && n + 1u < cap; ++i) buf[n++] = digits[i];
    buf[n] = L'\0';
    return n != 0u;
}
bool FakeFormatIntactOk()     { return true; }
bool FakeFormatIntactBroken() { return false; }
// THE `airow` TARGET RULE'S OWN REFUSING DIRECTION. The shipped mapping cannot produce a row that
// is a tracked companion by index while its name came from the host's buffer (or that IS the
// host's own published place), which is exactly why the rule exists - so the self-test drives that
// state through the same kind of seam the two above use, and the refusal it must produce is the
// one a real regression of the mapping would produce: `ai_row_host_place`, nothing written, not
// even one formatter call.
bool FakeAiRowTargetNotCompanion(const VpPlan& plan, const VpRowPlan& rp) {
    (void)plan; (void)rp;
    return false;
}
// A formatter that is present and callable but produces NOTHING (the engine's localiser without
// that string). It is the direction that must cost a row its LEVEL and nothing else: the field is
// left exactly as the engine wrote it, the seven cells are still written, and the module counts
// the missing text instead of inventing one.
bool __stdcall SynthFormatTextEmpty(wchar_t* buf, unsigned cap, int locId, int value) {
    ++g_synthFormatCalls;
    g_synthFormatLastId = locId;
    g_synthFormatLastValue = value;
    g_synthFormatLastCap = cap;
    if (buf != 0 && cap != 0u) buf[0] = L'\0';
    return false;
}

// How many bytes the two environments differ in, and the first/last differing offset.
struct EnvDiff { unsigned count; unsigned firstOffset; unsigned lastOffset; };
EnvDiff DiffEnv() {
    EnvDiff d; d.count = 0; d.firstOffset = 0; d.lastOffset = 0;
    const unsigned char* a = (const unsigned char*)&g_env;
    const unsigned char* b = (const unsigned char*)&g_pristine;
    for (unsigned i = 0; i < sizeof(g_env); ++i) {
        if (a[i] != b[i]) {
            if (d.count == 0u) d.firstOffset = i;
            d.lastOffset = i;
            ++d.count;
        }
    }
    return d;
}

// Compare changed bytes against declared plan spans, including kind bytes
// only for cases that explicitly enable them.
bool AllChangesInsidePlannedSpans(bool allowKindBytes, bool allowHostIdentity) {
    const unsigned char* a = (const unsigned char*)&g_env;
    const unsigned char* b = (const unsigned char*)&g_pristine;
    const unsigned rowsBase = static_cast<unsigned>(offsetof(SynthEnv, rows));
    for (unsigned i = 0; i < sizeof(g_env); ++i) {
        if (a[i] == b[i]) continue;
        bool allowed = false;
        for (unsigned r = 0; r < 3u && !allowed; ++r) {
            const unsigned nameOff = rowsBase + r * kRowStride + kRowNameOff;
            const unsigned imageOff = rowsBase + r * kRowStride + kRowImageOff;
            if (i >= nameOff && i < nameOff + kStrWordsSize) allowed = true;
            if (i >= imageOff && i < imageOff + kStrWordsSize) allowed = true;
            const bool wasEmpty =
                b[rowsBase + r * kRowStride + kRowByte31Off] == (unsigned char)kEmptyRowByte31;
            if (allowKindBytes && wasEmpty) {
                const unsigned b30 = rowsBase + r * kRowStride + kRowByte30Off;
                const unsigned b31 = rowsBase + r * kRowStride + kRowByte31Off;
                if (i == b30 || i == b31) allowed = true;
            }
            if (allowHostIdentity && wasEmpty) {
                // the level text: the three words of its object at +0x20
                const unsigned levelOff = rowsBase + r * kRowStride + kRowLevelOff;
                if (i >= levelOff && i < levelOff + kStrWordsSize) allowed = true;
                // the gem/badge and the seven cells: three words each
                const unsigned narrow[2] = { kRowGemOff, kRowBadgeOff };
                for (unsigned f = 0; f < 2u; ++f) {
                    const unsigned off = rowsBase + r * kRowStride + narrow[f];
                    if (i >= off && i < off + kStrWordsSize) allowed = true;
                }
                for (unsigned k = 0; k < kWargearCells; ++k) {
                    const unsigned off = rowsBase + r * kRowStride + kRowWargearBase +
                                         k * kRowWargearStride;
                    if (i >= off && i < off + kStrWordsSize) allowed = true;
                }
                // the two ints: four bytes each
                const unsigned w2c = rowsBase + r * kRowStride + kRowWord2COff;
                const unsigned wa0 = rowsBase + r * kRowStride + kRowWordA0Off;
                if (i >= w2c && i < w2c + 4u) allowed = true;
                if (i >= wa0 && i < wa0 + 4u) allowed = true;
            }
        }
        if (!allowed) return false;
    }
    return true;
}

// The row's own name text, read back through the engine's layout.
void RowNameAscii(unsigned rowVa, char* out, unsigned cap) {
    out[0] = '\0';
    StrWords w;
    if (!ReadStrWords(rowVa + kRowNameOff, &w)) return;
    unsigned units = 0;
    if (CheckWideText(w, &units) != kTextOk) return;
    WideToAscii((const wchar_t*)(ULONG_PTR)w.begin, units, out, cap);
}

unsigned RowNameBegin(unsigned rowVa) {
    StrWords w;
    if (!ReadStrWords(rowVa + kRowNameOff, &w)) return 0u;
    return w.begin;
}

unsigned RowImageBegin(unsigned rowVa) {
    StrWords w;
    if (!ReadStrWords(rowVa + kRowImageOff, &w)) return 0u;
    return w.begin;
}

// --- the identity fields of a synthetic row, read back through the engine's layout --------
// `RowWideAscii`/`RowNarrowAscii` render a field's text; the `*Begin` functions return the
// object's own `begin` WORD, which is what identifies the SOURCE BUFFER the engine's writer
// was handed (a value read back from the row is the strongest form of "this is where the text
// came from"). An absent or malformed field renders as "" and a zero begin.
void RowWideAscii(unsigned fieldVa, char* out, unsigned cap) {
    out[0] = '\0';
    StrWords w;
    if (!ReadStrWords(fieldVa, &w)) return;
    unsigned units = 0;
    if (CheckWideText(w, &units) != kTextOk) return;
    WideToAscii((const wchar_t*)(ULONG_PTR)w.begin, units, out, cap);
}

void RowNarrowAscii(unsigned fieldVa, char* out, unsigned cap) {
    out[0] = '\0';
    StrWords w;
    if (!ReadStrWords(fieldVa, &w)) return;
    unsigned chars = 0;
    if (CheckNarrowText(w, &chars) != kTextOk) return;
    NarrowToAscii((const char*)(ULONG_PTR)w.begin, chars, out, cap);
}

unsigned RowFieldBegin(unsigned fieldVa) {
    StrWords w;
    if (!ReadStrWords(fieldVa, &w)) return 0u;
    return w.begin;
}

// ===========================================================================
// 16. the synthetic self-test (no game, no patch of game code)
// ===========================================================================
int SelfTest(char* detail, unsigned cap) {
    unsigned n = 0;
    detail[0] = '\0';
    const char* msg = 0;

    // --- the pinned constants -------------------------------------------------
    if (kSiteVa != 0x004900DCu) msg = "site_va_wrong;";
    else if (kSiteSteal != 7u) msg = "site_steal_wrong;";
    else if (kSiteBytes[0] != 0x8D || kSiteBytes[1] != 0x45 || kSiteBytes[2] != 0xE8 ||
             kSiteBytes[3] != 0x50 || kSiteBytes[4] != 0xFF || kSiteBytes[5] != 0x75 ||
             kSiteBytes[6] != 0x08) msg = "site_bytes_wrong;";
    else if (kResumeVa != kSiteVa + kSiteSteal) msg = "resume_not_site_plus_steal;";
    else if (kResumeVa != 0x004900E3u) msg = "resume_va_wrong;";
    else if (kResumeBytes[0] != 0xE8 || kResumeBytes[1] != 0x21 || kResumeBytes[4] != 0xFF)
        msg = "resume_bytes_wrong;";
    // THE DESCRIPTOR'S LOCATION: the instruction's own modrm and displacement.
    else if (kWrapDescDisp != 0x18u) msg = "desc_disp_wrong;";
    else if (kWrapDescDispByte != 0xE8u || kWrapLeaModRm != 0x45u) msg = "desc_decode_wrong;";
    else if (kWrapArg1Disp != 0x08u) msg = "arg1_disp_wrong;";
    else if (kWrapPushArg1Bytes[0] != 0xFF || kWrapPushArg1Bytes[1] != 0x75 ||
             kWrapPushArg1Bytes[2] != 0x08) msg = "push_arg1_bytes_wrong;";
    else if (kWrapVa != 0x004900B3u || kPublisherVa != 0x0048FF09u || kDispatcherVa != 0x00490103u)
        msg = "wrapper_route_wrong;";
    else if (kWrapZeroVa != 0x004900C2u || kWrapZeroBytes[0] != 0x89 || kWrapZeroBytes[1] != 0x45 ||
             kWrapZeroBytes[2] != 0xE8) msg = "zero_site_wrong;";
    else if (kWrapLeaDispatcherVa != 0x004900D0u || kWrapLeaDtorVa != 0x004900ECu)
        msg = "derivation_leas_wrong;";
    else if (kWrapLeaBytes[0] != 0x8D || kWrapLeaBytes[1] != 0x45 || kWrapLeaBytes[2] != 0xE8)
        msg = "derivation_lea_bytes_wrong;";
    else if (kWrapDispatcherCallVa != 0x004900D7u || kWrapDtorCallVa != 0x004900F0u ||
             kWrapDtorVa != 0x0049055Cu) msg = "derivation_calls_wrong;";
    // The game-state telemetry's pin stays, and EVERY game-state-owned window must be disjoint from this
    // module's own - the arithmetic is spelled here as well as in the predicate, so a table entry
    // added later cannot turn the safety property into a comment.
    else if (kGameStateTailVa != 0x0048FD18u) msg = "game_state_tail_va_wrong;";
    else if (kGameStateTailSteal != 5u) msg = "game_state_tail_steal_wrong;";
    else if (kGameStateWindowSteal != 5u) msg = "game_state_window_steal_wrong;";
    else if (kGameStateWindowMaxLen != kGameStateWindowSteal)
        msg = "game_state_window_max_len_wrong;";
    else if (kGameStateWindowCount != 2u) msg = "game_state_window_table_size;";
    else if (kGameStateWindows[0].va != kRendererEntryVa ||
             kGameStateWindows[0].original != kRendererEntryBytes ||
             kGameStateWindows[0].len != kGameStateWindowSteal) msg = "game_state_window_entry_wrong;";
    else if (kGameStateWindows[1].va != kGameStateTailVa ||
             kGameStateWindows[1].original != kGameStateTailBytes ||
             kGameStateWindows[1].len != kGameStateWindowSteal) msg = "game_state_window_tail_wrong;";
    else if (!(kSiteVa + kSiteSteal <= kGameStateWindows[0].va ||
               kGameStateWindows[0].va + kGameStateWindows[0].len <= kSiteVa))
        msg = "game_state_window_overlaps;";
    else if (kGameStateWindows[1].va != 0x0048FD18u) msg = "game_state_window_tail_va_wrong;";
    else if (!GameStateWindowsDisjoint()) msg = "game_state_window_overlaps;";
    // the three state NAMES the log prints, for every window of the table
    else if (lstrcmpA(GameStateWindowStateName(kGameStateWindowOriginal), "original") != 0 ||
             lstrcmpA(GameStateWindowStateName(kGameStateWindowDetached), "detached") != 0 ||
             lstrcmpA(GameStateWindowStateName(kGameStateWindowForeign), "foreign") != 0)
        msg = "game_state_window_state_names_wrong;";
    else if (lstrlenA(GameStateWindowNote(kGameStateWindowDetached)) == 0 ||
             lstrlenA(GameStateWindowNote(kGameStateWindowOriginal)) == 0 ||
             lstrlenA(GameStateWindowNote(kGameStateWindowForeign)) == 0 ||
             lstrcmpA(GameStateWindowNote(kGameStateWindowDetached),
                      GameStateWindowNote(kGameStateWindowOriginal)) == 0 ||
             lstrcmpA(GameStateWindowNote(kGameStateWindowDetached),
                      GameStateWindowNote(kGameStateWindowForeign)) == 0)
        msg = "game_state_window_note_wrong;";
    else if (kGameStateTailBytes[0] != 0x8B || kGameStateTailBytes[1] != 0x4D ||
             kGameStateTailBytes[2] != 0xF4 || kGameStateTailBytes[3] != 0x5F ||
             kGameStateTailBytes[4] != 0x5E) msg = "game_state_tail_bytes_wrong;";
    else if (kRendererEntryVa != 0x0048F78Du) msg = "renderer_entry_wrong;";
    else if (kRendererEntryBytes[0] != 0xB8 || kRendererEntryBytes[1] != 0x79 ||
             kRendererEntryBytes[2] != 0x7D || kRendererEntryBytes[3] != 0xF0 ||
             kRendererEntryBytes[4] != 0x00) msg = "renderer_entry_bytes_wrong;";
    else if (kAppendDataRowVa != 0x0048FC9Fu || kAppendPadRowVa != 0x0048FD00u ||
             kAppenderVa != 0x00490592u) msg = "append_sites_wrong;";
    else if (kRowStride != 0xB8u) msg = "row_stride_wrong;";
    else if (kRowNameOff != 0x00u || kRowLocOff != 0x0Cu || kRowImageOff != 0x14u ||
             kRowLevelOff != 0x20u || kRowWord2COff != 0x2Cu || kRowByte30Off != 0x30u ||
             kRowByte31Off != 0x31u) msg = "row_field_offsets_wrong;";
    else if (kEmptyRowByte30 != 0u || kEmptyRowByte31 != 1u || kDataRowByte31 != 0u)
        msg = "row_kind_values_wrong;";
    else if (kWideAssignVa != 0x00419E80u) msg = "wide_writer_va_wrong;";
    else if (kNarrowAssignVa != 0x00410078u) msg = "narrow_writer_va_wrong;";
    else if (kWideAssignBytes[0] != 0x56 || kWideAssignBytes[1] != 0xFF ||
             kWideAssignBytes[2] != 0x15) msg = "wide_writer_bytes_wrong;";
    else if (kNarrowAssignBytes[0] != 0x8B || kNarrowAssignBytes[1] != 0xC1 ||
             kNarrowAssignBytes[2] != 0x56) msg = "narrow_writer_bytes_wrong;";
    else if (kWideCopyAssignVa != 0x00410098u) msg = "wide_copy_assign_va_wrong;";
    else if (kEngineNameAssignVa != 0x0048F842u) msg = "engine_name_assign_wrong;";
    else if (kGiRootGlobalVa != 0x01335A78u || kGiRootOffset != 0x118u) msg = "gi_route_wrong;";
    else if (kGiSlotsPtr != 0x810u || kGiSlotCount != 0x814u) msg = "gi_slots_wrong;";
    else if (kSlotStride != 0xA8u || kSlotWideName != 4u || kSlotUidLo != 0x60u ||
             kSlotUidHi != 0x64u || kNoUid != 0xFFFFFFFFu) msg = "slot_layout_wrong;";
    else if (kGmHandleVa != 0x01335678u || kGmPtrOff != 4u) msg = "gm_route_wrong;";
    else if (kRecordsCountOff != 0x10u || kElementsCountOff != 0x324u ||
             kRecordsFirstOff != 0x0Cu || kRecordsCapOff != 0x14u ||
             kElementsFirstOff != 0x320u || kElementsCapOff != 0x328u)
        msg = "invariant_offsets_wrong;";
    else if (kParticipantRows != 8u || kSlotCountMax != 8u) msg = "participant_rows_wrong;";
    else if (kDataRowMax != 1u || kEmptyRowMin != 1u) msg = "row_kind_bounds_wrong;";
    else if (kCompanionRows != 2u || kCompanionSlotsMax != 2u) msg = "companion_bounds_wrong;";
    else if (kTypeHumanLocal != 0u || kTypeHumanRemote != 3u) msg = "human_types_wrong;";
    // the tracked visible-party table: the companions' names, and NOTHING from the slots
    else if (lstrcmpW(kCompanionName0, L"AI Companion 1") != 0 ||
             lstrcmpW(kCompanionName1, L"AI Companion 2") != 0) msg = "companion_table_wrong;";
    else if (kCompanionTable[0].units != 14u || kCompanionTable[1].units != 14u)
        msg = "companion_units_wrong;";
    else if (kCompanionTable[0].text != kCompanionName0 || kCompanionTable[1].text != kCompanionName1)
        msg = "companion_table_pointers_wrong;";
    else if (lstrcmpA(kCompanionAscii0, "AI Companion 1") != 0 ||
             lstrcmpA(kCompanionAscii1, "AI Companion 2") != 0) msg = "companion_ascii_wrong;";
    else if (lstrcmpA(kNameSourceTable, "table") != 0 || lstrcmpA(kNameSourceNone, "none") != 0)
        msg = "name_source_labels_wrong;";
    else if (kDataRowByte30 != 1u) msg = "data_row_byte30_wrong;";
    else if (kKindBytesDefault != 0u) msg = "kindbytes_default_not_off;";
    // THE HOST'S OWN ART: the key, the compiled default (`none` = leave the engine's value alone),
    // the two required tokens, and the table's own shape. Every entry must be a real, bounded
    // `hero_xs_*` path in the engine's own form - the form two live runs measured - so a literal
    // that drifted into the `img://DATA:` spelling, grew a `.dds`, or lost its prefix is caught
    // here rather than on a screenshot.
    // ... and the COMPANION ROWS' OWN PRESENTATION (`airow`): its key, its compiled default (OFF),
    // the ONE neutral gear member - which must be a real `UI\Textures` member in the engine's own
    // `img://` DTO form, must name NO race, NO hero and NO item, and (defect D7) must be an
    // icon-class member whose own pixels are opaque at the edge and carry the painted frame - and
    // the engine's own formatter's four facts (its call site, its import slot, its loc id and its
    // cap), because the level text's whole legitimacy rests on them being the DATA arm's own.
    else if (lstrcmpA(kAiKeyRowPresentation, "airow") != 0) msg = "airow_key_wrong;";
    else if (kAiRowDefault != 0u) msg = "airow_default_not_off;";
    // Exercise both the composed neutral member and its neutral fallback.
    else if (lstrcmpA(kAiNeutralGearAsset,
                      "img://DATA:UI\\Textures\\generic\\icon_quick_tips\\wargear_unknown") != 0)
        msg = "airow_gear_asset_wrong;";
    else if (lstrcmpA(kAiNeutralGearFallback,
                      "img://DATA:UI\\Textures\\generic\\fe\\game_load\\mp_status_random") != 0)
        msg = "airow_gear_fallback_wrong;";
    else if (lstrcmpA(kAiNeutralGearAsset, kAiNeutralGearFallback) == 0)
        msg = "airow_gear_members_not_distinct;";
    else if (lstrcmpA(kGearOverlayRel,
                      "GameAssets\\Data\\ui\\textures\\generic\\icon_quick_tips\\wargear_unknown.dds") != 0)
        msg = "airow_gear_overlay_path_wrong;";
    else if (ContainsRaceOrHeroToken(kAiNeutralGearAsset)) msg = "airow_gear_asset_race_specific;";
    else if (ContainsRaceOrHeroToken(kAiNeutralGearFallback)) msg = "airow_gear_fallback_race_specific;";
    else if (ContainsRaceOrHeroToken(kNeutralPortraitAsset)) msg = "neutral_portrait_race_specific;";
    else if (lstrcmpA(kAiNeutralGearAsset, kNeutralPortraitAsset) == 0 ||
             lstrcmpA(kAiNeutralGearFallback, kNeutralPortraitAsset) == 0)
        msg = "airow_gear_asset_is_the_avatar;";
    else if (lstrcmpA(kAiNeutralGearAsset, "img://DATA:UI\\Textures\\generic\\icon_quick_tips\\drop_wargear") == 0 ||
             lstrcmpA(kAiNeutralGearFallback, "img://DATA:UI\\Textures\\generic\\icon_quick_tips\\drop_wargear") == 0)
        msg = "airow_gear_asset_is_the_rejected_cannon;";
    else if (lstrcmpA(kGearSrcOverlay, "overlay_present") != 0 ||
             lstrcmpA(kGearSrcFallback, "overlay_absent") != 0 ||
             lstrcmpA(kGearSrcNone, "none") != 0)
        msg = "airow_gear_src_labels_wrong;";
    else if (kFormatTextCallVa != 0x0048FBABu) msg = "level_format_call_wrong;";
    else if (kFormatTextCallBytes[0] != 0xFF || kFormatTextCallBytes[1] != 0x15 ||
             kFormatTextCallBytes[2] != 0x24 || kFormatTextCallBytes[3] != 0x75 ||
             kFormatTextCallBytes[4] != 0xF8 || kFormatTextCallBytes[5] != 0x00)
        msg = "level_format_call_bytes_wrong;";
    else if (kFormatTextSlotVa != 0x00F87524u) msg = "level_format_slot_wrong;";
    else if (kLevelFormatLocId != 9122797) msg = "level_format_locid_wrong;";
    else if (kLevelFormatCap != 0x100u) msg = "level_format_cap_wrong;";
    else if (kLevelFormatCap < kMaxLevelTextUnits) msg = "level_format_cap_below_the_bound;";
    else if (kHostHeroNone != -1) msg = "hosthero_default_not_none;";
    else if (lstrcmpA(kHostHeroNoneToken, "none") != 0) msg = "hosthero_none_token_wrong;";
    else if (lstrcmpA(kHostArtKindChosen, "host_chosen") != 0) msg = "host_art_kind_wrong;";
    else if (kHostHeroCount < 2u) msg = "hosthero_table_too_small;";
    else if (lstrcmpA(kHostHeroTable[0].key, "farseer") != 0 ||
             lstrcmpA(kHostHeroTable[1].key, "sorceror") != 0) msg = "hosthero_tokens_wrong;";
    else if (kHostHeroTable[0].portrait != kHostHeroPortrait0 ||
             kHostHeroTable[1].portrait != kHostHeroPortrait1) msg = "hosthero_paths_wrong;";
    else if (HostHeroTableWhy()) msg = HostHeroTableWhy();
    else if (kMaxRows != 3u) msg = "max_rows_wrong;";
    else if (kExeSha256[0] != '4' || kExeSha256[63] != 'E') msg = "exe_sha_pin_wrong;";
    else if (kStubLength != 27u) msg = "stub_length_wrong;";
    // the switch: OFF by default, the documented file, its own section and key
    else if (kEnableDefault != 0u) msg = "enable_default_not_off;";
    if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];

    // --- the guard names are the ones the log prints ---------------------------
    if (!detail[0]) {
        if (lstrcmpA(GuardName(kGuardImageSha256), "image_sha256") != 0) msg = "guard_name_image;";
        else if (lstrcmpA(GuardName(kGuardSiteSignature), "site_signature") != 0) msg = "guard_name_site;";
        else if (lstrcmpA(GuardName(kGuardVectorCount), "vector_count") != 0) msg = "guard_name_vector;";
        else if (lstrcmpA(GuardName(kGuardRosterCounts), "roster_counts") != 0) msg = "guard_name_roster;";
        else if (lstrcmpA(GuardName(kGuardScenarioRows), "scenario_rows") != 0) msg = "guard_name_scenario;";
        else if (lstrcmpA(GuardName(kGuardParticipantInvariant), "participant_invariant") != 0)
            msg = "guard_name_invariant;";
        else if (lstrcmpA(GuardName(kGuardOneWritePerUpdate), "one_write_per_update") != 0)
            msg = "guard_name_one_write;";
        else if (lstrcmpA(GuardName(kGuardRangeChecked), "range_checked") != 0) msg = "guard_name_range;";
        else if (lstrcmpA(GuardName(kGuardRowBound), "row_bound") != 0) msg = "guard_name_row_bound;";
        else if (lstrcmpA(GuardName(kGuardNoPartialWrite), "no_partial_write") != 0)
            msg = "guard_name_no_partial;";
        else if (lstrcmpA(GuardName(kGuardFrameUnreadable), "frame_unreadable") != 0)
            msg = "guard_name_frame;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    // --- the emitted stub: the whole 27-byte skeleton, at the contract's offsets
    if (!detail[0]) {
        unsigned char code[128];
        unsigned codeVa = (unsigned)(ULONG_PTR)code;
        unsigned len = BuildStub(code, codeVa);
        if (len != kStubLength) msg = "stub_length_wrong;";
        else if (code[0] != 0x9C || code[1] != 0x60 || code[2] != 0x55) msg = "stub_prologue_wrong;";
        else if (code[3] != 0xB8 || code[8] != 0xFF || code[9] != 0xD0) msg = "stub_call_wrong;";
        else if (code[10] != 0x83 || code[11] != 0xC4 || code[12] != 0x04) msg = "stub_cleanup_wrong;";
        else if (code[13] != 0x61 || code[14] != 0x9D) msg = "stub_restore_wrong;";
        else if (code[15] != kSiteBytes[0] || code[16] != kSiteBytes[1] || code[17] != kSiteBytes[2])
            msg = "stub_replay_wrong;";
        else if (code[22] != 0xE9) msg = "stub_jmp_wrong;";
        else if (!StubFieldsConsistent(code, codeVa, len)) msg = "stub_fields_wrong;";
        else if (StubFieldsConsistent(code, codeVa + 0x10000u, len)) msg = "stub_fields_not_checked;";
        else if (StubFieldsConsistent(code, codeVa, len - 1u)) msg = "stub_fields_len_not_checked;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    // Model ESP from the emitted instructions and verify each native operand slot.
    if (!detail[0]) {
        char sd[96];
        for (unsigned i = 0; i < sizeof(sd); ++i) sd[i] = '\0';
        const int rc = StubReadSelfTest(sd, sizeof(sd));
        if (!rc) for (unsigned i = 0; sd[i] && n + 1u < cap; ++i) detail[n++] = sd[i];
    }

    // --- the never-touch regions are never this module's window ---------------
    if (!detail[0]) {
        for (unsigned i = 0; i < kNeverWriteCount; ++i) {
            const unsigned a = kNeverWrite[i].va, b = a + kNeverWrite[i].len;
            const struct { unsigned lo, hi; } mine[] = {
                { kGameStateTailVa, kGameStateTailVa + kGameStateTailSteal },
                { kSiteVa, kSiteVa + kSiteSteal },
                { kResumeVa, kResumeVa + (unsigned)sizeof(kResumeBytes) },
                { kWrapZeroVa, kWrapZeroVa + (unsigned)sizeof(kWrapZeroBytes) },
                { kWrapLeaDispatcherVa, kWrapLeaDispatcherVa + 3u },
                { kWrapLeaDtorVa, kWrapLeaDtorVa + 3u },
                { kWrapDispatcherCallVa, kWrapDispatcherCallVa + 5u },
                { kWrapDtorCallVa, kWrapDtorCallVa + 5u },
                { kAppendDataRowVa, kAppendDataRowVa + 5u },
                { kAppendPadRowVa, kAppendPadRowVa + 5u },
                { kWideAssignVa, kWideAssignVa + 6u },
                { kNarrowAssignVa, kNarrowAssignVa + 6u },
            };
            for (unsigned m = 0; m < sizeof(mine) / sizeof(mine[0]); ++m) {
                if (mine[m].lo < b && a < mine[m].hi) { msg = "window_inside_a_never_touch_region;"; break; }
            }
            if (msg) break;
        }
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    // --- the game-state-owned windows: the TWO accepted states, on a synthetic page ------
    // The classifier is driven on memory this process OWNS (an RWX page and an RW one), so both
    // accepted directions and every refusal are EXECUTED here rather than asserted: the engine's
    // own five bytes are the ORIGINAL state and pass with no target; a 5-byte `E9 rel32` into a
    // readable, executable page is the DETACHED state and passes WITH ITS TARGET; and a
    // committed-but-non-executable target, a short jump, any other five-byte patch and an
    // unmapped target are all FOREIGN and refuse, with no target reported. It runs for EVERY entry
    // of kGameStateWindows, so the table cannot grow a window whose bytes were never driven here -
    // and the byte dump each entry would print is MEASURED against the width rule below.
    if (!detail[0]) {
        unsigned char* rwx = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                          PAGE_EXECUTE_READWRITE);
        unsigned char* rw = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                         PAGE_READWRITE);
        if (!rwx || !rw) msg = "game_state_window_probe_allocation_failed;";
        else {
            const unsigned rwxVa = (unsigned)(ULONG_PTR)rwx;
            const unsigned rwVa = (unsigned)(ULONG_PTR)rw;
            for (unsigned w = 0; w < kGameStateWindowCount && !msg; ++w) {
                const unsigned char* orig = kGameStateWindows[w].original;
                unsigned tgt = 0;
                for (unsigned i = 0; i < kGameStateWindowSteal; ++i) rwx[i] = orig[i];
                // The dump the install log prints must carry ALL FIVE bytes, and the buffer is
                // declared with the ONE capacity expression: `3 * len + 1` was one byte short of
                // the old `n + 4 < cap` bound, which is how the case's abort line came to print
                // only four of the five bytes it had just read.
                char hex[VP_HEX_CAP(kGameStateWindowSteal)];
                HexLine(rwxVa, kGameStateWindowSteal, hex, sizeof(hex));
                if (lstrlenA(hex) != 14) msg = "game_state_window_hex_truncated;";
                else if (ClassifyGameStateWindow(rwxVa, orig, kGameStateWindowSteal, &tgt)
                    != kGameStateWindowOriginal) msg = "game_state_window_original_refused;";
                else if (tgt != 0u) msg = "game_state_window_original_named_a_target;";
                else {
                    rwx[0] = 0xE9;
                    *(unsigned*)(rwx + 1u) = (unsigned)(rwxVa + 0x800u) - (rwxVa + 5u);
                    if (ClassifyGameStateWindow(rwxVa, orig, kGameStateWindowSteal, &tgt)
                        != kGameStateWindowDetached) msg = "game_state_window_jump_refused;";
                    else if (tgt != rwxVa + 0x800u) msg = "game_state_window_target_wrong;";
                    else if (!GameStateStubTargetOk(tgt)) msg = "game_state_window_target_page_wrong;";
                    else {
                        *(unsigned*)(rwx + 1u) = rwVa - (rwxVa + 5u);    // a committed DATA page
                        if (ClassifyGameStateWindow(rwxVa, orig, kGameStateWindowSteal, &tgt)
                            != kGameStateWindowForeign) msg = "game_state_window_data_page_accepted;";
                        else if (tgt != 0u) msg = "game_state_window_target_from_a_refusal;";
                        else {
                            for (unsigned i = 0; i < kGameStateWindowSteal; ++i) rwx[i] = 0x00;
                            rwx[0] = 0xEB;                                // a SHORT jump
                            rwx[1] = 0x10;
                            if (ClassifyGameStateWindow(rwxVa, orig, kGameStateWindowSteal, &tgt)
                                != kGameStateWindowForeign) msg = "game_state_window_short_jump_accepted;";
                            else {
                                for (unsigned i = 0; i < kGameStateWindowSteal; ++i) rwx[i] = 0x90;
                                if (ClassifyGameStateWindow(rwxVa, orig, kGameStateWindowSteal, &tgt)
                                    != kGameStateWindowForeign)
                                    msg = "game_state_window_foreign_patch_accepted;";
                                else {
                                    rwx[0] = 0xE9;                        // an UNMAPPED target
                                    *(unsigned*)(rwx + 1u) = 0u - (rwxVa + 5u);
                                    if (ClassifyGameStateWindow(rwxVa, orig, kGameStateWindowSteal,
                                                               &tgt) != kGameStateWindowForeign)
                                        msg = "game_state_window_unmapped_target_accepted;";
                                }
                            }
                        }
                    }
                }
            }
            VirtualFree(rw, 0, MEM_RELEASE);
            VirtualFree(rwx, 0, MEM_RELEASE);
        }
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    // A hex dump buffer of VP_HEX_CAP(len) must hold all len bytes, including
    // separators: its text length is 3 * len - 1.
    if (!detail[0]) {
        unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                           PAGE_EXECUTE_READWRITE);
        if (!page) msg = "hex_dump_probe_allocation_failed;";
        else {
            const unsigned pageVa = (unsigned)(ULONG_PTR)page;
            for (unsigned i = 0; i < 0x1000u; ++i) page[i] = (unsigned char)(0x10u * i + 1u);
            for (unsigned i = 0; i < kGameStateWindowSteal; ++i) page[i] = kRendererEntryBytes[i];
            const unsigned lens[] = { 3u, 5u, 6u, kGameStateWindowMaxLen, 16u, 32u };
            for (unsigned k = 0; k < sizeof(lens) / sizeof(lens[0]) && !msg; ++k) {
                const unsigned len = lens[k];
                if (len > 32u) { msg = "hex_dump_probe_len_out_of_range;"; break; }
                char line[VP_HEX_CAP(32u)];
                char held[VP_HEX_CAP(32u)];
                HexLine(pageVa, len, line, VP_HEX_CAP(len));
                BytesHex(page, len, held, VP_HEX_CAP(len));
                if ((unsigned)lstrlenA(line) != 3u * len - 1u) msg = "hex_dump_line_truncated;";
                else if ((unsigned)lstrlenA(held) != 3u * len - 1u) msg = "hex_dump_bytes_truncated;";
            }
            // ... and the concrete literal, byte for byte: the renderer entry's own five bytes
            char entryHex[VP_HEX_CAP(kGameStateWindowMaxLen)];
            HexLine(pageVa, kGameStateWindowSteal, entryHex, sizeof(entryHex));
            if (!msg && lstrcmpA(entryHex, "B8 79 7D F0 00") != 0)
                msg = "hex_dump_entry_literal_wrong;";
            // ... and, in the OTHER direction, the capacity must be ENFORCED: two bytes short of
            // `VP_HEX_CAP(len)` the fifth byte cannot be printed (the buffer must come back
            // NUL-terminated at the width it could hold), and not one byte past the capacity may
            // be written - the sentinel beyond it proves that.
            char tight[VP_HEX_CAP(kGameStateWindowMaxLen) + 4u];
            for (unsigned i = 0; i < sizeof(tight); ++i) tight[i] = (char)0x7F;
            HexLine(pageVa, kGameStateWindowSteal, tight, VP_HEX_CAP(kGameStateWindowMaxLen) - 2u);
            bool inside = true;
            for (unsigned i = VP_HEX_CAP(kGameStateWindowMaxLen) - 2u; i < sizeof(tight); ++i)
                if (tight[i] != (char)0x7F) inside = false;
            if (!msg && (unsigned)lstrlenA(tight) != 3u * kGameStateWindowSteal - 3u)
                msg = "hex_dump_short_buffer_width_wrong;";
            else if (!msg && !inside) msg = "hex_dump_wrote_past_its_capacity;";
            VirtualFree(page, 0, MEM_RELEASE);
        }
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    // --- the allocation may land on the far side of the 32-bit wrap -----------
    if (!detail[0]) {
        unsigned char wrapped[128];
        const unsigned kFarVa = 0xFFF00000u;
        unsigned wlen = BuildStub(wrapped, kFarVa);
        if (!StubFieldsConsistent(wrapped, kFarVa, wlen)) msg = "wrapped_stub_rejected;";
        else if (StubFieldsConsistent(wrapped, 0x00400000u, wlen)) msg = "wrapped_stub_misverified;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    // Exercise log path acceptance and refusal, including a module directory
    // inside a Steam path.
    {
        const char* const ownDir  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules";
        const char* const inside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules\\lobby_party_logs\\lobby_party-1.log";
        const char* const upper   = "C:\\PROGRAM FILES (X86)\\STEAM\\STEAMAPPS\\COMMON\\GAME\\MODULES\\LOBBY_PARTY_LOGS\\LOBBY_PARTY-1.LOG";
        const char* const beside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\other\\lobby_party-1.log";
        const char* const sibling = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modulesX\\lobby_party-1.log";
        if (msg == 0) {
            if (!UnderSelfDir(ownDir, ownDir))       msg = "own_dir_not_inside_itself;";
            else if (!UnderSelfDir(inside, ownDir))  msg = "own_dir_steam_not_allowed;";
            else if (!UnderSelfDir(upper, ownDir))   msg = "own_dir_prefix_case_sensitive;";
            else if (UnderSelfDir(beside, ownDir))   msg = "steam_path_outside_allowed;";
            else if (UnderSelfDir(sibling, ownDir))  msg = "prefix_not_whole_component;";
        }
        if (msg) for (unsigned i = 0; msg[i] && n + 1u < cap; ++i) detail[n++] = msg[i];
    }

    const int passed = (n == 0);
    if (passed) {
        const char* m = "selftest_ok";
        for (unsigned i = 0; m[i] && n + 1u < cap; ++i) detail[n++] = m[i];
    }
    detail[n] = '\0';
    return passed;
}

// ===========================================================================
// 17. THE FILL SELF-TEST: the real fill on a synthetic descriptor, and every
//     guard by name - each refusal writing NOTHING
// ===========================================================================
// This is the check the whole module rests on. It drives the REAL `VpFillRun` (the
// same function the emitted stub's handler calls) against a synthetic engine built to
// the analysed layout: a descriptor of 0xB8 rows, a GameInfo slot table of eight rows
// with their own string objects, the participant-invariant vectors, and the two source
// lists. The engine's two writers are replaced by writers this module emits itself -
// with the engine's OWN conventions and `ret 4` - so the call convention is executed on
// this CPU instead of being asserted.
//
// Every refusal is checked in BOTH directions: the guard's own name comes back, AND the
// whole synthetic engine is compared byte for byte with its pristine image while the
// writer call counters stay at zero. "Nothing was written" is therefore measured, not
// promised.
unsigned g_synthPageVa = 0;
unsigned char* g_synthPage = 0;
// The happy path's readback, kept for the failure log (a failing check must say WHAT it
// read, not only that it failed).
char     dbgNames[3][64] = { { 0 }, { 0 }, { 0 } };
unsigned dbgBegin[3] = { 0, 0, 0 };
unsigned dbgWant[3] = { 0, 0, 0 };
unsigned dbgDest = 0, dbgRowVa = 0, dbgSrcVa = 0, dbgPlanRow = 0, dbgHits = 0;
unsigned dbgImg[3] = { 0, 0, 0 };
unsigned dbgPortrait = 0, dbgDiffNow = 0;
unsigned dbgPlanRow2[3] = { 0, 0, 0 }, dbgFlags2[3] = { 0, 0, 0 };
unsigned dbgLastNarrow = 0, dbgLastWide = 0;
unsigned dbgThunk[6] = { 0, 0, 0, 0, 0, 0 };
unsigned dbgIdent[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };   // case 23's own readback, for the failure log

// --- case 23's own byte comparisons ------------------------------------------------------
// Every identity field of the host's row is compared against TWO byte images: the SENTINEL
// bytes the synthetic environment gave it (the "left exactly as it was" direction) and the
// captured DATA-row value's bytes (the "re-applied" direction). Anything else fails, so a
// write of a wrong value cannot pass either check. The eleven fields are the five string
// objects (the level text, the gem, the badge and the seven cells = nine, of which the
// gem/badge and the cells share one narrow shape) plus the two ints; a helper captures one
// field's WHOLE object (twelve bytes) or its four, which is what makes "+0x0C is never
// written" and "the ints went to the right row" measurable byte for byte.
struct RowFieldImage {
    unsigned char words[kStrWordsSize];
    unsigned char dword[4];
};
void SnapshotStrWords(unsigned fieldVa, RowFieldImage* out) {
    for (unsigned i = 0; i < kStrWordsSize; ++i)
        out->words[i] = *(const unsigned char*)(ULONG_PTR)(fieldVa + i);
    for (unsigned i = 0; i < 4u; ++i)
        out->dword[i] = *(const unsigned char*)(ULONG_PTR)(fieldVa + i);
}
bool RowHasImage(unsigned fieldVa, const RowFieldImage& want) {
    for (unsigned i = 0; i < kStrWordsSize; ++i)
        if (*(const unsigned char*)(ULONG_PTR)(fieldVa + i) != want.words[i]) return false;
    return true;
}
// A bounded substring test for the self-test's own evidence assertions (the FILL line's row map):
// the module has no such helper on the production path and must not grow one.
bool ContainsAscii(const char* hay, const char* needle) {
    if (hay == 0 || needle == 0 || needle[0] == '\0') return false;
    for (unsigned i = 0; hay[i]; ++i) {
        unsigned k = 0;
        while (needle[k] && hay[i + k] == needle[k]) ++k;
        if (needle[k] == '\0') return true;
    }
    return false;
}
bool RowHasDword(unsigned fieldVa, const RowFieldImage& want) {
    for (unsigned i = 0; i < 4u; ++i)
        if (*(const unsigned char*)(ULONG_PTR)(fieldVa + i) != want.dword[i]) return false;
    return true;
}

bool BuildSynthWriters() {
    // The targets are set on EVERY call, not only when the page is first allocated: each
    // self-test restores the seams it changed on the way out, so a second call with the
    // page already present would otherwise leave `g_wideTarget` pointing at the engine's
    // real writer - which in a host process is not mapped.
    if (!g_synthPage) {
        g_synthPage = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                   PAGE_EXECUTE_READWRITE);
        if (!g_synthPage) return false;
        g_synthPageVa = (unsigned)(ULONG_PTR)g_synthPage;
    }
    const unsigned w = BuildSynthWideWriter(g_synthPage, g_synthPageVa);
    const unsigned nr = BuildSynthNarrowWriter(g_synthPage + 0x100u, g_synthPageVa + 0x100u);
    if (w != 41u || nr != 36u) return false;
    if (!SynthWriterBytesOk(g_synthPage, false)) return false;
    if (!SynthWriterBytesOk(g_synthPage + 0x100u, true)) return false;
    // the rel32 fields must land on the two C recorders. The wide writer's call is at
    // offset 30 (its field 31..34, the instruction ending at 35); the narrow writer's is
    // at offset 25 (its field 26..29, ending at 30).
    unsigned rel = 0;
    for (unsigned k = 0; k < 4u; ++k) rel |= (unsigned)g_synthPage[31u + k] << (8 * k);
    if ((unsigned)(g_synthPageVa + 35u + rel) != (unsigned)(ULONG_PTR)&SynthWideRecord) return false;
    rel = 0;
    for (unsigned k = 0; k < 4u; ++k) rel |= (unsigned)g_synthPage[0x100u + 26u + k] << (8 * k);
    if ((unsigned)(g_synthPageVa + 0x100u + 30u + rel) != (unsigned)(ULONG_PTR)&SynthNarrowRecord)
        return false;
    FlushInstructionCache(GetCurrentProcess(), g_synthPage, 0x1000);
    g_wideTarget = g_synthPageVa;
    g_narrowTarget = g_synthPageVa + 0x100u;
    return true;
}

// The seams the fill reads, in their synthetic state.
void SynthSeamsOn() {
    g_rootReader = &FakeRoot;
    g_gmReader = &FakeGm;
    g_siteResumeCheck = &FakeSiteResumeOk;
    // ... and the two formatter seams: the synthetic producer above, and the structural check
    // that is `true` here because in this host the engine's own call site is not mapped (the
    // self-test drives the REFUSAL direction by flipping this one).
    g_formatText = &SynthFormatText;
    g_formatTextIntact = &FakeFormatIntactOk;
    g_shaChecked = true;
    g_shaOk = true;
    g_siteVerified = true;
}

// ---------------------------------------------------------------------------
// The fixture redirects the session global to a local block; the guard reads
// the count at manager + 0x1908 + 0x1E0 through its normal code path.
unsigned char g_synthNet[0x2000];
unsigned g_synthNetGlobal = 0u;
unsigned g_synthSavedSessionVa = kSessionGlobalVa;

// `count < 0` = an unreadable session (a null manager pointer); otherwise the count word is set
// exactly where the engine keeps it.
void SetSessionForTest(int count) {
    memset(g_synthNet, 0, sizeof(g_synthNet));
    g_sessionGlobalVa = (unsigned)(ULONG_PTR)&g_synthNetGlobal;
    if (count < 0) {
        g_synthNetGlobal = 0u;
    } else {
        g_synthNetGlobal = (unsigned)(ULONG_PTR)g_synthNet;
        const unsigned mi = (unsigned)(ULONG_PTR)g_synthNet + kSessionMatchInternalOff;
        *(unsigned*)(ULONG_PTR)(mi + kSessionTableBaseOffset) = 0x00C0FFEEu;
        *(unsigned*)(ULONG_PTR)(mi + kSessionTableCountOffset) = (unsigned)count;
    }
}
void RestoreSessionSeam() { g_sessionGlobalVa = g_synthSavedSessionVa; }

// One whole update through the real fill.
int SynthRun(VpPlan* plan, VpReport* rep) {
    return VpFillRun((const unsigned long*)EnvFrame(), plan, rep);
}

int FillSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned fail = 0;
    // A progress line per case, so a fault in the middle of this test is located by the
    // log rather than guessed at (the module logs a lot on purpose; this is the one place
    // where "which case died" is the whole diagnosis).
    Log("FILLSELFTEST begin");

    // ---- the state this test owns, saved and restored -------------------------
    unsigned (*savedRoot)() = g_rootReader;
    unsigned (*savedGm)() = g_gmReader;
    const unsigned savedWide = g_wideTarget, savedNarrow = g_narrowTarget;
    const bool savedShaChecked = g_shaChecked, savedShaOk = g_shaOk;
    const bool savedSite = g_siteVerified, savedInFill = g_inFill;
    const bool savedHistSet = g_histBaselineSet;
    const unsigned savedHist = g_histBaseline;
    const bool savedPortraitValid = g_portraitValid;
    const unsigned savedPortraitChars = g_portraitChars;
    const char* savedPortraitSrc = g_portraitSrc;
    const unsigned savedKindBytes = g_kindBytes;
    char savedPortrait[kMaxPortraitChars + 1u];
    for (unsigned i = 0; i <= kMaxPortraitChars; ++i) savedPortrait[i] = g_portrait[i];
    const bool savedReenter = g_synthReenter;
    // ... and the IDENTITY capture's own module state (case 23 drives it, and a later case -
    // or a later test in the same process - must not inherit a capture it did not make).
    const bool savedIdentText = g_identTextValid, savedIdentInts = g_identIntsValid;
    const unsigned savedIdentLevelUnits = g_identLevelUnits, savedIdentSrcRow = g_identSrcRow;
    const unsigned savedIdentGem = g_identGemChars, savedIdentBadge = g_identBadgeChars;
    const unsigned savedIdentWord2C = g_identWord2C, savedIdentWordA0 = g_identWordA0;
    unsigned savedIdentCells[kWargearCells];
    for (unsigned k = 0; k < kWargearCells; ++k) savedIdentCells[k] = g_identCellChars[k];
    const bool savedAdaptedHostPlace = g_adaptedHostPlace;
    const bool savedIdentKnown = g_identKnown;
    // ... and the `airow` PRESENTATION's own state (case 26 drives it in all its directions: a
    // later case, or a later test in the same process, must not inherit a key, a formatter seam or
    // a configured level it did not set).
    const unsigned savedAiRow = g_aiRow;
    const bool savedAiRowSet = g_aiRowSet;
    const char* savedAiRowSrc = g_aiRowSrc;
    // ... and the COMPOSED GEAR MEMBER's own resolution: every `airow` case below asserts the
    // SHIPPED art, so this test arms the probe with its fixture file PRESENT for its own duration -
    // case N then drives both directions explicitly (and re-arms it), and the restore at the end puts
    // the seam back exactly as it found it, removing the scratch file it created. A build whose seam
    // cannot be armed fails here by name rather than silently asserting the fallback art instead.
    const bool savedGearOn = g_gearProbeTestOn;
    char savedGearPath[MAX_PATH];
    for (unsigned i = 0; i < MAX_PATH; ++i) savedGearPath[i] = g_gearProbeTestPath[i];
    {
        bool gearArmed = false;
        if (BuildGearProbeFixturePath()) {
            g_gearProbeTestOn = true;
            gearArmed = WriteGearProbeFixture(GearProbePathForTest(),
                                      "DDS stub - the fill proves the member the PROBE resolves\n")
                        ? true : false;
        }
        if (!gearArmed) fail = 90;
    }
    // ... and the CONFIGURED-PORTRAIT key's own state (case 27 drives it in all six directions).
    const unsigned savedAiCustom = g_aiCustom;
    const bool savedAiCustomSet = g_aiCustomSet;
    const char* savedAiCustomSrc = g_aiCustomSrc;
    const unsigned savedAiLevelNoSource = g_aiLevelNoSource;
    AiCompanionState savedAiState[kCompanionRows];
    for (unsigned c = 0; c < kCompanionRows; ++c) savedAiState[c] = g_ai[c];
    FormatTextFn savedFormatText = g_formatText;
    bool (*savedFormatIntact)() = g_formatTextIntact;
    // ... and the `airow` TARGET RULE's own seam (case 26j drives its refusing direction; the
    // shipped predicate is the compiled default and must be back in place for every later case).
    bool (*savedAiRowTargetCheck)(const VpPlan&, const VpRowPlan&) = g_aiRowTargetCheck;
    // ... and the HOST-ART key (case 25 drives it in all four directions; a later case, or a later
    // test in the same process, must not inherit a configured art it did not set).
    const int savedHostHeroIndex = g_hostHero;
    // Set the fixture session to local before roster-guard cases, and restore the
    // session seam after exercising the nonlocal and unreadable cases.
    const unsigned savedSessionVa = g_sessionGlobalVa;

    if (!BuildSynthWriters()) {
        *detail = 1u;
        return 0;
    }
    SynthSeamsOn();
    SetSessionForTest(0);
    g_inFill = false;
    g_histBaselineSet = false;
    g_portraitValid = false; g_portraitChars = 0; g_portrait[0] = '\0'; g_portraitSrc = "none";
    g_synthReenter = false;

    VpPlan plan;
    VpReport rep;

    // ---- 0. THE THUNK CONVENTION, on this CPU ---------------------------------
    // Before any of the fill's own logic: both thunks are called directly, with the
    // writers this module emits itself, and the two things the engine's conventions
    // require are checked - ESI (wide) / ECX (narrow) hold the SOURCE, [esp+4] holds the
    // DESTINATION, and the call is stack-neutral. A wrong register or a wrong argument
    // order cannot survive this case.
    if (!fail) {
        const unsigned kind0[3] = { 0u, 0u, 0u };
        SynthBuild(kind0, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const unsigned wBefore = g_synthWideCalls, nBefore = g_synthNarrowCalls;
        const unsigned destW = EnvRow(0) + kRowNameOff;
        const unsigned destN = EnvRow(0) + kRowImageOff;
        const unsigned srcW = (unsigned)(ULONG_PTR)g_slotName[2];
        const unsigned srcN = (unsigned)(ULONG_PTR)g_dataImage;
        WideAssignCall(srcW, destW, g_wideTarget);
        NarrowAssignCall(srcN, destN, g_narrowTarget);
        dbgThunk[0] = destW; dbgThunk[1] = destN; dbgThunk[2] = srcW; dbgThunk[3] = srcN;
        dbgThunk[4] = g_synthLastWideDest; dbgThunk[5] = g_synthLastNarrowDest;
        if (g_synthWideCalls != wBefore + 1u) fail = 28;
        else if (g_synthNarrowCalls != nBefore + 1u) fail = 28;
        else if (g_synthLastWideDest != destW) fail = 28;
        else if (g_synthLastNarrowDest != destN) fail = 28;
        else if (RowNameBegin(EnvRow(0)) != srcW) fail = 28;
        else if (RowImageBegin(EnvRow(0)) != srcN) fail = 28;
    }
    Log("FILLCASE 0 thunks fail=%u want=(0x%08X,0x%08X,0x%08X,0x%08X) got=(0x%08X,0x%08X)",
        fail, dbgThunk[0], dbgThunk[1], dbgThunk[2], dbgThunk[3], dbgThunk[4], dbgThunk[5]);

    Log("FILLCASE 1");
    // The writer-call counters the cases below compare against are taken AFTER case 0, which
    // makes two writer calls of its own.
    const unsigned wideCalls0 = g_synthWideCalls, narrowCalls0 = g_synthNarrowCalls;
    // ---- 1. THE MAP'S OWN BOUND: three empty rows, a two-name table ------------
    // The engine's panel publishes at most three rows and at most two of them can be empty
    // (one is the selected member's data row), so three EMPTY rows would need three companion
    // names from a two-name table. The module refuses BY NAME and writes nothing, and the row
    // map still shows the pairing it needed - with the index that has no tracked name called
    // out rather than read past the table.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        Log("FILLCASE 1 step=fill");
        const int code = SynthRun(&plan, &rep);
        Log("FILLCASE 1 step=filled code=%d filled=%u", code, rep.filled);
        if (code != kGuardScenarioRows) fail = 2;
        else if (lstrcmpA(rep.why, "empty_rows_over_table") != 0) fail = 2;
        else if (rep.filled != 0u) fail = 2;
        else if (g_synthWideCalls != wideCalls0 || g_synthNarrowCalls != narrowCalls0) fail = 3;
        else if (DiffEnv().count != 0u) fail = 3;
        else if (lstrcmpA(rep.rowmap, "empty@0=AI Companion 1|empty@1=AI Companion 2|"
                                      "empty@2=<no tracked name>") != 0)
            fail = 3;
    }

    Log("FILLCASE 1c");
    // ---- 1c. THE MAPPING: one data row + two empty rows, the measured shape ----
    // This is the shape the armed case measured (`rows=3 data=1 empty=2`): row 0 is the
    // engine's own DATA row and is NEVER written, row 1 takes the FIRST tracked name and row 2
    // the SECOND. The names come from THIS MODULE'S tracked-table literals (proved by the
    // buffer's own address, not only by the text), and the row map says so.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        Log("FILLCASE 1c step=fill");
        const int code = SynthRun(&plan, &rep);
        Log("FILLCASE 1c step=run code=%d filled=%u map=[%s]", code, rep.filled, rep.rowmap);
        if (code != kVpOk) fail = 37;
        else if (rep.filled != 2u || rep.namesWritten != 2u) fail = 37;
        else if (rep.dataRows != 1u || rep.emptyRows != 2u) fail = 37;
        else if (rep.hostRow != 0) fail = 37;
        else if (lstrcmpA(rep.hostName, "HostPlayer") != 0) fail = 37;
        else if (lstrcmpA(rep.nameSource, kNameSourceTable) != 0) fail = 37;
        else if (g_synthWideCalls != wideCalls0 + 2u) fail = 37;
        else if (RowNameBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionName0) fail = 37;
        else if (RowNameBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionName1) fail = 37;
        else if (lstrcmpA(rep.rowmap,
                          "data@0=\"HostPlayer\"|empty@1=AI Companion 1|empty@2=AI Companion 2") != 0)
            fail = 37;
        else {
            Log("FILLCASE 1c step=readback");
            char t1[80], t2[80];
            RowNameAscii(EnvRow(1), t1, sizeof(t1));
            RowNameAscii(EnvRow(2), t2, sizeof(t2));
            lstrcpynA(dbgNames[0], rep.hostName, 64);
            lstrcpynA(dbgNames[1], t1, 64);
            lstrcpynA(dbgNames[2], t2, 64);
            dbgBegin[1] = RowNameBegin(EnvRow(1));
            dbgBegin[2] = RowNameBegin(EnvRow(2));
            dbgDest = g_synthLastWideDest;
            dbgPlanRow = plan.row[1].rowVa;
            dbgSrcVa = plan.row[1].nameSrcVa;
            dbgHits = (plan.row[0].fillName ? 1u : 0u) + (plan.row[1].fillName ? 2u : 0u) +
                      (plan.row[2].fillName ? 4u : 0u);
            if (lstrcmpA(t1, "AI Companion 1") != 0) fail = 4;
            else if (lstrcmpA(t2, "AI Companion 2") != 0) fail = 4;
            else if (dbgHits != 6u) fail = 4;              // rows 1 and 2, and NOT row 0
            else if (!AllChangesInsidePlannedSpans(false, false)) fail = 5;
        }
        Log("FILLCASE 1c step=done fail=%u", fail);
    }

    Log("FILLCASE 1d");
    // Map rows by kind and order even when the DATA row follows both empty rows.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 1u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_histBaselineSet = false;
        const int code = SynthRun(&plan, &rep);
        if (code != kVpOk) fail = 38;
        else if (rep.filled != 2u || rep.dataRows != 1u || rep.emptyRows != 2u) fail = 38;
        else if (rep.hostRow != 2) fail = 38;
        else if (RowNameBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)kCompanionName0) fail = 38;
        else if (RowNameBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionName1) fail = 38;
        else if (RowNameBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)g_dataName) fail = 38;
        else if (lstrcmpA(rep.rowmap,
                          "empty@0=AI Companion 1|empty@1=AI Companion 2|data@2=\"HostPlayer\"")
                 != 0) fail = 38;
    }

    Log("FILLCASE 2");
    // ---- 2. the engine's own data row is NEVER touched ------------------------
    // Row 0 is the data row (kind 0x31 == 0): its whole 0xB8 bytes must survive, and the
    // portrait it carries must be captured for the rows that ARE filled.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        unsigned char row0Before[kRowStride];
        for (unsigned i = 0; i < kRowStride; ++i) row0Before[i] = ((const unsigned char*)&g_env.rows[0])[i];
        const unsigned wideBefore = g_synthWideCalls, narrowBefore = g_synthNarrowCalls;
        const int code = SynthRun(&plan, &rep);
        dbgPlanRow2[0] = plan.row[0].rowVa; dbgPlanRow2[1] = plan.row[1].rowVa;
        dbgPlanRow2[2] = plan.row[2].rowVa;
        dbgFlags2[0] = (plan.row[0].fillName ? 1u : 0u) | (plan.row[0].fillImage ? 2u : 0u);
        dbgFlags2[1] = (plan.row[1].fillName ? 1u : 0u) | (plan.row[1].fillImage ? 2u : 0u);
        dbgFlags2[2] = (plan.row[2].fillName ? 1u : 0u) | (plan.row[2].fillImage ? 2u : 0u);
        dbgLastNarrow = g_synthLastNarrowDest;
        dbgLastWide = g_synthLastWideDest;
        if (code != kVpOk) fail = 6;
        else if (rep.filled != 2u || rep.namesWritten != 2u || rep.imagesWritten != 2u) fail = 6;
        else if (!g_portraitValid || g_portraitChars == 0u) fail = 6;
        else if (lstrcmpA(g_portrait, g_dataImage) != 0) fail = 7;
        else if (lstrcmpA(rep.imageSource, "per_row") != 0) fail = 7;
        // Preserve the host data row and portrait; each companion uses its own
        // tracked portrait rather than the host or the other companion.
        else if (lstrcmpA(rep.imageRow[0], "engine") != 0) fail = 7;
        else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = 7;
        else if (lstrcmpA(rep.imageRow[2], "table") != 0) fail = 7;
        else if (rep.imgWrites != 2u || rep.portraitCollisions != 0u) fail = 7;
        else if (g_synthWideCalls != wideBefore + 2u || g_synthNarrowCalls != narrowBefore + 2u) fail = 7;
        else {
            bool same = true;
            for (unsigned i = 0; i < kRowStride; ++i)
                if (((const unsigned char*)&g_env.rows[0])[i] != row0Before[i]) same = false;
            if (!same) fail = 8;
            else if (rep.hostRow != 0 || lstrcmpA(rep.hostName, "HostPlayer") != 0) fail = 8;
            else if (RowNameBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)g_dataName) fail = 8;
            // THE HOST'S ROW IS UNCHANGED, portrait included: it still points at the engine's own
            // data-row buffer, and it is NOT the buffer the companions took. BOTH companion rows
            // carry the ONE neutral member, so they share a buffer ON PURPOSE - what must NOT
            // happen is a companion row taking the host's own captured buffer.
            else if (RowImageBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)g_dataImage) fail = 9;
            else if (RowImageBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionPortrait0) fail = 9;
            else if (RowImageBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionPortrait1) fail = 9;
            else if (RowImageBegin(EnvRow(1)) != RowImageBegin(EnvRow(2))) fail = 9;
            else if (RowImageBegin(EnvRow(1)) == (unsigned)(ULONG_PTR)g_dataImage) fail = 9;
            else if (RowImageBegin(EnvRow(2)) == (unsigned)(ULONG_PTR)g_dataImage) fail = 9;
            else if (!AllChangesInsidePlannedSpans(false, false)) fail = 9;
            dbgImg[0] = RowImageBegin(EnvRow(0));
            dbgImg[1] = RowImageBegin(EnvRow(1));
            dbgImg[2] = RowImageBegin(EnvRow(2));
            dbgPortrait = (unsigned)(ULONG_PTR)g_portrait;
            dbgDiffNow = DiffEnv().count;
        }
    }

    Log("FILLCASE 3");
    // ---- 3. the capture survives: a later padding-only update reuses it -------
    // Same one-data-row shape, but the engine's own data row carries NO portrait this time
    // (the rows are all empty), so nothing is captured now - and the value captured in case 2
    // is what the two filled rows get. This is "the capture survives an update that cannot
    // refresh it", which is the state a real lobby is in for every update after the data row
    // stops carrying the hero path.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        const bool keptPortrait = g_portraitValid;
        const unsigned keptChars = g_portraitChars;
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        // take the portrait away from the data row: the capture from case 2 must carry it
        PutStrWords(EnvRow(0) + kRowImageOff, (unsigned)(ULONG_PTR)&g_emptyByte,
                    (unsigned)(ULONG_PTR)&g_emptyByte,
                    (unsigned)(ULONG_PTR)(&g_emptyByte + 1u));
        g_pristine = g_env;
        g_portraitValid = keptPortrait;      // the module's own state is not the environment's
        g_portraitChars = keptChars;
        const unsigned narrowBefore = g_synthNarrowCalls;
        const int code = SynthRun(&plan, &rep);
        if (code != kVpOk) fail = 10;
        else if (rep.filled != 2u || rep.imagesWritten != 2u) fail = 10;
        else if (lstrcmpA(rep.imageSource, "per_row") != 0) fail = 10;
        // The engine's captured path is NOT what the companion rows take any more, even while the
        // module still holds it: each row takes its own tracked art, and it is a different buffer
        // from the remembered engine value.
        else if (lstrcmpA(rep.imageRow[0], "engine") != 0) fail = 10;
        else if (g_synthNarrowCalls != narrowBefore + 2u) fail = 10;
        else if (lstrcmpA(g_portrait, g_dataImage) != 0) fail = 10;
        else if (RowImageBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionPortrait0) fail = 10;
        else if (RowImageBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionPortrait1) fail = 10;
        else if (RowImageBegin(EnvRow(1)) == (unsigned)(ULONG_PTR)g_portrait) fail = 10;
    }

    Log("FILLCASE 4");
    // ---- 4. image guard image_sha256 ---------------------------------------------------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_shaOk = false;
        const unsigned w = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        g_shaOk = true;
        if (code != kGuardImageSha256) fail = 11;
        else if (DiffEnv().count != 0u || g_synthWideCalls != w) fail = 11;
    }

    Log("FILLCASE 5");
    // ---- 5. patch guard site_signature -------------------------------------------------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_siteVerified = false;
        const unsigned w = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        g_siteVerified = true;
        if (code != kGuardSiteSignature) fail = 12;
        else if (DiffEnv().count != 0u || g_synthWideCalls != w) fail = 12;
    }

    Log("FILLCASE 6");
    // ---- 6. write latch one_write_per_update (the latch) -------------------------------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_inFill = true;
        const unsigned reBefore = g_reentrant;
        const int code = SynthRun(&plan, &rep);
        g_inFill = false;
        if (code != kGuardOneWritePerUpdate) fail = 13;
        else if (g_reentrant != reBefore + 1u) fail = 13;
        else if (DiffEnv().count != 0u) fail = 13;
    }

    Log("FILLCASE 7");
    // ---- 7. write latch one_write_per_update, through the REAL writer: a nested fill ----
    // The emitted writer re-enters VpFillRun in the middle of a commit. The nested call
    // must refuse by name and write nothing, and the outer commit must still finish. The
    // mapping fills TWO rows here (one data row + two empty), each through TWO writers (the
    // wide name and the narrow portrait), so four nested calls are the expected shape.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_synthReenter = true;
        g_synthReenterFrame = (const unsigned long*)EnvFrame();
        g_synthReenterGuard = -1;
        const unsigned reBefore = g_reentrant;
        const int code = SynthRun(&plan, &rep);
        g_synthReenter = false;
        g_synthReenterFrame = 0;
        if (code != kVpOk) fail = 14;
        else if (rep.filled != 2u) fail = 14;
        else if (g_synthReenterGuard != kGuardOneWritePerUpdate) fail = 14;
        else if (g_reentrant != reBefore + 4u) fail = 14;   // one refusal per nested call
    }

    Log("FILLCASE 8");
    // ---- 8. vector guard vector_count: not a whole number of rows, and zero rows --------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        PutU32(EnvDesc() + kDescEndOff, EnvRows() + 2u * kRowStride + 4u);
        const unsigned w = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        if (code != kGuardVectorCount) fail = 15;
        else if (DiffEnv().count != 0u || g_synthWideCalls != w) fail = 15;
        else {
            SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            PutU32(EnvDesc() + kDescEndOff, EnvRows());
            const int code2 = SynthRun(&plan, &rep);
            if (code2 != kGuardVectorCount) fail = 15;
            else if (DiffEnv().count != 0u) fail = 15;
        }
    }

    Log("FILLCASE 9");
    // ---- 9. row bound guard row_bound: a vector longer than the panel's three rows ---------
    // The descriptor claims five rows inside the synthetic region (which is three rows
    // wide), so the refusal is the ROW CEILING, not the range check.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        PutU32(EnvDesc() + kDescEndOff, EnvRows() + 5u * kRowStride);
        PutU32(EnvDesc() + kDescCapOff, EnvRows() + 8u * kRowStride);
        const int code = SynthRun(&plan, &rep);
        if (code != kGuardRowBound) fail = 16;
        else if (DiffEnv().count != 0u) fail = 16;
    }

    Log("FILLCASE 10");
    // ---- 10. range guard range_checked: an unmapped row region -------------------------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        void* probe = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        const unsigned probeVa = (unsigned)(ULONG_PTR)probe;
        if (probe) VirtualFree(probe, 0, MEM_RELEASE);
        if (!probe || PageCovers(probeVa, kRowStride)) {
            fail = 17;                                  // no provably unmapped probe available
        } else {
            PutU32(EnvDesc() + kDescBeginOff, probeVa);
            PutU32(EnvDesc() + kDescEndOff, probeVa + 3u * kRowStride);
            const int code = SynthRun(&plan, &rep);
            if (code != kGuardRangeChecked) fail = 17;
            else if (DiffEnv().count != 0u) fail = 17;
        }
    }

    Log("FILLCASE 11");
    // Plan row 1, then refuse an inconsistent row 2 string object. Row 1 must
    // remain byte-for-byte unchanged and the discarded-plan counter must move.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        PutStrWords(EnvRow(2) + kRowNameOff, (unsigned)(ULONG_PTR)g_wasName[2],
                    (unsigned)(ULONG_PTR)(g_wasName[2] + 14u),
                    (unsigned)(ULONG_PTR)(g_wasName[2] + 2u));      // cap < end: malformed
        g_pristine = g_env;                             // the mutated state is the reference
        const unsigned w = g_synthWideCalls, n = g_synthNarrowCalls;
        const unsigned g10Before = g_guardCounts[kGuardNoPartialWrite];
        const int code = SynthRun(&plan, &rep);
        if (code != kGuardRangeChecked) fail = 18;
        else if (lstrcmpA(rep.why, "row_name_malformed") != 0) fail = 18;
        else if (plan.row[1].fillName != true) fail = 18;      // the plan DID have a row ready
        else if (DiffEnv().count != 0u) fail = 18;
        else if (g_synthWideCalls != w || g_synthNarrowCalls != n) fail = 18;
        else if (g_guardCounts[kGuardNoPartialWrite] != g10Before + 1u) fail = 18;
    }

    Log("FILLCASE 11b");
    // An unknown row kind refuses before planning, so no plan is discarded.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        PutU8(EnvRow(1) + kRowByte31Off, 7u);
        g_pristine = g_env;
        const unsigned g10Before = g_guardCounts[kGuardNoPartialWrite];
        const int code = SynthRun(&plan, &rep);
        if (code != kGuardRangeChecked) fail = 36;
        else if (lstrcmpA(rep.why, "row_kind_unknown") != 0) fail = 36;
        else if (plan.row[0].fillName != false || plan.row[2].fillName != false) fail = 36;
        else if (DiffEnv().count != 0u) fail = 36;
        else if (g_guardCounts[kGuardNoPartialWrite] != g10Before) fail = 36;
    }

    Log("FILLCASE 12");
    // Refuse an unwritable descriptor span without a partial write.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!page) {
            fail = 19;
        } else {
            const unsigned pageVa = (unsigned)(ULONG_PTR)page;
            for (unsigned i = 0; i < 0x2000; ++i) page[i] = 0x5A;
            unsigned char snapshot[0x2000];
            for (unsigned i = 0; i < 0x2000; ++i) snapshot[i] = page[i];
            PutU32(EnvDesc() + kDescBeginOff, pageVa);
            PutU32(EnvDesc() + kDescEndOff, pageVa + 2u * kRowStride);
            DWORD oldProtect = 0;
            if (!VirtualProtect(page, 0x2000, PAGE_READONLY, &oldProtect)) {
                fail = 19;
            } else {
                const int code = SynthRun(&plan, &rep);
                if (code != kGuardRangeChecked) fail = 19;
                else {
                    for (unsigned i = 0; i < 0x2000; ++i)
                        if (page[i] != snapshot[i]) { fail = 19; break; }
                }
            }
            VirtualProtect(page, 0x2000, PAGE_READWRITE, &oldProtect);
    VirtualFree(page, 0, MEM_RELEASE);
        }
    }

    Log("FILLCASE 13");
    // ---- 13. roster guard refuses two or more DATA rows.
    if (!fail) {
        const unsigned twoData[3] = { 1u, 1u, 0u };
        SynthBuild(twoData, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
        const unsigned w0 = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        if (code != kGuardRosterCounts) fail = 20;
        else if (lstrcmpA(rep.why, "data_rows_over_one") != 0) fail = 20;
        else if (DiffEnv().count != 0u || g_synthWideCalls != w0) fail = 20;
        else {
            const unsigned threeData[3] = { 1u, 1u, 1u };
            SynthBuild(threeData, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
            const int code3 = SynthRun(&plan, &rep);
            if (code3 != kGuardRosterCounts) fail = 20;
            else if (rep.why[0] != 'd') fail = 20;            // data_rows_over_one
            else if (DiffEnv().count != 0u) fail = 20;
            else {
                // ... and the state the panel is actually fed with: ONE data row + two
                // padding rows is the fill's own happy path (case 2), so the guard must NOT
                // fire for it. This is the "nothing to fill" direction of the same rule.
                const unsigned oneData[3] = { 1u, 0u, 0u };
                SynthBuild(oneData, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
                const int code4 = SynthRun(&plan, &rep);
                if (code4 != kVpOk || rep.filled != 2u) fail = 20;
            }
        }
    }

    Log("FILLCASE 13b");
    // ---- 13b. roster guard's other half: a vector with no empty row at all -----------------
    if (!fail) {
        const unsigned allData[3] = { 1u, 1u, 1u };
        SynthBuild(allData, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
        const int code = SynthRun(&plan, &rep);
        if (code != kGuardRosterCounts) fail = 29;
        else if (DiffEnv().count != 0u) fail = 29;
    }

    Log("FILLCASE 14");
    // ---- 14. row mapping guard scenario_rows: THE ROW MAP and the participant CENSUS ----------
    // Three refusals, each by its own sub-branch, each writing nothing, and the ACCEPTANCE the
    // armed case measured. What is NOT here any more is any slot name, slot type or uid read:
    // the fill path takes its identity from the tracked table and its map from the vector, and
    // these cases prove that a slot table full of another party's data changes NOTHING about
    // the write (the vector is what decides), while a census that contradicts itself refuses.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        // (a) THE MAP's OWN BOUND: three empty rows and a two-name table -> refuse by name.
        // (This is the same shape case 1 drives; kept here beside its siblings so the whole
        // row mapping guard family is read in one place.)
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const int code0 = SynthRun(&plan, &rep);
        if (code0 != kGuardScenarioRows) fail = 21;
        else if (lstrcmpA(rep.why, "empty_rows_over_table") != 0) fail = 21;
        else if (plan.row[0].fillName != false) fail = 21;      // nothing was planned at all
        else if (rep.emptyRows != 3u) fail = 21;
        else if (DiffEnv().count != 0u) fail = 21;
        else {
            // (b) THE CENSUS: a table that exists with a count that is not the engine's eight.
            const unsigned kindOne[3] = { 1u, 0u, 0u };
            SynthBuild(kindOne, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            PutU32(EnvGi() + kGiSlotCount, 7u);
            const int code1 = SynthRun(&plan, &rep);
            if (code1 != kGuardScenarioRows) fail = 21;
            else if (lstrcmpA(rep.why, "slot_count") != 0) fail = 21;
            else if (rep.slotsSum != 0u) fail = 21;             // the count never became a census
            else if (DiffEnv().count != 0u) fail = 21;
            else {
                // (c) THE CENSUS: a table that claims eight rows but has no storage.
                SynthBuild(kindOne, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
                PutU32(EnvGi() + kGiSlotsPtr, 0u);
                const int code2 = SynthRun(&plan, &rep);
                if (code2 != kGuardScenarioRows) fail = 21;
                else if (lstrcmpA(rep.why, "slots_null") != 0) fail = 21;
                else if (DiffEnv().count != 0u) fail = 21;
                else {
                    // (d) THE ACCEPTANCE the armed case measured: the participant table is
                    // ABSENT during the lobby (count 0) while the published vector is the
                    // one-data-row-plus-two-empty shape. The fill must proceed, the census
                    // must read as absent, and both companion rows must take the tracked names.
                    SynthBuild(kindOne, 3u, 0u, kLayersEmpty, kTypesMeasuredLobby);
                    g_histBaselineSet = false;
                    const int code3 = SynthRun(&plan, &rep);
                    if (code3 != kVpOk || rep.filled != 2u) fail = 21;
                    else if (rep.slotsSum != 0u || rep.histSum != 0u) fail = 21;
                    else if (g_histBaselineSet) fail = 21;      // an absent table does not latch
                    else if (lstrcmpA(rep.rowmap,
                                      "data@0=\"HostPlayer\"|empty@1=AI Companion 1|"
                                      "empty@2=AI Companion 2") != 0) fail = 21;
                    else {
                        char t1[80], t2[80];
                        RowNameAscii(EnvRow(1), t1, sizeof(t1));
                        RowNameAscii(EnvRow(2), t2, sizeof(t2));
                        if (lstrcmpA(t1, "AI Companion 1") != 0) fail = 21;
                        else if (lstrcmpA(t2, "AI Companion 2") != 0) fail = 21;
                        else if (RowNameBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionName0)
                            fail = 21;
                        else if (RowNameBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionName1)
                            fail = 21;
                    }
                }
            }
        }
    }

    Log("FILLCASE 14b");
    // ---- 14b. Row identity comes from the published vector and companion table;
    //          a missing pre-match slot table is not an identity source.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        for (unsigned r = 1u; r < 3u; ++r) {
            PutU32(EnvSlots() + r * kSlotStride + kSlotType, kTypeHumanRemote);
            PutU32(EnvSlots() + r * kSlotStride + kSlotUidLo, 0x5100AA01u);
            PutU32(EnvSlots() + r * kSlotStride + kSlotUidHi, 0x5100AA02u);
        }
        const int codeA = SynthRun(&plan, &rep);
        char t1[80], t2[80], mapA[kRowMapMax];
        RowNameAscii(EnvRow(1), t1, sizeof(t1));
        RowNameAscii(EnvRow(2), t2, sizeof(t2));
        lstrcpynA(mapA, rep.rowmap, sizeof(mapA));
        if (codeA != kVpOk || rep.filled != 2u) fail = 30;
        else if (rep.slotsSum != kSlotCountMax) fail = 30;      // the census WAS read
        else if (lstrcmpA(t1, "AI Companion 1") != 0) fail = 30;
        else if (lstrcmpA(t2, "AI Companion 2") != 0) fail = 30;
        else if (RowNameBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionName0) fail = 30;
        else if (RowNameBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionName1) fail = 30;
        else {
            // Repeat the vector check with pre-match slot values.
            SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesMeasuredLobby);
            g_histBaselineSet = false;              // this table's own counted sum (1 human + 1 computer)
            SynthFillWide(g_slotName[1], 32u, "Easy Computer Player ?#2");
            PutStrWords(EnvSlots() + 1u * kSlotStride + kSlotWideName,
                        (unsigned)(ULONG_PTR)g_slotName[1],
                        (unsigned)(ULONG_PTR)(g_slotName[1] + WideLen(g_slotName[1])),
                        (unsigned)(ULONG_PTR)(g_slotName[1] + 32u));
            PutStrWords(EnvSlots() + 2u * kSlotStride + kSlotWideName,
                        (unsigned)(ULONG_PTR)g_slotName[2], (unsigned)(ULONG_PTR)g_slotName[2],
                        (unsigned)(ULONG_PTR)(g_slotName[2] + 32u));           // slot 2 EMPTY
            const int codeB = SynthRun(&plan, &rep);
            if (codeB != kVpOk) fail = 30;
            else if (rep.filled != 2u || rep.namesWritten != 2u) fail = 30;
            else if (rep.slotsSum != kSlotCountMax) fail = 30;
            else if (rep.histSum != 2u || g_histBaseline != 2u) fail = 30;
            else if (lstrcmpA(rep.nameSource, kNameSourceTable) != 0) fail = 30;
            // Different slot tables must produce the same row map and written names.
            else if (lstrcmpA(rep.rowmap, mapA) != 0) fail = 30;
            else {
                char u1[80], u2[80];
                RowNameAscii(EnvRow(1), u1, sizeof(u1));
                RowNameAscii(EnvRow(2), u2, sizeof(u2));
                if (lstrcmpA(u1, t1) != 0 || lstrcmpA(u2, t2) != 0) fail = 30;
                else if (RowNameBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionName0) fail = 30;
                else if (RowNameBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionName1) fail = 30;
            }
        }
    }

    Log("FILLCASE 15");
    // ---- 15. row mapping guard again: an unreadable GameInfo root ----------------------------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_rootReader = &FakeRootNone;
        const int code = SynthRun(&plan, &rep);
        g_rootReader = &FakeRoot;
        if (code != kGuardScenarioRows) fail = 22;
        else if (DiffEnv().count != 0u) fail = 22;
        // ... and the REAL reader in a non-game process must refuse too. The engine's
        // manager global is normally not mapped here, so the read fails and the guard
        // refuses; if some host allocation happens to live at that address, the value
        // there is certainly not a GameInfo, and the SAME guard must still refuse - either
        // way, nothing may be written.
        else {
            g_rootReader = &ReadRootGlobal;
            const int code2 = SynthRun(&plan, &rep);
            g_rootReader = &FakeRoot;
            if (code2 != kGuardScenarioRows) fail = 22;
            else if (DiffEnv().count != 0u) fail = 22;
        }
    }

    Log("FILLCASE 16");
    g_histBaselineSet = false;   // a new synthetic world: the latch is re-taken below
    // Participant layers must agree, retain eight-row capacity, and remain
    // unchanged. Counts need not be eight while the lobby table is being built.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        // Both counts zero and both capacities eight must pass.
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const int code0 = SynthRun(&plan, &rep);
        if (code0 != kVpOk || rep.filled != 2u) fail = 23;
        else if (rep.recCount != 0u || rep.elCount != 0u) fail = 23;
        else if (rep.recCap != kCapsWant || rep.elCap != kCapsWant) fail = 23;
        else {
            // (b) ... and the state after the table is built passes too.
            SynthBuild(kind, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
            const int codeB = SynthRun(&plan, &rep);
            if (codeB != kVpOk || rep.filled != 2u) fail = 23;
            else if (rep.recCount != kLayersBuilt || rep.elCount != kLayersBuilt) fail = 23;
            else {
                // (c) a count that DIVERGES between the layers refuses.
                SynthBuild(kind, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
                PutU32(EnvGm() + kElementsCountOff, kLayersBuilt - 1u);
                const int code = SynthRun(&plan, &rep);
                if (code != kGuardParticipantInvariant) fail = 23;
                else if (lstrcmpA(rep.why, "layers_disagree") != 0) fail = 23;
                else if (DiffEnv().count != 0u) fail = 23;
                else {
                    // (d) a capacity that is not the engine's eight refuses.
                    SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
                    PutU32(EnvGm() + kRecordsCapOff, 7u);
                    const int code2 = SynthRun(&plan, &rep);
                    if (code2 != kGuardParticipantInvariant) fail = 23;
                    else if (lstrcmpA(rep.why, "layer_capacity") != 0) fail = 23;
                    else if (DiffEnv().count != 0u) fail = 23;
                    else {
                        // (e) a count past its capacity refuses.
                        SynthBuild(kind, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
                        PutU32(EnvGm() + kRecordsCountOff, kCapsWant + 1u);
                        PutU32(EnvGm() + kElementsCountOff, kCapsWant + 1u);
                        const int code4b = SynthRun(&plan, &rep);
                        if (code4b != kGuardParticipantInvariant) fail = 23;
                        else if (lstrcmpA(rep.why, "count_over_capacity") != 0) fail = 23;
                        else if (DiffEnv().count != 0u) fail = 23;
                    }
                }
            }
        }
    }

    Log("FILLCASE 16b");
    // ---- 16b. participant guard's histogram half: the counted-type sum is latched ------------
    // The latch is taken on the first update that HAS a census (the lobby has none, so it is
    // not latched there - case 14d proves that), and any later change of the sum refuses.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
        g_histBaselineSet = false;
        const int code3 = SynthRun(&plan, &rep);
        if (code3 != kVpOk || !g_histBaselineSet || g_histBaseline != 8u) fail = 24;
        else {
            SynthBuild(kind, 3u, kSlotCountMax, kLayersBuilt, kTypesAllComputer);
            PutU32(EnvSlots() + 4u * kSlotStride + kSlotType, 7u);   // one FEWER counted row
            const int code4 = SynthRun(&plan, &rep);
            if (code4 != kGuardParticipantInvariant) fail = 24;
            else if (lstrcmpA(rep.why, "hist_changed") != 0) fail = 24;
            else if (DiffEnv().count != 0u) fail = 24;
            else {
                // ... and the MEASURED table's own sum (human + one computer = 2) is a
                // perfectly good baseline: the guard latches what it sees, it does not
                // demand a number.
                SynthBuild(kind, 3u, kSlotCountMax, kLayersBuilt, kTypesMeasuredLobby);
                g_histBaselineSet = false;
                const int code5 = SynthRun(&plan, &rep);
                if (code5 != kVpOk || g_histBaseline != 2u) fail = 24;
                else {
                    // ... and the ABSENT table does NOT take the latch: the lobby state must
                    // leave the module free to latch the real table at `Match Started`.
                    SynthBuild(kind, 3u, 0u, kLayersBuilt, kTypesAllComputer);
                    g_histBaselineSet = false;
                    const int code6 = SynthRun(&plan, &rep);
                    if (code6 != kVpOk || rep.slotsSum != 0u || g_histBaselineSet) fail = 24;
                }
            }
        }
    }

    Log("FILLCASE 17");
    // ---- 17. range guard range_checked: a frame that cannot be read --------------------
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        VpReport r2;
        const int code = VpFillRun(0, &plan, &r2);
        if (code != kGuardFrameUnreadable) fail = 25;
        else if (DiffEnv().count != 0u) fail = 25;
    }

    Log("FILLCASE 18");
    g_histBaselineSet = false;
    // ---- 18. the empty-row rule: a row with +0x31 == 0 is never a target -------
    // The data row sits in the MIDDLE here (row 1), so the rule is proved by position and
    // not by "the first row is special": rows 0 and 2 are filled - and, by ORDER, row 0 takes
    // the FIRST tracked name and row 2 the SECOND - while row 1 stays byte-identical.
    if (!fail) {
        const unsigned kind[3] = { 0u, 1u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        unsigned char row1Before[kRowStride];
        for (unsigned i = 0; i < kRowStride; ++i)
            row1Before[i] = ((const unsigned char*)&g_env.rows[1u * kRowStride])[i];
        const unsigned w = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        if (code != kVpOk) fail = 26;
        else if (rep.filled != 2u || rep.namesWritten != 2u) fail = 26;
        else if (rep.hostRow != 1) fail = 26;
        else if (g_synthWideCalls != w + 2u) fail = 26;
        else {
            char t0[80], t2[80];
            RowNameAscii(EnvRow(0), t0, sizeof(t0));
            RowNameAscii(EnvRow(2), t2, sizeof(t2));
            if (lstrcmpA(t0, "AI Companion 1") != 0) fail = 26;
            else if (lstrcmpA(t2, "AI Companion 2") != 0) fail = 26;
            else if (RowNameBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)kCompanionName0) fail = 26;
            else if (RowNameBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionName1) fail = 26;
            else if (lstrcmpA(rep.rowmap,
                              "empty@0=AI Companion 1|data@1=\"HostPlayer\"|"
                              "empty@2=AI Companion 2") != 0) fail = 26;
            else {
                bool same = true;
                for (unsigned i = 0; i < kRowStride; ++i)
                    if (((const unsigned char*)&g_env.rows[1u * kRowStride])[i] != row1Before[i])
                        same = false;
                if (!same) fail = 26;
                else if (RowNameBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)g_dataName) fail = 26;
            }
        }
    }

    Log("FILLCASE 19");
    g_histBaselineSet = false;
    // ---- 19. the decision the module does NOT make: +0x0C is never written ----
    // The synthetic row's LocString words are 0x222C8350/0x222CB444; nothing in the
    // module may touch them, and the row's +0x2C/+0x30/+0x31 must survive a fill.
    if (!fail) {
        const unsigned kind[3] = { 0u, 1u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const int code = SynthRun(&plan, &rep);
        if (code != kVpOk) fail = 27;
        else {
            for (unsigned r = 0; r < 3u; ++r) {
                const unsigned row = EnvRow(r);
                const bool data = (kind[r] == 1u);
                if (*(const unsigned*)(ULONG_PTR)(row + kRowLocOff) != 0x222C8350u) fail = 27;
                else if (*(const unsigned*)(ULONG_PTR)(row + kRowLocOff + 4u) != 0x222CB444u) fail = 27;
                else if (*(const unsigned*)(ULONG_PTR)(row + kRowWord2COff) != (data ? 1u : 0u)) fail = 27;
                else if (*(const unsigned char*)(ULONG_PTR)(row + kRowByte30Off) != (data ? 1u : 0u))
                    fail = 27;
                else if (*(const unsigned char*)(ULONG_PTR)(row + kRowByte31Off) != (data ? 0u : 1u))
                    fail = 27;
            }
        }
    }

    Log("FILLCASE 20");
    g_histBaselineSet = false;
    // ---- 20. THE SITE'S OWN DERIVATION: the descriptor is [frame-0x18], not [frame+0x0C] --
    // Check that a decoy descriptor at [frame+0x0C] is untouched, an unreadable
    // real descriptor is refused, and vector end beyond capacity is refused.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        // Populate a decoy descriptor at [frame+0x0C]; only the real descriptor may
        // be used for the fill.
        const unsigned w = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        char t1[80];
        RowNameAscii(EnvRow(1), t1, sizeof(t1));
        if (code != kVpOk || rep.filled != 2u) fail = 31;
        else if (g_synthWideCalls != w + 2u) fail = 31;
        else if (lstrcmpA(t1, "AI Companion 1") != 0) fail = 31;
        else if (plan.descriptorVa != EnvDesc()) fail = 31;      // ... the frame-0x18 vector
        else {
            // every decoy name buffer must still hold the decoy text through the engine's
            // own layout - nothing may have written a decoy row
            char d0[80];
            RowNameAscii(EnvDecoyRow(0), d0, sizeof(d0));
            if (lstrcmpA(d0, "DECOY-MUST-NOT-BE-READ") != 0) fail = 31;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvDecoyRow(0) + kRowByte31Off) != 1u)
                fail = 31;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvDecoyRow(0) + kRowByte30Off) != 0u)
                fail = 31;
        }
        // (b) an unreadable descriptor at frame-0x18 (a page that is provably unmapped)
        if (!fail) {
            void* probe = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            const unsigned probeVa = (unsigned)(ULONG_PTR)probe;
            if (probe) VirtualFree(probe, 0, MEM_RELEASE);
            if (!probe || PageCovers(probeVa, kDescWordsSize)) {
                fail = 32;
            } else {
                SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
                VpReport r2;
                // the FRAME is placed so that its own descriptor (frame - 0x18) lands in the
                // provably unmapped page: that is exactly what this module derives
                const int codeB = VpFillRun((const unsigned long*)(ULONG_PTR)(probeVa + kWrapDescDisp),
                                            &plan, &r2);
                if (codeB != kGuardRangeChecked) fail = 32;
                else if (lstrcmpA(r2.why, "descriptor_unreadable") != 0) fail = 32;
                else if (r2.descriptorVa != probeVa) fail = 32;   // the log names what it derived
                else if (DiffEnv().count != 0u) fail = 32;
            }
        }
        // (c) `end` past `cap`: not a well-formed vector -> refuse, by name
        if (!fail) {
            SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            PutU32(EnvDesc() + kDescCapOff, EnvRows() + 2u * kRowStride);   // cap < end
            const int codeC = SynthRun(&plan, &rep);
            if (codeC != kGuardRangeChecked) fail = 33;
            else if (lstrcmpA(rep.why, "descriptor_words") != 0) fail = 33;
            else if (DiffEnv().count != 0u) fail = 33;
        }
    }

    Log("FILLCASE 21");
    g_histBaselineSet = false;
    // ---- 21. kindbytes: disabled leaves bytes unchanged; enabled writes only
    //          the two planned bytes on eligible rows.
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };            // one data row + two empty rows
        g_kindBytes = 0u;
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const int code0 = SynthRun(&plan, &rep);
        if (code0 != kVpOk || rep.kindWritten != 0u) fail = 34;
        else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(1) + kRowByte30Off) != kEmptyRowByte30)
            fail = 34;
        else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(1) + kRowByte31Off) != kEmptyRowByte31)
            fail = 34;
        else {
            g_kindBytes = 1u;
            SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            // the data row's own pair, before the update, for the "not touched" direction
            const unsigned dataRow30 = *(const unsigned char*)(ULONG_PTR)(EnvRow(0) + kRowByte30Off);
            const unsigned dataRow31 = *(const unsigned char*)(ULONG_PTR)(EnvRow(0) + kRowByte31Off);
            const unsigned w1 = g_synthWideCalls;
            const int code1 = SynthRun(&plan, &rep);
            if (code1 != kVpOk || rep.filled != 2u || rep.kindWritten != 2u) fail = 34;
            else if (g_synthWideCalls != w1 + 2u) fail = 34;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(1) + kRowByte30Off) != kDataRowByte30)
                fail = 34;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(1) + kRowByte31Off) != kDataRowByte31)
                fail = 34;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(2) + kRowByte30Off) != kDataRowByte30)
                fail = 34;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(2) + kRowByte31Off) != kDataRowByte31)
                fail = 34;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(0) + kRowByte30Off) != dataRow30)
                fail = 34;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(0) + kRowByte31Off) != dataRow31)
                fail = 34;
            else if (*(const unsigned*)(ULONG_PTR)(EnvRow(1) + kRowLocOff) != 0x222C8350u)
                fail = 34;                                   // +0x0C is still never written
            else if (!AllChangesInsidePlannedSpans(true, false)) fail = 34;   // the two kind bytes
            g_kindBytes = 0u;
        }
    }

    Log("FILLCASE 21c");
    // ---- 21c. THE ADAPTER CASE: the engine publishes THREE placeholder rows ---------------
    // The shape the visible lobby is actually drawn from after
    // `OnVisibilityChanged -- visible: 0` (measured `data=0 empty=3`). With the tracked two-name
    // ceiling this update was REFUSED, and that refusal is exactly what made the earlier negative
    // meaningless - the module corrected only the publishes the hidden panel used. With the
    // adapter on it is filled, in the directive's own order: row 0 the HOST'S OWN name (read from
    // the engine's data row earlier in the case, never invented), row 1 `AI Companion 1`, row 2
    // `AI Companion 2`. `+0x0C` is still never written on any row.
    if (!fail) {
        // (a) the switch OFF: the baseline contract is unchanged - three placeholders refuse.
        // NOTE SynthBuild's own convention: kind == 0 is the engine's EMPTY/placeholder row and
        // kind == 1 its DATA row, so all-placeholder is {0,0,0}.
        const unsigned kindAll[3] = { 0u, 0u, 0u };   // three placeholder rows
        g_kindBytes = 0u;
        SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const int codeOff = SynthRun(&plan, &rep);
        if (codeOff != kGuardScenarioRows) fail = 39;
        else if (lstrcmpA(rep.why, "empty_rows_over_table") != 0) fail = 39;
        else if (DiffEnv().count != 0u) fail = 39;
        else {
            // (b) the switch ON: all three rows are filled, host first, and only the six planned
            // bytes change (two per row) on top of the three names.
            // THE IDENTITY RE-APPLY HAS ITS OWN CASE (23); this one is about the NAME and the
            // KIND pair, so the module's captured identity is cleared for it and its writer
            // counts keep their original meaning.
            const bool kindSavedKnown = g_identKnown;
            const bool kindSavedAdapted = g_adaptedHostPlace;
            g_identKnown = false;
            g_adaptedHostPlace = false;
            g_kindBytes = 1u;
            const unsigned w0 = g_synthWideCalls;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            const int codeOn = SynthRun(&plan, &rep);
            g_identKnown = kindSavedKnown;
            g_adaptedHostPlace = kindSavedAdapted;
            if (codeOn != kVpOk) fail = 39;
            else if (rep.filled != 3u || rep.kindWritten != 3u) fail = 39;
            // One wide write per filled row (the host's row included: its source is the engine's own
            // remembered name, so that write is an identity copy back into the same string object).
            else if (g_synthWideCalls != w0 + 3u) fail = 39;
            else if (lstrcmpA(rep.rowName[0], "HostPlayer") != 0) fail = 39;   // the host, row 0
            else if (lstrcmpA(rep.rowName[1], "AI Companion 1") != 0) fail = 39;
            else if (lstrcmpA(rep.rowName[2], "AI Companion 2") != 0) fail = 39;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(0) + kRowByte31Off) != kDataRowByte31)
                fail = 39;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(1) + kRowByte31Off) != kDataRowByte31)
                fail = 39;
            else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(2) + kRowByte31Off) != kDataRowByte31)
                fail = 39;
            else if (*(const unsigned*)(ULONG_PTR)(EnvRow(0) + kRowLocOff) != 0x222C8350u)
                fail = 39;                                   // +0x0C is still never written
            else if (!AllChangesInsidePlannedSpans(true, false)) fail = 39;
            g_kindBytes = 0u;
        }
    }

    Log("FILLCASE 22");
    // ---- 22. the switch touches ONLY what the plan holds: a DATA row in the MIDDLE ---------
    // With `kindbytes` ON, rows 0 and 2 are empty (fillable, and their pair is written) and
    // row 1 is the engine's own data row: its whole 0xB8 must survive, kind bytes included.
    if (!fail) {
        const unsigned kind[3] = { 0u, 1u, 0u };
        g_kindBytes = 1u;
        g_histBaselineSet = false;
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        unsigned char row1Before[kRowStride];
        for (unsigned i = 0; i < kRowStride; ++i)
            row1Before[i] = ((const unsigned char*)&g_env.rows[1u * kRowStride])[i];
        const unsigned w = g_synthWideCalls;
        const int code = SynthRun(&plan, &rep);
        g_kindBytes = 0u;
        if (code != kVpOk) fail = 35;
        else if (rep.filled != 2u || rep.kindWritten != 2u) fail = 35;
        else if (g_synthWideCalls != w + 2u) fail = 35;
        else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(0) + kRowByte31Off) != kDataRowByte31)
            fail = 35;
        else if (*(const unsigned char*)(ULONG_PTR)(EnvRow(2) + kRowByte31Off) != kDataRowByte31)
            fail = 35;
        else {
            bool same = true;
            for (unsigned i = 0; i < kRowStride; ++i)
                if (((const unsigned char*)&g_env.rows[1u * kRowStride])[i] != row1Before[i])
                    same = false;
            if (!same) fail = 35;
            else if (!AllChangesInsidePlannedSpans(true, false)) fail = 35;
        }
    }

    Log("FILLCASE 23");
    // ---- 23. THE HOST'S IDENTITY: captured off the engine's own DATA row and re-applied ----
    // THE SHAPES. Every synthetic layout used here publishes the host at row 0: the data-row
    // layouts put the engine's own DATA row at 0 (`{1,0,0}`), and the adapter layout is the
    // engine's all-placeholder publish (`{0,0,0}` - the measured `data=0 empty=3` after
    // `OnVisibilityChanged -- visible: 0`, which is the update the visible lobby is drawn
    // from). Row 0 therefore carries the environment's SENTINEL identity on every layout, and
    // that is what makes "the module left it alone" measurable; the DATA row carries the
    // measured identity (a wide `Level 20`, a gem, a badge, THREE non-empty wargear cells out
    // of seven, `+0x2C = 1`, `+0xA0 = 2`).
    //
    // WHAT IS PROVED, in the order the lobby lives it:
    //   B. the adapter's all-placeholder publish BEFORE any capture: the host's row is filled,
    //      and NOT ONE identity byte moves - the level text stays the sentinel, the gem and
    //      badge stay the sentinel, all seven cells stay the sentinel, both ints stay the
    //      sentinel, and the writer counters move by exactly the three names and three
    //      portraits. A module that "restores" a field it never captured cannot pass this.
    //   C. a publish carrying the engine's OWN DATA row: the whole identity is CAPTURED (the
    //      level text with its own length, the gem, the badge, the three non-empty cells with
    //      their own lengths, both ints) and NOT ONE byte of that data row changes - all
    //      0xB8 of it, identity fields included.
    //   D. the next all-placeholder publish, i.e. the visible lobby: the host's row takes every
    //      captured value back through the engine's own writers - one WIDE write (the level
    //      text), one NARROW write per published row plus the gem, the badge and the three
    //      captured cells, and the two 4-byte int stores - while the four cells that had no
    //      captured value are LEFT EXACTLY as they were (they are neither the sentinel nor the
    //      captured value: nothing touched them), rows 1-2 keep their own identity fields, and
    //      `+0x0C` is still never written on any row.
    if (!fail) {
        const unsigned row0 = EnvRow(0);
        const unsigned row2 = EnvRow(2);
        const unsigned kindAll[3] = { 0u, 0u, 0u };
        const unsigned kindData[3] = { 1u, 0u, 0u };
        RowFieldImage sentLevel, sentGem, sentBadge, sentCell[kWargearCells], sent2C, sentA0;
        RowFieldImage gotLevel, gotGem, gotBadge, gotCell[kWargearCells], got2C, gotA0;
        RowFieldImage cellBeforeD[kWargearCells];
        RowFieldImage otherLevel, otherGem, otherCell0;

        g_kindBytes = 1u;
        g_histBaselineSet = false;
        // THE MODULE'S OWN STATE IS CLEARED so the case really starts from "no identity has ever
        // been captured and the module has never filled the host's place": without that, an
        // earlier case in this same test would have left the knowledge behind and update B below
        // would no longer be the measured "first all-placeholder publish" state its assertions
        // are about.
        g_adaptedHostPlace = false;
        g_identKnown = false;
        g_identTextValid = false;
        g_identIntsValid = false;

        // --- B. the all-placeholder publish, with NO capture yet ---------------------------
        SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
        SnapshotStrWords(row0 + kRowLevelOff, &sentLevel);
        SnapshotStrWords(row0 + kRowGemOff, &sentGem);
        SnapshotStrWords(row0 + kRowBadgeOff, &sentBadge);
        SnapshotStrWords(row0 + kRowWord2COff, &sent2C);
        SnapshotStrWords(row0 + kRowWordA0Off, &sentA0);
        for (unsigned k = 0; k < kWargearCells; ++k)
            SnapshotStrWords(row0 + kRowWargearBase + k * kRowWargearStride, &sentCell[k]);
        const unsigned w0 = g_synthWideCalls, n0 = g_synthNarrowCalls;

        const int codeB = SynthRun(&plan, &rep);
        if (codeB != kVpOk) fail = 40;
        else if (rep.dataRows != 0u || rep.emptyRows != 3u) fail = 40;
        // NOTHING was captured, so the re-apply is planned for the host's place (and that place
        // is now marked as the MODULE's own adapted one) and yet not one byte of it is written
        // - which is the whole fail-closed claim.
        else if (plan.identValid != 0u || plan.identRow != 0u) fail = 40;
        else if (plan.identPlanned != 1u) fail = 40;
        else if (plan.row[0].adaption != true || plan.row[0].fillIdent != true) fail = 40;
        else if (plan.row[1].fillIdent != false || plan.row[2].fillIdent != false) fail = 40;
        else if (rep.identWrites != 0u || rep.identStores != 0u) fail = 40;
        else if (rep.identText != 0u || rep.identInts != 0u || rep.identWargearOn != 0u) fail = 40;
        else if (rep.identLevel[0] != '\0') fail = 40;
        else if (rep.filled != 3u || rep.namesWritten != 3u) fail = 40;
        else if (g_synthWideCalls != w0 + 3u || g_synthNarrowCalls != n0 + 3u) fail = 41;
        else if (!RowHasImage(row0 + kRowLevelOff, sentLevel)) fail = 42;
        else if (!RowHasImage(row0 + kRowGemOff, sentGem)) fail = 42;
        else if (!RowHasImage(row0 + kRowBadgeOff, sentBadge)) fail = 42;
        else if (!RowHasDword(row0 + kRowWord2COff, sent2C)) fail = 42;
        else if (!RowHasDword(row0 + kRowWordA0Off, sentA0)) fail = 42;
        else if (!RowHasImage(row0 + kRowWargearBase + 3u * kRowWargearStride, sentCell[3]))
            fail = 42;
        else if (!RowHasImage(row0 + kRowWargearBase + 6u * kRowWargearStride, sentCell[6]))
            fail = 42;
        else if (*(const unsigned*)(ULONG_PTR)(row0 + kRowLocOff) != 0x222C8350u) fail = 43;
        else if (!AllChangesInsidePlannedSpans(true, false)) fail = 43;

        // --- C. a publish carrying the engine's own DATA row: CAPTURE, and do not touch it ---
        if (!fail) {
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                       kIdentBoth);
            SnapshotStrWords(row2 + kRowLevelOff, &otherLevel);
            SnapshotStrWords(row2 + kRowGemOff, &otherGem);
            SnapshotStrWords(row2 + kRowWargearBase, &otherCell0);
            unsigned char row0Before[kRowStride];
            for (unsigned i = 0; i < kRowStride; ++i)
                row0Before[i] = ((const unsigned char*)&g_env.rows[0])[i];
            const unsigned w1 = g_synthWideCalls, n1 = g_synthNarrowCalls;
            const int codeC = SynthRun(&plan, &rep);
            if (codeC != kVpOk) fail = 44;
            else if (rep.dataRows != 1u || rep.emptyRows != 2u) fail = 44;
            else if (plan.identValid != 1u || plan.identRow != 0u) fail = 44;
            // THE ENGINE'S OWN DATA ROW IS NOT AN ADAPTED PLACE: this update carries it, so no
            // identity write is planned for it - not even now that the module HAS an adapted
            // place of its own from update B, and not even though this row is index 0.
            else if (plan.row[0].adaption != false || plan.row[0].fillIdent != false) fail = 44;
            else if (plan.identTextKnown != true || plan.identIntsKnown != true) fail = 44;
            else if (rep.identWrites != 0u) fail = 44;          // the DATA row is READ only
            else if (rep.identText != 1u || rep.identInts != 1u) fail = 44;
            else if (rep.identRow != 0u) fail = 44;
            else if (rep.ident2C != kDataWord2C || rep.identA0 != kDataWordA0) fail = 44;
            else if (rep.identLevelChars != WideLen(g_dataLevel)) fail = 44;
            else if (lstrcmpA(rep.identLevel, "Level 20") != 0) fail = 44;
            else if (rep.identGemChars != (unsigned)lstrlenA(g_dataGem)) fail = 44;
            else if (rep.identBadgeChars != (unsigned)lstrlenA(g_dataBadge)) fail = 44;
            else if (rep.identWargearOn != kSynthCellsOn) fail = 44;
            else if (rep.identWargearMask != ((1u << kSynthCellsOn) - 1u)) fail = 44;
            else if (g_identLevelUnits != WideLen(g_dataLevel)) fail = 44;
            else if (lstrcmpA(g_identGem, g_dataGem) != 0) fail = 44;
            else if (lstrcmpA(g_identBadge, g_dataBadge) != 0) fail = 44;
            else if (g_identWord2C != kDataWord2C || g_identWordA0 != kDataWordA0) fail = 44;
            else if (g_identSrcRow != row0) fail = 44;
            else {
                bool cellsOk = true;
                for (unsigned k = 0; k < kWargearCells; ++k) {
                    const unsigned want = (k < kSynthCellsOn)
                                              ? (unsigned)lstrlenA(g_dataCell[k]) : 0u;
                    if (g_identCellChars[k] != want) cellsOk = false;
                    if (want != 0u && lstrcmpA(g_identCell[k], g_dataCell[k]) != 0) cellsOk = false;
                }
                if (!cellsOk) fail = 44;
                else if (g_synthWideCalls != w1 + 2u || g_synthNarrowCalls != n1 + 2u) fail = 45;
                else {
                    bool same = true;
                    for (unsigned i = 0; i < kRowStride; ++i)
                        if (((const unsigned char*)&g_env.rows[0])[i] != row0Before[i]) same = false;
                    if (!same) fail = 46;   // the whole DATA row, its identity fields included
                }
            }
        }

        // --- D. the visible lobby's publish: the captured identity comes back --------------
        if (!fail) {
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                       kIdentSentinels);
            // WHAT ROWS 0 AND 2 CARRY BEFORE THIS UPDATE, for the fields that must NOT move: the
            // four cells with no captured value are compared against their own pre-update bytes,
            // so "left exactly as the engine wrote it" is measured rather than assumed.
            for (unsigned k = 0; k < kWargearCells; ++k)
                SnapshotStrWords(row0 + kRowWargearBase + k * kRowWargearStride, &cellBeforeD[k]);
            const unsigned w2 = g_synthWideCalls, n2 = g_synthNarrowCalls;
            const int codeD = SynthRun(&plan, &rep);
            if (codeD != kVpOk) fail = 47;
            else if (rep.dataRows != 0u || rep.emptyRows != 3u) fail = 52;
            // This publish carries no data row of its own, so nothing was re-captured - and yet
            // the identity the module holds is re-applied, because KNOWLEDGE outlives the
            // update that produced it (the visible lobby's own situation: the DATA row exists
            // before the visibility turn and not after it).
            else if (plan.identValid != 0u || plan.identRow != 0u) fail = 52;
            else if (plan.identTextKnown != true || plan.identIntsKnown != true) fail = 52;
            else if (plan.identPublishRow != 0u) fail = 53;
            else if (plan.row[0].adaption != true || plan.row[0].fillIdent != true) fail = 53;
            else if (plan.row[1].fillIdent != false || plan.row[2].fillIdent != false) fail = 53;
            // one wide (the level), one narrow per published row (3) + the gem + the badge +
            // the three captured cells; `identWrites` counts the SIX engine-writer fields plus
            // ONE unit for the two 4-byte int stores, and `ident_stores` counts the TWO stores.
            else if (rep.identWrites != 7u || rep.identStores != 2u) fail = 54;
            else if (rep.identRowWritten != 0u) fail = 55;
            // THE WRITER COUNTS: one more wide call (the level) and five more narrow ones (the
            // gem, the badge, three cells) than the three names and three portraits alone.
            else if (g_synthWideCalls != w2 + 4u || g_synthNarrowCalls != n2 + 8u) fail = 48;
            else if (RowFieldBegin(row0 + kRowLevelOff) != (unsigned)(ULONG_PTR)g_identLevelW)
                fail = 49;
            else if (RowFieldBegin(row0 + kRowGemOff) != (unsigned)(ULONG_PTR)g_identGem) fail = 49;
            else if (RowFieldBegin(row0 + kRowBadgeOff) != (unsigned)(ULONG_PTR)g_identBadge)
                fail = 49;
            else if (*(const unsigned*)(ULONG_PTR)(row0 + kRowWord2COff) != kDataWord2C) fail = 49;
            else if (*(const unsigned*)(ULONG_PTR)(row0 + kRowWordA0Off) != kDataWordA0) fail = 49;
            else if (*(const unsigned*)(ULONG_PTR)(row0 + kRowLocOff) != 0x222C8350u) fail = 50;
            else if (*(const unsigned*)(ULONG_PTR)(row2 + kRowLocOff) != 0x222C8350u) fail = 50;
            // ROWS 1-2 CARRY NONE OF THE HOST'S IDENTITY: their own fields are exactly what the
            // layout gave them, before and after the update.
            else if (!RowHasImage(row2 + kRowLevelOff, otherLevel)) fail = 50;
            else if (!RowHasImage(row2 + kRowGemOff, otherGem)) fail = 50;
            else if (!RowHasImage(row2 + kRowWargearBase, otherCell0)) fail = 50;
            else {
                char t[96];
                RowWideAscii(row0 + kRowLevelOff, t, sizeof(t));
                dbgIdent[0] = (lstrcmpA(t, "Level 20") == 0) ? 1u : 0u;
                SnapshotStrWords(row0 + kRowLevelOff, &gotLevel);
                RowNarrowAscii(row0 + kRowGemOff, t, sizeof(t));
                dbgIdent[1] = (lstrcmpA(t, g_dataGem) == 0) ? 1u : 0u;
                SnapshotStrWords(row0 + kRowGemOff, &gotGem);
                RowNarrowAscii(row0 + kRowBadgeOff, t, sizeof(t));
                dbgIdent[2] = (lstrcmpA(t, g_dataBadge) == 0) ? 1u : 0u;
                SnapshotStrWords(row0 + kRowBadgeOff, &gotBadge);
                RowNarrowAscii(row0 + kRowWargearBase, t, sizeof(t));
                dbgIdent[3] = (lstrcmpA(t, g_dataCell[0]) == 0) ? 1u : 0u;
                SnapshotStrWords(row0 + kRowWord2COff, &got2C);
                SnapshotStrWords(row0 + kRowWordA0Off, &gotA0);
                for (unsigned k = 0; k < kWargearCells; ++k)
                    SnapshotStrWords(row0 + kRowWargearBase + k * kRowWargearStride, &gotCell[k]);
                dbgIdent[4] = (unsigned)rep.identWrites;
                dbgIdent[5] = (unsigned)rep.identRowWritten;
                dbgIdent[6] = (unsigned)rep.identWargearOn;
                dbgIdent[7] = (unsigned)rep.identWargearMask;
                if (dbgIdent[0] != 1u) fail = 49;
                else if (dbgIdent[1] != 1u || dbgIdent[2] != 1u || dbgIdent[3] != 1u) fail = 49;
                else if (RowHasImage(row0 + kRowLevelOff, sentLevel)) fail = 49;
                else if (RowHasImage(row0 + kRowGemOff, sentGem)) fail = 49;
                else if (RowHasDword(row0 + kRowWord2COff, sent2C)) fail = 49;
                else if (RowHasDword(row0 + kRowWordA0Off, sentA0)) fail = 49;
                else {
                    // THE k-TH CAPTURED CELL goes to the k-TH cell of the host's row, through the
                    // module's own buffer for THAT cell. A cell with no captured value is LEFT
                    // ALONE: it is neither the sentinel (so the module did not blank it back) nor
                    // the captured value (so nothing was invented for it), and no cell of another
                    // row moves at all.
                    bool cellsOk = true;
                    for (unsigned k = 0; k < kWargearCells; ++k) {
                        const unsigned field = row0 + kRowWargearBase + k * kRowWargearStride;
                        if (k < kSynthCellsOn) {
                            if (g_identCellChars[k] == 0u) cellsOk = false;
                            else if (RowFieldBegin(field) !=
                                     (unsigned)(ULONG_PTR)g_identCell[k]) cellsOk = false;
                        } else {
                            if (RowFieldBegin(field) != (unsigned)(ULONG_PTR)g_sentCell[k])
                                cellsOk = false;                       // not re-pointed, not blank
                            if (!RowHasImage(field, cellBeforeD[k])) cellsOk = false;
                        }
                        const unsigned other = row2 + kRowWargearBase + k * kRowWargearStride;
                        if (!RowHasImage(other, sentCell[k])) cellsOk = false;
                    }
                    if (!cellsOk) fail = 49;
                    else if (!AllChangesInsidePlannedSpans(true, true)) fail = 51;
                }
            }
            g_kindBytes = 0u;
        }
    }

    Log("FILLCASE 24");
    // ---- 24. THE NEUTRAL PAIR FILLS, EVERY CONCRETE COLLISION STILL REFUSES --------------
    // Check the adapter's all-placeholder publish, including accepted neutral
    // rows and refused concrete collisions.
    //
    //   (a) POSITIVE, THE NEUTRAL PAIR: with two rows to fill, BOTH companion rows take the
    //       neutral member (`kNeutralPortraitAsset` - one constant, so the two entries are the
    //       same STRING and the same address) and the update FILLS: `portraitCollisions` is 0
    //       and the per-row labels say `table` twice. This is the shape the SHIPPED table has,
    //       and the shape that must be published for two `AI_RANDOM` companions.
    //   (b) NEGATIVE, THE TABLE'S OWN INVARIANT FOR A CONCRETE ART: entry 1's portrait is
    //       temporarily pointed at a CONCRETE string that entry 0 already carries. The plan must
    //       REFUSE by name (`portrait_table_duplicate`) and write NOTHING AT ALL: the whole
    //       synthetic engine stays byte-identical and not one writer call is made. This is the
    //       case that would have caught "the second companion draws the first companion's art".
    //   (c) THE HOST'S ROW IS NOT THE COMPANIONS' PATH: with the engine's DATA row present, the
    //       host's own row still points at the engine's own `+0x14` buffer, NEITHER companion row
    //       took it, and every one of the row's 0xB8 bytes is the engine's own.
    //   (d) THE EXEMPTION IS EXACTLY ONE STRING WIDE: with the ENGINE's own captured path made
    //       equal to the neutral member, the update still FILLS - a neutral value is not an
    //       identity, so it collides with nobody, and the host's row is still the engine's own.
    //   (e) NEGATIVE, A CONCRETE ART AGAINST THE ENGINE'S OWN ROW: the one input this module does
    //       not choose is the portrait the engine puts on its DATA row. Made equal to a CONCRETE
    //       art that a companion entry carries (both entries temporarily carry it), the WHOLE
    //       update must refuse by name (`portrait_row_collision`) with nothing written.
    //
    // Each of (a), (d) and (e) logs its own verdict line, so the self-test's own log carries the
    // exemption and its narrowness as text and not merely as a passing assertion:
    // `FILLCASE 24 verdict=neutral_pair_filled ...`, `... verdict=engine_neutral_pair_filled ...`
    // and `... verdict=concrete_pair_refused why=portrait_row_collision ...`.
    //
    // The table is restored before anything else runs; nothing here touches a tracked file.
    if (!fail) {
        const unsigned kindAll[3] = { 0u, 0u, 0u };
        const unsigned kindData[3] = { 1u, 0u, 0u };
        const char* const savedPortrait0 = kCompanionTable[0].portrait;
        const char* const savedPortrait1 = kCompanionTable[1].portrait;
        const bool savedKnown = g_identKnown;
        const bool savedAdapted = g_adaptedHostPlace;

        g_kindBytes = 1u;
        g_histBaselineSet = false;
        g_identKnown = false;          // this case is about the PORTRAIT, not the identity
        g_adaptedHostPlace = false;

        // --- (a) the positive direction: the SHIPPED neutral pair fills ---------------------
        SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const unsigned nA = g_synthNarrowCalls;
        const int codeA = SynthRun(&plan, &rep);
        int verdictWhy = kTableOk;
        if (codeA != kVpOk) fail = 56;
        else if (rep.filled != 3u || rep.imagesWritten != 3u) fail = 56;
        else if (rep.portraitCollisions != 0u) fail = 56;
        else if (rep.imgWrites != 3u) fail = 56;
        else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = 56;
        else if (lstrcmpA(rep.imageRow[2], "table") != 0) fail = 56;
        else if (RowImageBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionPortrait0) fail = 56;
        else if (RowImageBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionPortrait1) fail = 56;
        else if (RowImageBegin(EnvRow(1)) != RowImageBegin(EnvRow(2))) fail = 56;
        else if (lstrcmpA(kCompanionPortrait0, kCompanionPortrait1) != 0) fail = 56;
        else if (kCompanionTable[0].portrait != kCompanionPortrait0) fail = 56;
        else if (kCompanionTable[1].portrait != kCompanionPortrait1) fail = 56;
        else if (CompanionTableCheck(&verdictWhy) != 1) fail = 56;
        else if (g_synthNarrowCalls != nA + 3u) fail = 56;   // one portrait per filled row
        else {
            // THE SHIPPED TABLE'S OWN VALUES, read back off the two rows as TEXT after the fill:
            // both must BE the one neutral member, which is what makes "two `AI_RANDOM`
            // companions, one neutral avatar" a measurement rather than an intention.
            char neutralA[80], neutralB[80];
            RowNarrowAscii(EnvRow(1) + kRowImageOff, neutralA, sizeof(neutralA));
            RowNarrowAscii(EnvRow(2) + kRowImageOff, neutralB, sizeof(neutralB));
            if (lstrcmpA(neutralA, kNeutralPortraitAsset) != 0) fail = 56;
            else if (lstrcmpA(neutralB, kNeutralPortraitAsset) != 0) fail = 56;
            else if (lstrcmpA(CompanionTableWhyName(verdictWhy), "portrait_table_ok") != 0) fail = 56;
            else
                Log("FILLCASE 24 verdict=neutral_pair_filled filled=%u images=%u image_row=[%s|%s|%s] "
                    "art1=\"%s\" art2=\"%s\" same_string=%u collided=%u why=%s",
                    rep.filled, rep.imagesWritten, rep.imageRow[0], rep.imageRow[1], rep.imageRow[2],
                    neutralA, neutralB,
                    (lstrcmpA(neutralA, neutralB) == 0) ? 1u : 0u, rep.portraitCollisions,
                    CompanionTableWhyName(verdictWhy));
        }

        // --- (b) two table entries sharing ONE CONCRETE portrait: refused, nothing written ---
        if (!fail) {
            // Duplicate concrete portrait art must be refused; the neutral-pair exemption
            // does not apply to distinct concrete identities.
            char concreteArt[80];
            lstrcpynA(concreteArt, kHostHeroPortrait0, sizeof(concreteArt));
            kCompanionTable[0].portrait = concreteArt;
            kCompanionTable[1].portrait = concreteArt;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            const unsigned wB = g_synthWideCalls, nB = g_synthNarrowCalls;
            const unsigned g10Before = g_guardCounts[kGuardNoPartialWrite];
            const int codeB = SynthRun(&plan, &rep);
            int tableWhy = kTableOk;
            const int tableVerdict = CompanionTableCheck(&tableWhy);
            if (codeB != kGuardScenarioRows) fail = 57;
            else if (lstrcmpA(rep.why, "portrait_table_duplicate") != 0) fail = 57;
            else if (tableVerdict != 0) fail = 57;
            else if (tableWhy != kTableDuplicate) fail = 57;
            // ... and the table check wins BEFORE the row walk counts anything: a duplicate that
            // never reaches the pair walk must not be reported as a collision either.
            else if (rep.portraitCollisions != 0u) fail = 57;
            else if (lstrcmpA(CompanionTableWhyName(tableWhy), "portrait_table_duplicate") != 0)
                fail = 57;
            else if (rep.filled != 0u || rep.imagesWritten != 0u) fail = 57;
            else if (g_synthWideCalls != wB || g_synthNarrowCalls != nB) fail = 57;
            else if (DiffEnv().count != 0u) fail = 57;
            // A table refusal after an earlier row was planned increments the discarded
            // plan counter and prevents the commit.
            else if (g_guardCounts[kGuardNoPartialWrite] != g10Before + 1u) fail = 57;
            else
                Log("FILLCASE 24 verdict=concrete_pair_refused why=%s table=%s art=\"%s\" "
                    "filled=%u written=%u", rep.why, CompanionTableWhyName(tableWhy), concreteArt,
                    rep.filled, rep.imagesWritten);
            kCompanionTable[0].portrait = savedPortrait0;
            kCompanionTable[1].portrait = savedPortrait1;
            if (kCompanionTable[0].portrait != kCompanionPortrait0) fail = 57;   // restored
            else if (kCompanionTable[1].portrait != kCompanionPortrait1) fail = 57;
            else if (CompanionTableCheck(&tableWhy) != 1) fail = 57;             // ... and green
        }

        // --- (c) the host's DATA row keeps the engine's own path, and no companion took it ---
        if (!fail) {
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            // THE HOST'S ROW'S OWN BYTES, before the update: the same whole-row snapshot cases 2,
            // 18 and 22 use, so "the host's row is untouched" is measured byte for byte here too.
            unsigned char row0Before[kRowStride];
            for (unsigned i = 0; i < kRowStride; ++i)
                row0Before[i] = ((const unsigned char*)&g_env.rows[0])[i];
            const int codeC = SynthRun(&plan, &rep);
            if (codeC != kVpOk) fail = 58;
            else if (rep.dataRows != 1u || rep.emptyRows != 2u) fail = 58;
            // `engine` = this row keeps the engine's OWN `+0x14` (the DATA row: read, never written)
            else if (lstrcmpA(rep.imageRow[0], "engine") != 0) fail = 58;
            else if (RowImageBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)g_dataImage) fail = 58;
            else if (RowImageBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionPortrait0) fail = 58;
            else if (RowImageBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionPortrait1) fail = 58;
            else if (rep.portraitCollisions != 0u) fail = 58;
            else if (g_portraitValid && lstrcmpA(g_portrait, g_dataImage) != 0) fail = 58;
            else {
                // Every byte of the 0xB8 host row, including its portrait, remains engine-owned.
                bool same = true;
                for (unsigned i = 0; i < kRowStride; ++i)
                    if (((const unsigned char*)&g_env.rows[0])[i] != row0Before[i]) same = false;
                if (!same) fail = 58;
            }
        }

        // --- (d) the ENGINE's own captured path made NEUTRAL: the update still FILLS ---------
        // THE EXEMPTION'S OTHER FACE, and the one the scope statement rests on: the engine's own
        // untouched DATA row now carries the SAME string the two companion rows carry. A neutral
        // placeholder is not an identity, so nothing collides and the update must fill - while the
        // host's row keeps the engine's own value (this module writes nothing there).
        if (!fail) {
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            char savedEngine[kMaxPortraitChars + 1u];
            for (unsigned i = 0; i <= kMaxPortraitChars; ++i) savedEngine[i] = g_dataImage[i];
            lstrcpynA(g_dataImage, kNeutralPortraitAsset, sizeof(g_dataImage));
            PutStrWords(EnvRow(0) + kRowImageOff, (unsigned)(ULONG_PTR)g_dataImage,
                        (unsigned)(ULONG_PTR)(g_dataImage + lstrlenA(g_dataImage)),
                        (unsigned)(ULONG_PTR)(g_dataImage + kMaxPortraitChars + 1u));
            g_pristine = g_env;
            const unsigned nD = g_synthNarrowCalls;
            const int codeD = SynthRun(&plan, &rep);
            char hostD[80];
            RowNarrowAscii(EnvRow(0) + kRowImageOff, hostD, sizeof(hostD));
            if (codeD != kVpOk) fail = 59;
            else if (rep.portraitCollisions != 0u || rep.hostCollisions != 0u) fail = 59;
            else if (rep.filled != 2u || rep.imagesWritten != 2u) fail = 59;
            else if (lstrcmpA(rep.imageRow[0], "engine") != 0) fail = 59;
            else if (RowImageBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)g_dataImage) fail = 59;
            else if (lstrcmpA(hostD, kNeutralPortraitAsset) != 0) fail = 59;
            else if (g_synthNarrowCalls != nD + 2u) fail = 59;   // the two companions only
            else
                Log("FILLCASE 24 verdict=engine_neutral_pair_filled filled=%u images=%u "
                    "collided=%u host_collided=%u host_art=\"%s\" image_row=[%s|%s|%s] "
                    "neutral=\"%s\"", rep.filled, rep.imagesWritten, rep.portraitCollisions,
                    rep.hostCollisions, hostD, rep.imageRow[0], rep.imageRow[1], rep.imageRow[2],
                    kNeutralPortraitAsset);
            for (unsigned i = 0; i <= kMaxPortraitChars; ++i) g_dataImage[i] = savedEngine[i];
        }

        // --- (e) a CONCRETE art against the ENGINE's own row: still refused by name ----------
        // The one input this module does not choose is the engine's portrait. With a CONCRETE art
        // on companion 1's entry (entry 2 keeps the neutral member, so the table's own check
        // passes and the ROW rule is what has to fire) and the SAME art on the engine's DATA row,
        // the whole update must refuse by name with nothing written, so the panel can never be
        // published with two rows sharing one concrete portrait - while (d) above shows the same
        // shape with a NEUTRAL value filling.
        if (!fail) {
            char concreteArt[80];
            lstrcpynA(concreteArt, kHostHeroPortrait1, sizeof(concreteArt));
            kCompanionTable[0].portrait = concreteArt;
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            char savedEngine[kMaxPortraitChars + 1u];
            for (unsigned i = 0; i <= kMaxPortraitChars; ++i) savedEngine[i] = g_dataImage[i];
            lstrcpynA(g_dataImage, concreteArt, sizeof(g_dataImage));
            PutStrWords(EnvRow(0) + kRowImageOff, (unsigned)(ULONG_PTR)g_dataImage,
                        (unsigned)(ULONG_PTR)(g_dataImage + lstrlenA(g_dataImage)),
                        (unsigned)(ULONG_PTR)(g_dataImage + kMaxPortraitChars + 1u));
            g_pristine = g_env;
            const unsigned wE = g_synthWideCalls, nE = g_synthNarrowCalls;
            const int codeE = SynthRun(&plan, &rep);
            if (codeE != kGuardScenarioRows) fail = 59;
            else if (lstrcmpA(rep.why, "portrait_row_collision") != 0) fail = 59;
            else if (rep.portraitCollisions == 0u) fail = 59;
            else if (rep.hostCollisions != 0u) fail = 59;
            else if (rep.filled != 0u) fail = 59;
            else if (g_synthWideCalls != wE || g_synthNarrowCalls != nE) fail = 59;
            else if (DiffEnv().count != 0u) fail = 59;
            else
                Log("FILLCASE 24 verdict=concrete_pair_refused why=%s collided=%u host_collided=%u "
                    "collision=[%s] art=\"%s\" filled=%u written=%u (nothing was written)",
                    rep.why, rep.portraitCollisions, rep.hostCollisions, rep.collision, concreteArt,
                    rep.filled, rep.imagesWritten);
            kCompanionTable[0].portrait = savedPortrait0;
            kCompanionTable[1].portrait = savedPortrait1;
            if (kCompanionTable[0].portrait != kCompanionPortrait0) fail = 59;   // restored
            else if (kCompanionTable[1].portrait != kCompanionPortrait1) fail = 59;
            for (unsigned i = 0; i <= kMaxPortraitChars; ++i) g_dataImage[i] = savedEngine[i];
        }

        kCompanionTable[0].portrait = savedPortrait0;   // both entries are restored inside (b)/(e);
        kCompanionTable[1].portrait = savedPortrait1;   // this is the case's own belt-and-braces
        g_kindBytes = 0u;
        g_identKnown = savedKnown;
        g_adaptedHostPlace = savedAdapted;
    }

    Log("FILLCASE 25");
    // ---- 25. Verify optional host-art selection and native fallback directions.
    //
    //   (a) POSITIVE: with `hosthero=farseer` the row the module resolves as the HOST's place takes
    //       THAT art - the engine's own form, read back off the row through the engine's layout -
    //       it is labelled `host_chosen`, it is counted (`host_art_written=1`), and the THREE
    //       occupied rows end with THREE DIFFERENT strings (the host's, AI Companion 1's, AI
    //       Companion 2's), each by buffer address;
    //   (b) THE DEFAULT: with `hosthero=none` the host's row is BYTE-IDENTICAL before and after (all
    //       0xB8 bytes) and keeps the engine's own art, and nothing is counted;
    //   (c) THE COLLISION: with `hosthero=farseer` while a companion entry carries the SAME art, the
    //       whole update refuses by name (`host_portrait_collision` - the module chose BOTH sides),
    //       names both entries in `collision=`, and writes nothing at all;
    //   (d) THE ADAPTER PATH: on the all-placeholder publish the visible lobby is drawn from (no
    //       data row at all), the host's published place takes the same declared art.
    //
    // The table is restored before anything else runs; nothing here touches a tracked file.
    if (!fail) {
        const unsigned kindAll[3] = { 0u, 0u, 0u };
        const unsigned kindData[3] = { 1u, 0u, 0u };
        const char* const savedPortrait0 = kCompanionTable[0].portrait;
        const bool savedKnown25 = g_identKnown;
        const bool savedAdapted25 = g_adaptedHostPlace;
        const int  savedHostHero = g_hostHero;

        g_identKnown = false;          // this case is about the ART, not the identity
        g_adaptedHostPlace = false;
        g_kindBytes = 0u;

        // --- (a) the positive direction, on the engine's own DATA row ---------------------
        // THE TOKEN IS `warlock`, a real 000_data archive member the module's own host table
        // carries and NO companion entry carries (the companions' shipped art is the NEUTRAL
        // member, which is not an identity and takes no part in the rule). A positive case must
        // pick a CONCRETE art no companion entry carries, exactly as the scoped acceptance
        // property requires of any two occupied rows that both carry an identity.
        g_hostHero = 2;                // `warlock`: a real 000_data archive member
        SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const unsigned nA = g_synthNarrowCalls;
        const int codeA = SynthRun(&plan, &rep);
        char artA[96];
        RowNarrowAscii(EnvRow(0) + kRowImageOff, artA, sizeof(artA));
        if (codeA != kVpOk) fail = 60;
        else if (rep.hostArtWrites != 1u) fail = 60;
        else if (rep.imagesWritten != 3u || rep.imgWrites != 3u) fail = 60;
        else if (rep.dataRows != 1u || rep.emptyRows != 2u) fail = 60;
        else if (lstrcmpA(rep.imageRow[0], "host_chosen") != 0) fail = 60;
        else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = 60;
        else if (lstrcmpA(rep.imageRow[2], "table") != 0) fail = 60;
        else if (RowImageBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)kHostHeroPortrait2) fail = 60;
        // THE FORM, on the value the ROW now carries (not merely on the literal): the plain,
        // texture-root-relative, extension-less path - no `img://DATA:` and no `.dds`.
        else if (!HostHeroPathFormOk(artA)) fail = 60;
        else if (lstrcmpA(artA, "generic\\fe\\game_setup\\heroes\\hero_xs_eldar_warlock") != 0)
            fail = 60;
        else if (lstrcmpA(artA, kHostHeroPortrait2) != 0) fail = 60;
        // THREE OCCUPIED ROWS, AND THE HOST'S CONCRETE ART BELONGS TO NEITHER COMPANION: the two
        // companion rows share ONE string (the neutral member) by design, and the host's declared
        // concrete art is a DIFFERENT string from both - which is what the scoped property
        // requires. The old "three different strings" shape is exactly what the neutral avatar
        // forbids; what matters is that no CONCRETE art is shared.
        else if (RowImageBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionPortrait0) fail = 60;
        else if (RowImageBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionPortrait1) fail = 60;
        else if (RowImageBegin(EnvRow(1)) != RowImageBegin(EnvRow(2))) fail = 60;
        else if (RowImageBegin(EnvRow(0)) == RowImageBegin(EnvRow(1)) ||
                 RowImageBegin(EnvRow(0)) == RowImageBegin(EnvRow(2))) fail = 60;
        else if (rep.portraitCollisions != 0u || rep.hostCollisions != 0u) fail = 60;
        else if (g_synthNarrowCalls != nA + 3u) fail = 60;   // one art per occupied row, no more
        else if (!AllChangesInsidePlannedSpans(false, false)) fail = 60;

        // --- (b) `hosthero=none`: the row is BYTE-IDENTICAL, and nothing is counted ---------
        if (!fail) {
            g_hostHero = kHostHeroNone;
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            unsigned char row0Before[kRowStride];
            for (unsigned i = 0; i < kRowStride; ++i)
                row0Before[i] = ((const unsigned char*)&g_env.rows[0])[i];
            const unsigned nB = g_synthNarrowCalls;
            const int codeB = SynthRun(&plan, &rep);
            bool sameB = true;
            for (unsigned i = 0; i < kRowStride; ++i)
                if (((const unsigned char*)&g_env.rows[0])[i] != row0Before[i]) sameB = false;
            if (codeB != kVpOk) fail = 61;
            else if (rep.hostArtWrites != 0u) fail = 61;
            else if (rep.hostCollisions != 0u) fail = 61;
            else if (lstrcmpA(rep.imageRow[0], "engine") != 0) fail = 61;
            else if (RowImageBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)g_dataImage) fail = 61;
            else if (!sameB) fail = 61;
            else if (g_synthNarrowCalls != nB + 2u) fail = 61;   // the two companions only
        }

        // --- (c) the DECLARED host art colliding with a companion entry ---------------------
        if (!fail) {
            // A concrete companion portrait matching the host portrait must refuse as
            // a collision even when the tracked companion table itself is consistent.
            g_hostHero = 0;
            kCompanionTable[0].portrait = kHostHeroPortrait0;
            if (lstrcmpA(kCompanionTable[0].portrait, kCompanionTable[1].portrait) == 0) fail = 62;
            else {
                SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
                const unsigned wC = g_synthWideCalls, nC = g_synthNarrowCalls;
                const int codeC = SynthRun(&plan, &rep);
                if (codeC != kGuardScenarioRows) fail = 62;
                // THE VERDICT NAMES THE SIDE THAT CHOSE: this module declared the host's art, so
                // the clash is its own and must not be reported as the engine's collision.
                else if (lstrcmpA(rep.why, "host_portrait_collision") != 0) fail = 62;
                else if (rep.hostCollisions == 0u) fail = 62;
                else if (rep.portraitCollisions == 0u) fail = 62;
                // ... and the refusal names BOTH entries, so a reader of the log does not have to
                // look up which two arts clashed.
                else if (lstrcmpA(rep.collision, "host:farseer vs companion:AI Companion 1") != 0)
                    fail = 62;
                else if (rep.filled != 0u || rep.imagesWritten != 0u || rep.hostArtWrites != 0u)
                    fail = 62;
                else if (g_synthWideCalls != wC || g_synthNarrowCalls != nC) fail = 62;
                else if (DiffEnv().count != 0u) fail = 62;
            }
            kCompanionTable[0].portrait = savedPortrait0;
            if (kCompanionTable[0].portrait != kCompanionPortrait0) fail = 62;   // restored
        }

        // --- (d) the adapter's all-placeholder publish: the host's PLACE takes the same art ---
        if (!fail) {
            g_hostHero = 2;            // `warlock` again: the positive token, as in (a)
            g_kindBytes = 1u;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
            const int codeD = SynthRun(&plan, &rep);
            char artD[96];
            RowNarrowAscii(EnvRow(0) + kRowImageOff, artD, sizeof(artD));
            if (codeD != kVpOk) fail = 63;
            else if (rep.dataRows != 0u || rep.emptyRows != 3u) fail = 63;
            else if (rep.hostArtWrites != 1u) fail = 63;
            else if (lstrcmpA(rep.imageRow[0], "host_chosen") != 0) fail = 63;
            else if (RowImageBegin(EnvRow(0)) != (unsigned)(ULONG_PTR)kHostHeroPortrait2) fail = 63;
            else if (!HostHeroPathFormOk(artD)) fail = 63;
            else if (lstrcmpA(artD, kHostHeroPortrait2) != 0) fail = 63;
            else if (RowImageBegin(EnvRow(1)) != (unsigned)(ULONG_PTR)kCompanionPortrait0) fail = 63;
            else if (RowImageBegin(EnvRow(2)) != (unsigned)(ULONG_PTR)kCompanionPortrait1) fail = 63;
            else if (RowImageBegin(EnvRow(1)) != RowImageBegin(EnvRow(2))) fail = 63;
            else if (RowImageBegin(EnvRow(0)) == RowImageBegin(EnvRow(1)) ||
                     RowImageBegin(EnvRow(0)) == RowImageBegin(EnvRow(2))) fail = 63;
            else if (rep.portraitCollisions != 0u || rep.hostCollisions != 0u) fail = 63;
            else if (g_synthNarrowCalls == 0u) fail = 63;
            else if (!AllChangesInsidePlannedSpans(true, true)) fail = 63;
        }

        g_hostHero = savedHostHero;
        g_kindBytes = 0u;
        g_identKnown = savedKnown25;
        g_adaptedHostPlace = savedAdapted25;
        kCompanionTable[0].portrait = savedPortrait0;
    }

    // ---- 26. THE COMPANION ROWS' OWN PRESENTATION (`airow`): the persisted level and the
    //          generic neutral wargear placeholders, and NOTHING about a roll ------------------
    // THE SHAPES, and why they are the visible lobby's. The adapter's own update is the engine's
    // all-placeholder publish (`{0,0,0}`, the measured `data=0 empty=3` after
    // `OnVisibilityChanged -- visible: 0`), so row 0 is the HOST'S PLACE and rows 1-2 are the two
    // tracked companions. Every row carries the SENTINEL identity on this layout, which is what
    // makes "the module wrote the LEVEL and the seven CELLS of rows 1-2 and left every other
    // identity field - row 0's included - exactly as the engine wrote it" measurable rather than
    // assumed.
    //
    // Exercise disabled and enabled presentation, per-companion level buffers,
    // neutral art, host/data row preservation, and formatter failures. Validate
    // the config reader, row provenance, host-target refusal, and a healthy fill.
    if (!fail) {
        const unsigned row0 = EnvRow(0);
        const unsigned row1 = EnvRow(1);
        const unsigned row2 = EnvRow(2);
        const unsigned kindAll[3] = { 0u, 0u, 0u };
        const unsigned kindData[3] = { 1u, 0u, 0u };
        char t[96];
        // THE MODULE'S OWN HOST-IDENTITY KNOWLEDGE IS CLEARED FIRST, so this case is about the
        // COMPANION rows and row 0's sentinels are a real measurement: with nothing captured, the
        // host's place still PLANS the identity re-apply but writes not one byte of it (case 23's
        // own property), and no earlier case's capture can be mistaken for this case's work. The
        // restore block at the end of this test puts all five flags back.
        g_identKnown = false;
        g_identTextValid = false;
        g_identIntsValid = false;
        g_adaptedHostPlace = false;
        g_portraitValid = false; g_portraitChars = 0; g_portrait[0] = '\0'; g_portraitSrc = "none";
        // ---- A. the key OFF: nothing moves, and the formatter is never called ---------------
        g_kindBytes = 1u;
        g_aiRow = kAiRowDefault;
        g_ai[0].level = 20u; g_ai[0].levelSet = true; g_ai[0].levelSrc = "config_file_set";
        g_ai[1].level = 20u; g_ai[1].levelSet = true; g_ai[1].levelSrc = "config_file_set";
        SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
        RowFieldImage sentLevel0, sentCell0[kWargearCells];
        SnapshotStrWords(row0 + kRowLevelOff, &sentLevel0);
        for (unsigned k = 0; k < kWargearCells; ++k)
            SnapshotStrWords(row0 + kRowWargearBase + k * kRowWargearStride, &sentCell0[k]);
        const unsigned wA = g_synthWideCalls, nA = g_synthNarrowCalls;
        const unsigned fA = g_synthFormatCalls;
        const int codeA = SynthRun(&plan, &rep);
        Log("FILLCASE 26a step=off code=%d ai_rows=%u wide=%u narrow=%u", codeA, rep.aiRowsWritten,
            g_synthWideCalls - wA, g_synthNarrowCalls - nA);
        if (codeA != kVpOk) fail = 64;
        else if (kAiRowDefault != 0u || g_aiRow != 0u) fail = 64;
        else if (plan.aiRows != 0u || plan.aiCells != 0u) fail = 64;
        else if (rep.aiRowsWritten != 0u || rep.aiLevelWrites != 0u || rep.aiCellWrites != 0u)
            fail = 64;
        else if (g_synthFormatCalls != fA) fail = 64;     // the key OFF calls no formatter
        else if (!RowHasImage(row0 + kRowLevelOff, sentLevel0)) fail = 64;
        else if (!RowHasImage(row1 + kRowLevelOff, sentLevel0)) fail = 64;
        else if (!RowHasImage(row1 + kRowWargearBase, sentCell0[0])) fail = 64;
        else if (!RowHasImage(row2 + kRowLevelOff, sentLevel0)) fail = 64;
        else if (!RowHasImage(row2 + kRowWargearBase + 6u * kRowWargearStride, sentCell0[6])) fail = 64;

        // ---- B/C/E. the key ON: the level and the placeholders, per companion ----------------
        if (!fail) {
            g_aiRow = 1u;
            g_ai[0].level = 7u;  g_ai[0].levelSet = true; g_ai[0].levelSrc = "config_file_set";
            g_ai[1].level = 20u; g_ai[1].levelSet = true; g_ai[1].levelSrc = "config_file_set";
            // ... and a CONCRETE AI_CUSTOM identity + loadout configured in the SAME records, so
            // "AI_RANDOM shows no reveal" is measured against a real configured identity rather
            // than against an empty one (17.4: the lobby must not reveal the rolled race/hero, and
            // the configured AI_CUSTOM block is not the lobby's identity either).
            g_ai[0].customHero = 0;                 // `farseer`, the table's own first entry
            g_ai[0].customHeroSet = true;
            g_ai[0].customHeroSrc = "config_file_set";
            g_ai[0].customWargear[0] = 1001u;
            g_ai[0].customWargear[1] = 1002u;
            g_ai[0].customWargearCount = 2u;
            g_ai[0].customWargearSet = true;
            g_ai[0].customWargearSrc = "config_file_set";
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            RowFieldImage offLevel0, offCell0[kWargearCells];
            SnapshotStrWords(row0 + kRowLevelOff, &offLevel0);
            for (unsigned k = 0; k < kWargearCells; ++k)
                SnapshotStrWords(row0 + kRowWargearBase + k * kRowWargearStride, &offCell0[k]);
            const unsigned wB = g_synthWideCalls, nB = g_synthNarrowCalls;
            const unsigned fB = g_synthFormatCalls;
            const int codeB = SynthRun(&plan, &rep);
            char lvl1[96], lvl2[96], cell1[160];
            RowWideAscii(row1 + kRowLevelOff, lvl1, sizeof(lvl1));
            RowWideAscii(row2 + kRowLevelOff, lvl2, sizeof(lvl2));
            RowNarrowAscii(row1 + kRowWargearBase, cell1, sizeof(cell1));
            RowNarrowAscii(row1 + kRowImageOff, t, sizeof(t));
            const unsigned lvlBegin1 = RowFieldBegin(row1 + kRowLevelOff);
            const unsigned lvlBegin2 = RowFieldBegin(row2 + kRowLevelOff);
            Log("FILLCASE 26b step=on code=%d rows=%u levels=%u cells=%u lvl1=\"%s\" lvl2=\"%s\" "
                "cell1=\"%s\" wide=%u narrow=%u diff=%u", codeB, rep.aiRowsWritten,
                rep.aiLevelWrites, rep.aiCellWrites, lvl1, lvl2, cell1,
                g_synthWideCalls - wB, g_synthNarrowCalls - nB, DiffEnv().count);
            if (codeB != kVpOk) fail = 66;
            else if (plan.aiRows != 2u || plan.aiCells != 2u * kWargearCells) fail = 66;
            else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 66;
            else if (rep.aiCellWrites != 2u * kWargearCells) fail = 66;
            else if (g_synthFormatCalls != fB + 2u) fail = 66;    // once per companion row
            else if (g_synthFormatLastId != kLevelFormatLocId) fail = 66;
            else if (g_synthFormatLastCap != kLevelFormatCap) fail = 66;
            else if (lstrcmpA(rep.aiSource, "engine_formattext") != 0) fail = 66;
            // THE LEVEL, per companion: the ENGINE'S OWN text, in THIS companion's own buffer.
            else if (lstrcmpA(lvl1, "Level 7") != 0) fail = 67;
            else if (lstrcmpA(lvl2, "Level 20") != 0) fail = 67;
            else if (lvlBegin1 != (unsigned)(ULONG_PTR)g_aiLevelW[0]) fail = 67;
            else if (lvlBegin2 != (unsigned)(ULONG_PTR)g_aiLevelW[1]) fail = 67;
            else if (lvlBegin1 == lvlBegin2) fail = 67;   // one buffer per companion, never shared
            else if (lstrcmpA(g_aiLevelA[0], "Level 7") != 0) fail = 67;
            else if (lstrcmpA(g_aiLevelA[1], "Level 20") != 0) fail = 67;
            else if (rep.aiLevelUnits[0] != (unsigned)lstrlenA("Level 7")) fail = 67;
            else if (rep.aiLevelUnits[1] != (unsigned)lstrlenA("Level 20")) fail = 67;
            // THE SEVEN CELLS, on BOTH companion rows: the ONE neutral member, by ADDRESS (so a
            // build that formatted a second string with the same text would still be caught) and
            // by text, and NOT the configured AI_CUSTOM item ids and NOT a race art path.
            else {
                bool cellsOk = true;
                for (unsigned k = 0; k < kWargearCells; ++k) {
                    char cbuf[160];
                    const unsigned c1 = row1 + kRowWargearBase + k * kRowWargearStride;
                    const unsigned c2 = row2 + kRowWargearBase + k * kRowWargearStride;
                    RowNarrowAscii(c1, cbuf, sizeof(cbuf));
                    if (lstrcmpA(cbuf, kAiNeutralGearAsset) != 0) cellsOk = false;
                    if (RowFieldBegin(c1) != (unsigned)(ULONG_PTR)kAiNeutralGearAsset) cellsOk = false;
                    RowNarrowAscii(c2, cbuf, sizeof(cbuf));
                    if (lstrcmpA(cbuf, kAiNeutralGearAsset) != 0) cellsOk = false;
                    if (RowFieldBegin(c2) != (unsigned)(ULONG_PTR)kAiNeutralGearAsset) cellsOk = false;
                }
                if (!cellsOk) fail = 68;
                // THE HOST'S OWN PLACE IS UNTOUCHED, in every identity field: rows 1-2 took the
                // presentation and row 0 took NOT ONE byte of it.
                else if (!RowHasImage(row0 + kRowLevelOff, offLevel0)) fail = 69;
                else if (!RowHasImage(row0 + kRowWargearBase, offCell0[0])) fail = 69;
                else if (!RowHasImage(row0 + kRowWargearBase + 6u * kRowWargearStride, offCell0[6]))
                    fail = 69;
                // ... and the row still carries the NEUTRAL avatar (no reveal), not the
                // configured AI_CUSTOM hero's art.
                else if (!PortraitIsNeutral(t)) fail = 69;
                else if (RowImageBegin(row1 + kRowImageOff) == (unsigned)(ULONG_PTR)HostHeroPath(0))
                    fail = 69;
                // THE WRITER ARITHMETIC: this update's calls are exactly the names it wrote plus
                // the two level texts (wide), and the images plus the fourteen cells (narrow) -
                // nothing else was called, and the OFF run above proves neither was written
                // without the key.
                else if (g_synthWideCalls - wB != rep.namesWritten + rep.aiLevelWrites) fail = 70;
                else if (g_synthNarrowCalls - nB != rep.imagesWritten + rep.aiCellWrites) fail = 70;
                else if (!AllChangesInsidePlannedSpans(true, true)) fail = 70;
            }
        }

        // ---- D. the engine's own DATA row: never written, and never presented ---------------
        if (!fail) {
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentBoth);
            unsigned char row0Before[kRowStride];
            for (unsigned i = 0; i < kRowStride; ++i)
                row0Before[i] = ((const unsigned char*)&g_env.rows[0])[i];
            const int codeD = SynthRun(&plan, &rep);
            bool sameD = true;
            for (unsigned i = 0; i < kRowStride; ++i)
                if (((const unsigned char*)&g_env.rows[0])[i] != row0Before[i]) sameD = false;
            if (codeD != kVpOk) fail = 71;
            else if (rep.aiRowsWritten != 2u) fail = 71;      // the two EMPTY rows only
            else if (plan.row[0].fillAi != false || plan.row[0].companion != -1) fail = 71;
            else if (!sameD) fail = 71;                       // the DATA row, all 0xB8 of it
        }

        // ... and the HOST-IDENTITY KNOWLEDGE IS CLEARED AGAIN, because case D's publish carried
        // the engine's own DATA row and therefore CAPTURED it: from here on the host's place would
        // also take the captured level, gem, badge and cells, and the two cases below measure what
        // the PRESENTATION writes. Clearing it keeps their writer arithmetic exact rather than
        // subtracting earlier cases' work from it.
        g_identKnown = false;
        g_identTextValid = false;
        g_identIntsValid = false;
        g_adaptedHostPlace = false;
        g_portraitValid = false; g_portraitChars = 0; g_portrait[0] = '\0'; g_portraitSrc = "none";

        // ---- F. a formatter that is not the analysed engine's own: REFUSE BY NAME -----------
        if (!fail) {
            g_formatTextIntact = &FakeFormatIntactBroken;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const unsigned wF = g_synthWideCalls, nF = g_synthNarrowCalls;
            const unsigned fF = g_synthFormatCalls;
            const int codeF = SynthRun(&plan, &rep);
            Log("FILLCASE 26f step=no_formatter code=%d why=%s", codeF, rep.why ? rep.why : "-");
            if (codeF != kGuardRangeChecked) fail = 72;
            else if (lstrcmpA(rep.why, "level_formatter_unavailable") != 0) fail = 72;
            else if (rep.filled != 0u || rep.namesWritten != 0u) fail = 72;
            else if (g_synthWideCalls != wF || g_synthNarrowCalls != nF) fail = 72;
            else if (g_synthFormatCalls != fF) fail = 72;      // nothing was called
            else if (DiffEnv().count != 0u) fail = 72;         // ... and nothing was written
            g_formatTextIntact = &FakeFormatIntactOk;
        }

        // ---- G. a formatter that produces nothing: the LEVEL only is lost -------------------
        if (!fail) {
            g_formatText = &SynthFormatTextEmpty;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            RowFieldImage keepLevel1;
            SnapshotStrWords(row1 + kRowLevelOff, &keepLevel1);
            const unsigned wG = g_synthWideCalls, nG = g_synthNarrowCalls;
            const unsigned noSrcG = g_aiLevelNoSource;
            const int codeG = SynthRun(&plan, &rep);
            char cellG[160];
            RowNarrowAscii(row2 + kRowWargearBase + 6u * kRowWargearStride, cellG, sizeof(cellG));
            Log("FILLCASE 26g step=empty_text code=%d rows=%u levels=%u cells=%u cell6=\"%s\" "
                "no_source=%u->%u wide=%u/%u narrow=%u/%u level_kept=%u", codeG, rep.aiRowsWritten,
                rep.aiLevelWrites, rep.aiCellWrites, cellG, noSrcG, g_aiLevelNoSource,
                g_synthWideCalls - wG, rep.namesWritten, g_synthNarrowCalls - nG,
                rep.imagesWritten + rep.aiCellWrites,
                RowHasImage(row1 + kRowLevelOff, keepLevel1) ? 1u : 0u);
            if (codeG != kVpOk) fail = 73;
            else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 0u) fail = 73;
            else if (rep.aiCellWrites != 2u * kWargearCells) fail = 73;
            else if (!RowHasImage(row1 + kRowLevelOff, keepLevel1)) fail = 73;
            else if (lstrcmpA(cellG, kAiNeutralGearAsset) != 0) fail = 73;
            else if (g_aiLevelNoSource != noSrcG + 2u) fail = 73;
            else if (g_synthWideCalls != wG + rep.namesWritten) fail = 73;   // no level writes
            else if (g_synthNarrowCalls != nG + rep.imagesWritten + rep.aiCellWrites) fail = 73;
            g_formatText = &SynthFormatText;
        }

        // ---- H. the `airow` key's own READING is proved in the config self-test (it is the only
        //         test allowed to write config files); this case drives the VALUES it produces.
        //
        // The row map must describe the same target rows that were written, including
        // host@0 and each companion's identity, so diagnostics identify host-row
        // writes rather than inferring a separate mapping.
        if (!fail) {
            g_kindBytes = 1u;
            g_aiRow = 1u;
            g_ai[0].level = 7u;  g_ai[0].levelSet = true;
            g_ai[1].level = 20u; g_ai[1].levelSet = true;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const int codeI = SynthRun(&plan, &rep);
            Log("FILLCASE 26i step=provenance code=%d host_place=%d ai_row=[%s] rowmap=[%s] "
                "wrote=[%s|%s|%s]", codeI, rep.hostPlace, rep.aiRowMap, rep.rowmap,
                rep.rowName[0], rep.rowName[1], rep.rowName[2]);
            if (codeI != kVpOk) fail = 75;
            // THE HOST'S OWN PLACE on the adapter's all-placeholder publish is row 0, and the two
            // companions follow it - the mapping the directive requires, stated as ONE number.
            else if (rep.hostPlace != 0) fail = 75;
            // ... the map names that row as the HOST's, with the name this module remembers from
            // the engine's own DATA row (never a companion's).
            else if (!ContainsAscii(rep.rowmap, "host@0=\"")) fail = 75;
            else if (!ContainsAscii(rep.rowmap, g_hostNameA)) fail = 75;
            // ... and the OLD, WRONG pairing is gone: row 0 is not called a companion any more.
            else if (ContainsAscii(rep.rowmap, "empty@0=")) fail = 75;
            // ... the companions are named on their own rows, and `wrote` agrees with the map.
            else if (!ContainsAscii(rep.rowmap, "empty@1=AI Companion 1")) fail = 75;
            else if (!ContainsAscii(rep.rowmap, "empty@2=AI Companion 2")) fail = 75;
            else if (lstrcmpA(rep.rowName[0], g_hostNameA) != 0) fail = 75;
            else if (lstrcmpA(rep.rowName[1], "AI Companion 1") != 0) fail = 75;
            else if (lstrcmpA(rep.rowName[2], "AI Companion 2") != 0) fail = 75;
            // ... the AI presentation's OWN map names the published row of each companion, in
            // order - row 1 carries companion 0, row 2 carries companion 1 - and the counter that
            // answers "did any of it land on the host's own place" reads ZERO.
            else if (lstrcmpA(rep.aiRowMap, "1:0|2:1") != 0) fail = 75;
            else if (rep.aiHostPlaceWrites != 0u) fail = 75;
            // ... and that is not a claim about a log string: the level texts the rows carry ARE
            // the two companions' own buffers, by ADDRESS, and the host's place carries neither.
            else {
                const unsigned lvl0 = RowFieldBegin(row0 + kRowLevelOff);
                const unsigned lvl1 = RowFieldBegin(row1 + kRowLevelOff);
                const unsigned lvl2 = RowFieldBegin(row2 + kRowLevelOff);
                if (lvl1 != (unsigned)(ULONG_PTR)g_aiLevelW[0]) fail = 75;
                else if (lvl2 != (unsigned)(ULONG_PTR)g_aiLevelW[1]) fail = 75;
                else if (lvl0 == (unsigned)(ULONG_PTR)g_aiLevelW[0] ||
                         lvl0 == (unsigned)(ULONG_PTR)g_aiLevelW[1]) fail = 75;
                // THE SAME TWO FACTS ON THE PUBLISH THAT CARRIES THE ENGINE'S OWN DATA ROW, where
                // the host's place is that row and the companions are still rows 1-2: a case's log
                // must read the same way in both shapes, or a reader cannot compare two publishes.
                else {
                    SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                               kIdentBoth);
                    const int codeI2 = SynthRun(&plan, &rep);
                    Log("FILLCASE 26i2 step=provenance_data_row code=%d host_place=%d ai_row=[%s] "
                        "rowmap=[%s] host_row=%d", codeI2, rep.hostPlace, rep.aiRowMap, rep.rowmap,
                        rep.hostRow);
                    if (codeI2 != kVpOk) fail = 75;
                    else if (rep.hostPlace != 0 || rep.hostRow != 0) fail = 75;
                    else if (lstrcmpA(rep.aiRowMap, "1:0|2:1") != 0) fail = 75;
                    else if (!ContainsAscii(rep.rowmap, "data@0=")) fail = 75;
                    else if (!ContainsAscii(rep.rowmap, "empty@1=AI Companion 1")) fail = 75;
                }
            }
        }

        // ---- J. A PRESENTATION AIMED AT THE HOST'S OWN PLACE REFUSES BY NAME -------------------
        //         The shipped mapping cannot produce that state (the same resolution that names a
        //         row also decides whether it is a companion row), so the direction is driven
        //         through the rule's own seam - the module's idiom for a state the engine cannot
        //         produce (`g_formatTextIntact`, `g_siteResumeCheck`). What must hold: the whole
        //         update refuses, the branch names itself, NOT ONE writer call is made, NOT ONE
        //         formatter call is made (the rule is checked before the level text is asked for),
        //         and the synthetic engine is byte-identical.
        if (!fail) {
            g_kindBytes = 1u;
            g_aiRow = 1u;
            g_aiRowTargetCheck = &FakeAiRowTargetNotCompanion;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const unsigned wJ = g_synthWideCalls, nJ = g_synthNarrowCalls;
            const unsigned fJ = g_synthFormatCalls;
            const unsigned aJ = g_aiRowsWritten;
            const int codeJ = SynthRun(&plan, &rep);
            Log("FILLCASE 26j step=host_place code=%d why=%s filled=%u ai_rows=%u wide=%u narrow=%u "
                "format=%u diff=%u", codeJ, rep.why ? rep.why : "-", rep.filled, rep.aiRowsWritten,
                g_synthWideCalls - wJ, g_synthNarrowCalls - nJ, g_synthFormatCalls - fJ,
                DiffEnv().count);
            if (codeJ != kGuardScenarioRows) fail = 76;
            else if (lstrcmpA(rep.why, "ai_row_host_place") != 0) fail = 76;
            else if (rep.filled != 0u || rep.namesWritten != 0u || rep.imagesWritten != 0u)
                fail = 76;
            else if (plan.aiRows != 0u || plan.aiCells != 0u) fail = 76;
            else if (rep.aiRowsWritten != 0u || rep.aiCellWrites != 0u || rep.aiLevelWrites != 0u)
                fail = 76;
            else if (g_synthWideCalls != wJ || g_synthNarrowCalls != nJ) fail = 76;
            else if (g_synthFormatCalls != fJ) fail = 76;
            else if (g_aiRowsWritten != aJ) fail = 76;
            else if (DiffEnv().count != 0u) fail = 76;
            g_aiRowTargetCheck = &AiRowTargetIsCompanion;
        }
        // ---- K. the rule is the SHIPPED one again, and it accepts the healthy shape.
        if (!fail) {
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const int codeK = SynthRun(&plan, &rep);
            if (codeK != kVpOk || rep.aiRowsWritten != 2u) fail = 77;
        }

        // ---- N. Verify both neutral gear member selection directions.
        //
        //   N1/N2. Resolve the game-relative overlay in production and exercise the
        //   isolated fixture seam for present and absent overlay outcomes.
        if (!fail) {
            // ... and the seam DISARMED first, because N1 asks about the PRODUCTION path (the one
            // derived from the running image), which the armed seam would otherwise stand in for.
            DisarmGearProbe();
            char prodPath[MAX_PATH];
            prodPath[0] = '\0';
            const unsigned prodOk = GearOverlayPath(prodPath, sizeof(prodPath)) ? 1u : 0u;
            const unsigned nLen = (unsigned)lstrlenA(prodPath);
            const unsigned rLen = (unsigned)lstrlenA(kGearOverlayRel);
            const bool suffixOk = (prodOk != 0u) && nLen > rLen &&
                                  lstrcmpA(prodPath + (nLen - rLen), kGearOverlayRel) == 0;
            const bool absentNow = !GearOverlayPresent();
            Log("FILLCASE 26n step=gear_overlay_path probe_ok=%u suffix=%u absent=%u path=\"%s\"",
                prodOk, suffixOk ? 1u : 0u, absentNow ? 1u : 0u, prodPath);
            if (prodOk == 0u || !suffixOk) fail = 87;
            else if (!absentNow) fail = 87;          // this workspace has no such file by construction
            else if (!BuildGearProbeFixturePath()) fail = 87;
            else {
                g_gearProbeTestOn = true;
                if (g_aiRow != 1u) fail = 87;
                else if (GearOverlayPresent()) fail = 87;      // nothing written yet
                else if (!WriteGearProbeFixture(GearProbePathForTest(), "DDS stub - the probe asks about the\n"
                                                                "file's EXISTENCE, not its content\n"))
                    fail = 87;
                else if (!GearOverlayPresent()) fail = 88;
                else {
                    SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                               kIdentSentinels);
                    const int codeN = SynthRun(&plan, &rep);
                    char cellN[160];
                    RowNarrowAscii(row1 + kRowWargearBase + 3u * kRowWargearStride, cellN, sizeof(cellN));
                    Log("FILLCASE 26n1 step=overlay_present code=%d cells=%u gear_src=%s cell3=\"%s\"",
                        codeN, rep.aiCellWrites, rep.aiGearSrc, cellN);
                    if (codeN != kVpOk) fail = 88;
                    else if (rep.aiCellWrites != 2u * kWargearCells) fail = 88;
                    else if (lstrcmpA(rep.aiGearSrc, kGearSrcOverlay) != 0) fail = 88;
                    else if (lstrcmpA(cellN, kAiNeutralGearAsset) != 0) fail = 88;
                    else if (RowFieldBegin(row1 + kRowWargearBase + 3u * kRowWargearStride) !=
                             (unsigned)(ULONG_PTR)kAiNeutralGearAsset) fail = 88;
                    else {
                        DeleteFileA(GearProbePathForTest());
                        if (GearOverlayPresent()) fail = 89;
                        else {
                            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                                       kIdentSentinels);
                            const int codeN2 = SynthRun(&plan, &rep);
                            char cellN2[160];
                            RowNarrowAscii(row2 + kRowWargearBase + 6u * kRowWargearStride, cellN2,
                                           sizeof(cellN2));
                            Log("FILLCASE 26n2 step=overlay_absent code=%d cells=%u gear_src=%s "
                                "cell6=\"%s\"", codeN2, rep.aiCellWrites, rep.aiGearSrc, cellN2);
                            if (codeN2 != kVpOk) fail = 89;
                            else if (rep.aiCellWrites != 2u * kWargearCells) fail = 89;
                            else if (lstrcmpA(rep.aiGearSrc, kGearSrcFallback) != 0) fail = 89;
                            else if (lstrcmpA(cellN2, kAiNeutralGearFallback) != 0) fail = 89;
                            else if (RowFieldBegin(row2 + kRowWargearBase + 6u * kRowWargearStride) !=
                                     (unsigned)(ULONG_PTR)kAiNeutralGearFallback) fail = 89;
                            // ... and the file is RE-CREATED, because the cases after this one assert
                            // the SHIPPED art again: this case owns the probe's two directions, not
                            // the state the rest of the test runs in (the restore block removes the
                            // scratch file for good).
                            else if (!WriteGearProbeFixture(GearProbePathForTest(),
                                                    "DDS stub - re-armed for the cases that follow\n"))
                                fail = 89;
                        }
                    }
                }
            }
        }

        // ---- L. THE CONFIGURED AI_CUSTOM PORTRAIT (`aicustom`) --------------------------------
        // The mode's own lobby field (`PRODUCT_REQUIREMENTS.md` 15.1/17.3: "the configured concrete
        // vanilla hero/race portrait"), proved in BOTH directions on the synthetic engine, with the
        // rows' `+0x14` read back BY ADDRESS as well as by text:
        //
        // With the custom portrait disabled, both companions retain neutral art.
        // When enabled, a configured companion uses its roster art; preserve the
        // human row and refuse invalid roster indices or missing art without writes.
        if (!fail) {
            const char* const artC = lss::HeroPortrait(lss::HERO_CHAOS_SORCERER);   // companion 0's configured hero
            // The configuration BOTH sub-cases share: companion 0 is AI_CUSTOM with a hero, and
            // that hero is NOT one any host table would answer for (`chaos_sorcerer` has no entry
            // there at all), so the art below can only have come from the roster table.
            // ... AND ITS MATCH-SIDE KEY AGREES WITH IT (`ai1.hero=4`), which is the state the
            // coherence rule requires before any configured portrait is drawn at all: these cases
            // are about the DRAW, so they must carry the AGREEING pair. What a DISAGREEING pair
            // does is case 27i's own subject, below.
            g_aiRow = 1u;
            g_aiCustom = 0u;
            g_ai[0].customHero = 4;                  // `chaos_sorcerer`, the roster's index 4
            g_ai[0].customHeroSet = true;
            g_ai[0].customHeroSrc = "config_file_set";
            g_ai[0].heroId = 4;                      // `ai1.hero=4`: the SAME roster index
            g_ai[0].heroIdSet = true;
            g_ai[0].heroIdSaw = true;
            g_ai[0].heroIdSrc = "config_file_set";
            lstrcpynA(g_ai[0].heroIdRaw, "4", sizeof(g_ai[0].heroIdRaw));
            g_ai[1].customHero = kHostHeroNone;      // companion 1 is NOT configured
            g_ai[1].customHeroSet = false;
            g_ai[1].customHeroSrc = "config_key_missing";
            g_ai[1].heroId = kAiHeroIdUnset;
            g_ai[1].heroIdSet = false;
            g_ai[1].heroIdSaw = false;
            g_ai[1].heroIdSrc = "config_key_missing";
            g_ai[1].heroIdRaw[0] = '\0';
            // THE HOST'S OWN IDENTITY KNOWLEDGE IS CLEARED FIRST, exactly as case 26 opens: the
            // sentinel rows this case builds carry an identity NOBODY captured, so "the host's place
            // did not move" is a measurement of THIS case's writes rather than of an earlier case's
            // capture being re-applied onto it.
            g_identKnown = false;
            g_identTextValid = false;
            g_identIntsValid = false;
            g_adaptedHostPlace = false;
            g_portraitValid = false; g_portraitChars = 0; g_portrait[0] = '\0';
            g_portraitSrc = "none";
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            // ---- the key OFF, mirrored -------------------------------------------------
            // The host row's own identity fields are SNAPSHOTTED before the update, so "the
            // AI_CUSTOM key wrote nothing on the human row" is a comparison against this publish's
            // own bytes rather than against an assumption about what they were.
            RowFieldImage offLevel0b, offCell0b[kWargearCells];
            SnapshotStrWords(row0 + kRowLevelOff, &offLevel0b);
            for (unsigned k = 0; k < kWargearCells; ++k)
                SnapshotStrWords(row0 + kRowWargearBase + k * kRowWargearStride, &offCell0b[k]);
            const unsigned wL1 = g_synthWideCalls, nL1 = g_synthNarrowCalls;
            const int codeL1 = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            const unsigned wideOff = g_synthWideCalls - wL1, narrowOff = g_synthNarrowCalls - nL1;
            // THE ROWS ARE READ BACK AS TEXT, the way every case in this test does it: the value
            // the field CARRIES is what the engine would draw, and it is what the module's own
            // writer was handed.
            char offArt1[160], offArt2[160];
            RowNarrowAscii(row1 + kRowImageOff, offArt1, sizeof(offArt1));
            RowNarrowAscii(row2 + kRowImageOff, offArt2, sizeof(offArt2));
            Log("FILLCASE 27a step=aicustom_off code=%d writes=%u refused=%u art1=\"%s\" art2=\"%s\" "
                "narrow=%u wide=%u names=%u images=%u cells=%u lbl1=%s lbl2=%s lvl0=%u cell0=%u",
                codeL1, rep.aiCustomWrites, rep.aiCustomRefused, offArt1, offArt2,
                narrowOff, wideOff, rep.namesWritten, rep.imagesWritten,
                rep.aiCellWrites, rep.imageRow[1], rep.imageRow[2],
                RowHasImage(row0 + kRowLevelOff, offLevel0b) ? 1u : 0u,
                RowHasImage(row0 + kRowWargearBase + 6u * kRowWargearStride, offCell0b[6]) ? 1u : 0u);
            if (codeL1 != kVpOk) fail = 78;
            else if (kAiCustomDefault != 0u || g_aiCustom != 0u) fail = 78;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 0u) fail = 78;
            // With the key off, both companion rows retain the neutral avatar and the
            // host fields remain untouched. Enabling it for the same publish adds only
            // the configured hero-art writer call.
            else if (!PortraitIsNeutral(offArt1)) fail = 78;
            else if (!PortraitIsNeutral(offArt2)) fail = 78;
            else if (lstrcmpA(offArt1, lss::HeroPortrait(lss::HERO_CHAOS_SORCERER)) == 0) fail = 78;
            else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = 78;
            else if (lstrcmpA(rep.imageRow[2], "table") != 0) fail = 78;
            else if (!RowHasImage(row0 + kRowLevelOff, offLevel0b)) fail = 78;
            else if (!RowHasImage(row0 + kRowWargearBase + 6u * kRowWargearStride, offCell0b[6]))
                fail = 78;
            // ---- the key ON, everything else identical ----------------------------------
            else {
                g_aiCustom = 1u;
                g_aiCustomSet = true;
                g_aiCustomSrc = "config_file_on";
                char art1[160], art2[160];
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                const unsigned nL2 = g_synthNarrowCalls, wL2 = g_synthWideCalls;
                const int codeL2 = SynthRun(&plan, &rep);
                VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                const unsigned wideOn = g_synthWideCalls - wL2, narrowOn = g_synthNarrowCalls - nL2;
                RowNarrowAscii(row1 + kRowImageOff, art1, sizeof(art1));
                RowNarrowAscii(row2 + kRowImageOff, art2, sizeof(art2));
                Log("FILLCASE 27b step=aicustom_on code=%d writes=%u refused=%u "
                    "image_row=[%s|%s|%s] art1=\"%s\" art2=\"%s\" why=[%s|%s] narrow=%u wide=%u "
                    "off_narrow=%u off_wide=%u",
                    codeL2, rep.aiCustomWrites, rep.aiCustomRefused,
                    rep.imageRow[0], rep.imageRow[1], rep.imageRow[2], art1, art2,
                    rep.aiCustomWhy[0], rep.aiCustomWhy[1], narrowOn, wideOn,
                    narrowOff, wideOff);
                if (codeL2 != kVpOk) fail = 79;
                else if (rep.aiCustomWrites != 1u || rep.aiCustomRefused != 0u) fail = 79;
                // THE CONFIGURED PORTRAIT IS THE ROSTER TABLE'S OWN VALUE, by TEXT and by ADDRESS:
                // a build that reached into the host's table would draw a different member (the
                // host's `sorceror` art is `hero_xs_csm_sorceror` - the same characters, which is
                // exactly why the ADDRESS below is asserted too), and a build that formatted a
                // second string with the same characters is caught by it as well.
                else if (lstrcmpA(art1, artC) != 0) fail = 79;
                else if (lstrcmpA(rep.imageRow[1], kAiCustomArtKind) != 0) fail = 79;
                else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom") != 0) fail = 79;
                // ... the UNCONFIGURED companion keeps the ONE neutral avatar, and says so: a
                // companion with no configured hero is not a refusal, it is the AI_RANDOM row this
                // module already shipped - and it must not silently borrow the configured one's art.
                else if (!PortraitIsNeutral(art2)) fail = 79;
                else if (lstrcmpA(rep.imageRow[2], "table") != 0) fail = 79;
                // ... THE HUMAN ROW IS BYTE-IDENTICAL, all 0xB8 of it, with a companion fully
                // configured: the configured portrait cannot reach it, and neither can anything else.
                else {
                    // THE HUMAN ROW TAKES NOTHING OF THE COMPANION'S, and this is asserted from THE
                    // PLAN and the REPORT rather than from a byte sweep, because those are the
                    // module's own statements about what it will write:
                    //   * the host's own published place carries NO portrait this update - the plan's
                    //     per-row `fillImage` is false and its label is the `empty` one, and the
                    //     report says so on the same row;
                    //   * and the host's place is NOT one of the rows the configured portrait was
                    //     resolved for: exactly ONE row has `ai_custom` as its source, and it is not
                    //     that one.
                    // (The row's NAME is another feature's write and is asserted by its own cases:
                    // the host's place always takes the engine's own remembered name.)
                    const unsigned hp = (rep.hostPlace >= 0) ? (unsigned)rep.hostPlace : 3u;
                    unsigned customRows = 0u, customRow = 3u;
                    for (unsigned i = 0; i < plan.rowCeiling; ++i) {
                        if (lstrcmpA(plan.row[i].imgSrcKind, "ai_custom") != 0) continue;
                        ++customRows;
                        customRow = i;
                    }
                    if (lstrcmpA(art1, art2) == 0) fail = 79;
                    else if (hp >= plan.rowCeiling) fail = 79;
                    else if (plan.row[hp].fillImage) fail = 79;
                    else if (lstrcmpA(rep.imageRow[hp], "empty") != 0) fail = 79;
                    else if (customRows != 1u) fail = 79;
                    else if (customRow == hp) fail = 79;
                    else if (plan.row[hp].hostArt) fail = 79;
                    // THE TWO RUNS COST THE SAME NUMBER OF WRITER CALLS, and that is the property:
                    // turning the configured portrait on REPLACES the neutral avatar on the
                    // configured companion's row rather than adding a write of its own - one more
                    // portrait call would mean a second portrait field, and one more wide call would
                    // mean a text this feature has no business writing.
                    else if (narrowOn != narrowOff) fail = 80;
                    else if (wideOn != wideOff) fail = 80;
                    // ... and that ONE call is the configured portrait itself: the plan's own label
                    // for the row says so, and the AI_RANDOM presentation's counters are unchanged
                    // (both companions still got their level and their seven cells).
                    else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 80;
                    else if (rep.aiCellWrites != 2u * kWargearCells) fail = 80;
                    else if (!AllChangesInsidePlannedSpans(true, true)) fail = 80;
                }
                if (fail == 79) {
                    Log("FILLCASE 27b3 step=blame code=%d writes=%u refused=%u art1eq=%u art2neutral=%u "
                        "lbl1=%s lbl2=%s why0=%s same1=%u same2=%u",
                        codeL2, rep.aiCustomWrites, rep.aiCustomRefused,
                        (unsigned)(lstrcmpA(art1, artC) == 0),
                        (unsigned)(PortraitIsNeutral(art2) ? 1 : 0),
                        rep.imageRow[1], rep.imageRow[2], rep.aiCustomWhy[0],
                        (unsigned)(lstrcmpA(rep.imageRow[1], kAiCustomArtKind) == 0),
                        (unsigned)(lstrcmpA(rep.aiCustomWhy[0], "ai_custom") == 0));
                }
            }
        }
        // ... and the SAME two facts on the publish that carries the engine's own DATA row, where
        // the host's place IS that row: its 0xB8 bytes must still be identical, and the configured
        // companion still takes its own art.
        if (!fail) {
            SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentBoth);
            unsigned char hostBefore[kRowStride];
            for (unsigned i = 0; i < kRowStride; ++i)
                hostBefore[i] = ((const unsigned char*)&g_env.rows[0])[i];
            const int codeL3 = SynthRun(&plan, &rep);
            char artD[160];
            RowNarrowAscii(row1 + kRowImageOff, artD, sizeof(artD));
            bool sameHost = true;
            for (unsigned i = 0; i < kRowStride; ++i)
                if (((const unsigned char*)&g_env.rows[0])[i] != hostBefore[i]) sameHost = false;
            Log("FILLCASE 27c step=aicustom_data_row code=%d writes=%u art1=\"%s\" host_same=%u",
                codeL3, rep.aiCustomWrites, artD, sameHost ? 1u : 0u);
            if (codeL3 != kVpOk) fail = 81;
            else if (rep.aiCustomWrites != 1u) fail = 81;
            else if (lstrcmpA(artD, lss::HeroPortrait(lss::HERO_CHAOS_SORCERER)) != 0) fail = 81;
            else if (!sameHost) fail = 81;      // the engine's own DATA row, all 0xB8 of it
        }
        // ---- an index OUTSIDE the roster refuses BY NAME and writes nothing ----------------
        if (!fail) {
            g_ai[0].customHero = (int)kAiCustomHeroCount;      // one past the last steerable hero
            g_ai[0].customHeroSet = true;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const unsigned nL4 = g_synthNarrowCalls;
            const int codeL4 = SynthRun(&plan, &rep);
            char art4[160];
            RowNarrowAscii(row1 + kRowImageOff, art4, sizeof(art4));
            Log("FILLCASE 27d step=not_steerable code=%d writes=%u refused=%u why=[%s|%s] "
                "art1=\"%s\" narrow=%u lbl1=%s neutral=%u",
                codeL4, rep.aiCustomWrites, rep.aiCustomRefused,
                rep.aiCustomWhy[0], rep.aiCustomWhy[1], art4, g_synthNarrowCalls - nL4,
                rep.imageRow[1], (unsigned)(PortraitIsNeutral(art4) ? 1 : 0));
            if (codeL4 != kVpOk) fail = 82;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 82;
            else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom_hero_not_steerable") != 0) fail = 82;
            // ... the row keeps the NEUTRAL avatar the tracked table gave it, and the writer
            // arithmetic is the AI_RANDOM presentation's own: a refused portrait is not a write.
            else if (!PortraitIsNeutral(art4)) fail = 82;
            else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = 82;
        }
        // Missing portrait art leaves the companion's neutral avatar in place.
        if (!fail) {
            const unsigned hero = lss::HERO_CHAOS_SORCERER;
            const int savedMissingHero = g_synthMissingAiHeroPortrait;
            g_synthMissingAiHeroPortrait = static_cast<int>(hero);
            g_ai[0].customHero = static_cast<int>(hero);
            g_ai[0].customHeroSet = true;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const unsigned nL5 = g_synthNarrowCalls;
            const int codeL5 = SynthRun(&plan, &rep);
            char art5[160];
            RowNarrowAscii(row1 + kRowImageOff, art5, sizeof(art5));
            g_synthMissingAiHeroPortrait = savedMissingHero;
            const bool artRestored = AiCustomHeroPath(static_cast<int>(hero)) == lss::HeroPortrait(hero);
            Log("FILLCASE 27e step=no_art code=%d writes=%u refused=%u why0=%s art1=\"%s\" "
                "restored=%u narrow=%u", codeL5, rep.aiCustomWrites, rep.aiCustomRefused,
                rep.aiCustomWhy[0], art5,
                artRestored ? 1u : 0u,
                g_synthNarrowCalls - nL5);
            if (codeL5 != kVpOk) fail = 83;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 83;
            else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom_hero_no_art") != 0) fail = 83;
            else if (!PortraitIsNeutral(art5)) fail = 83;
            else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = 83;
            else if (!artRestored) fail = 83;
        }
        // Configured companion tokens resolve through the mission roster, including
        // shared names; host-only names must not resolve as companion heroes.
        if (!fail) {
            const char* const hostOnly[5] = {
                "warlock", "spyder", "sm_fcommander", "ork_warboss", "tyranid_lictor",
            };
            bool splitOk = true;
            for (unsigned i = 0; i < kAiCustomHeroCount; ++i)
                if (AiCustomHeroByName(lss::HeroToken(i)) != static_cast<int>(i)) splitOk = false;
            for (unsigned i = 0; i < 5u; ++i) {
                if (AiCustomHeroByName(hostOnly[i]) != kHostHeroNone) splitOk = false;
                if (!AiCustomHeroIsHostOnly(hostOnly[i])) splitOk = false;
            }
            if (AiCustomHeroIsHostOnly("farseer") || AiCustomHeroIsHostOnly("ig_commander"))
                splitOk = false;
            if (AiCustomHeroByName(kHostHeroNoneToken) != kHostHeroNone) splitOk = false;
            Log("FILLCASE 27f step=namespace split_ok=%u roster=%u host_only=%u table_why=%s",
                splitOk ? 1u : 0u, kAiCustomHeroCount, 5u,
                AiCustomHeroTableWhy() ? AiCustomHeroTableWhy() : "(ok)");
            if (!splitOk) fail = 84;
            else if (AiCustomHeroTableWhy() != 0) fail = 85;
        }
        // Draw configured portrait art only when the lobby token and match roster ID
        // agree on the engine index; otherwise refuse and retain the neutral avatar.
        //
        //         THE ANCHOR PAIR comes first, in one block, because the property is ARITHMETIC:
        //           L7a the two keys AGREE -> the configured art is drawn (the state `5f25a54`
        //               shipped, unchanged);
        //           L7b the companion is UNCONFIGURED -> nothing configured is drawn, and its
        //               writer cost is recorded as `n_plain`/`w_plain`.
        //         Every refusal below must cost EXACTLY `n_plain`/`w_plain` narrow/wide writer
        //         calls - i.e. an unconfigured row's own cost, not one call more - which is what
        //         makes "no writer call is made for the configured art" a measurement of THIS CPU
        //         rather than a reading of the source.
        if (!fail) {
            const char* const artC = lss::HeroPortrait(lss::HERO_CHAOS_SORCERER);   // companion 0's configured hero
            unsigned nPlain = 0u, wPlain = 0u, nAgree = 0u, wAgree = 0u;
            // ---- L7a: both keys concrete and EQUAL - the agreeing case ----------------------
            g_ai[0].customHero = 4;
            g_ai[0].customHeroSet = true;
            g_ai[0].customHeroSrc = "config_file_set";
            g_ai[0].heroId = 4;
            g_ai[0].heroIdSet = true;
            g_ai[0].heroIdSaw = true;
            g_ai[0].heroIdSrc = "config_file_set";
            g_ai[1].customHero = kHostHeroNone;
            g_ai[1].customHeroSet = false;
            g_ai[1].customHeroSrc = "config_key_missing";
            g_ai[1].heroId = kAiHeroIdUnset;
            g_ai[1].heroIdSet = false;
            g_ai[1].heroIdSaw = false;
            g_ai[1].heroIdSrc = "config_key_missing";
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            {
                const unsigned n0 = g_synthNarrowCalls, w0 = g_synthWideCalls;
                const int codeL7 = SynthRun(&plan, &rep);
                nAgree = g_synthNarrowCalls - n0;
                wAgree = g_synthWideCalls - w0;
                char art7[160], id7[64];
                RowNarrowAscii(row1 + kRowImageOff, art7, sizeof(art7));
                AiHeroIdLogText(0u, id7, sizeof(id7));
                Log("FILLCASE 27g step=coherent code=%d writes=%u refused=%u why=[%s|%s] "
                    "art1=\"%s\" lbl1=%s narrow=%u wide=%u rows=%u levels=%u cells=%u "
                    "hero1=%s idx1=%d id1=%s",
                    codeL7, rep.aiCustomWrites, rep.aiCustomRefused,
                    rep.aiCustomWhy[0], rep.aiCustomWhy[1], art7, rep.imageRow[1],
                    nAgree, wAgree, rep.aiRowsWritten, rep.aiLevelWrites, rep.aiCellWrites,
                    AiCustomHeroToken(g_ai[0].customHero), g_ai[0].customHero, id7);
                if (codeL7 != kVpOk) fail = 86;
                else if (rep.aiCustomWrites != 1u || rep.aiCustomRefused != 0u) fail = 86;
                else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom") != 0) fail = 86;
                else if (lstrcmpA(art7, artC) != 0) fail = 86;
                else if (lstrcmpA(rep.imageRow[1], "ai_custom") != 0) fail = 86;
                // ... and the AI_RANDOM presentation beside it is untouched: the level and the
                //     seven cells still land on both companion rows (the refusal rule below must
                //     never be the reason a row loses its level or its cells).
                else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 86;
                else if (rep.aiCellWrites != 2u * kWargearCells) fail = 86;
            }
            // ---- L7b: the SAME publish with the companion UNCONFIGURED - the anchor --------
            if (!fail) {
                g_ai[0].customHero = kHostHeroNone;
                g_ai[0].customHeroSet = false;
                g_ai[0].customHeroSrc = "config_key_missing";
                g_ai[0].heroId = 3;                 // a concrete id with NO token beside it
                g_ai[0].heroIdSet = true;
                g_ai[0].heroIdSaw = true;
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                const unsigned n0 = g_synthNarrowCalls, w0 = g_synthWideCalls;
                const int codeB = SynthRun(&plan, &rep);
                nPlain = g_synthNarrowCalls - n0;
                wPlain = g_synthWideCalls - w0;
                char artB[160];
                RowNarrowAscii(row1 + kRowImageOff, artB, sizeof(artB));
                Log("FILLCASE 27h step=unconfigured_control code=%d writes=%u refused=%u why=[%s|%s] "
                    "neutral=%u narrow=%u wide=%u rows=%u levels=%u cells=%u",
                    codeB, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                    rep.aiCustomWhy[1], (unsigned)(PortraitIsNeutral(artB) ? 1 : 0),
                    nPlain, wPlain, rep.aiRowsWritten, rep.aiLevelWrites, rep.aiCellWrites);
                if (codeB != kVpOk) fail = 86;
                else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 0u) fail = 86;
                // THE SCOPE OF THE WHOLE RULE: a companion with NO configured hero makes no
                // promise, so a concrete `ai<N>.hero` beside it is NOT a refusal - and this
                // control is what every refusal below is measured against.
                else if (lstrcmpA(rep.aiCustomWhy[0], "drawable") != 0) fail = 86;
                else if (!PortraitIsNeutral(artB)) fail = 86;
                else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 86;
                else if (rep.aiCellWrites != 2u * kWargearCells) fail = 86;
                else if (nPlain != nAgree || wPlain != wAgree) fail = 86;
                // ... and the token is restored for the refusal cases below
                g_ai[0].customHero = 4;
                g_ai[0].customHeroSet = true;
                g_ai[0].customHeroSrc = "config_file_set";
            }
            // ---- L7c: THE KEY OFF, WITH A DISAGREEING PAIR - the other direction of the whole
            //         slice. `aicustom=0` is the compiled default and the state every measured
            //         armed case ran in, so it must be exactly what it was: the module may not
            //         consult the rule, may not count a refusal, and may not move a byte. This is
            //         the direction that makes "no new refusal with the key off" a measurement.
            if (!fail) {
                const unsigned savedCustom = g_aiCustom;
                const bool savedCustomSet = g_aiCustomSet;
                g_aiCustom = 0u;
                g_aiCustomSet = false;
                g_ai[0].heroId = 3;                 // a CONFLICT with the token's index 4
                g_ai[0].heroIdSet = true;
                g_ai[0].heroIdSaw = true;
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                const unsigned n0 = g_synthNarrowCalls, w0 = g_synthWideCalls;
                const int codeO = SynthRun(&plan, &rep);
                const unsigned nO = g_synthNarrowCalls - n0, wO = g_synthWideCalls - w0;
                char artO[160];
                RowNarrowAscii(row1 + kRowImageOff, artO, sizeof(artO));
                Log("FILLCASE 27l step=aicustom_off_conflict code=%d writes=%u refused=%u why=[%s|%s] "
                    "neutral=%u narrow=%u wide=%u rows=%u levels=%u cells=%u aicustom=%u",
                    codeO, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                    rep.aiCustomWhy[1], (unsigned)(PortraitIsNeutral(artO) ? 1 : 0),
                    nO, wO, rep.aiRowsWritten, rep.aiLevelWrites, rep.aiCellWrites, g_aiCustom);
                if (codeO != kVpOk) fail = 86;
                else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 0u) fail = 86;
                else if (lstrcmpA(rep.aiCustomWhy[0], "drawable") != 0) fail = 86;
                else if (!PortraitIsNeutral(artO)) fail = 86;
                // ... the cost is the CLASHING run's own (the neutral avatar that was going to be
                //     written anyway): with the key off the rule is not consulted at all, so this
                //     is the same arithmetic the refusal cases show - reached without a refusal.
                else if (nO != nPlain || wO != wPlain) fail = 86;
                else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 86;
                else if (rep.aiCellWrites != 2u * kWargearCells) fail = 86;
                // ... and the shipped key and record are restored for the cases below
                g_aiCustom = savedCustom;
                g_aiCustomSet = savedCustomSet;
                g_ai[0].heroId = 4;
                g_ai[0].heroIdSet = true;
                g_ai[0].heroIdSaw = true;
            }
            // Each refusal names the disagreement, performs no writes, and retains the
            // neutral avatar without a configured-art writer call.
            struct AiCoherenceCase {
                const char* step; const char* want; const char* raw; int id; bool idSet; bool idSaw;
                unsigned reason;    // the 1-based index in `kAiCustomRefusals`
                unsigned verdict;   // the self-test's own fail code
            };
            const AiCoherenceCase cc[] = {
                { "conflict",        "ai_custom_hero_conflict",   "3",   3,                true,  true,
                  kAiCustomReasonConflict,  87u },
                { "auto",            "ai_custom_hero_auto",       "auto", kAiHeroIdAuto,   true,  true,
                  kAiCustomReasonAuto,      88u },
                { "none",            "ai_custom_hero_unset",      "none", kAiHeroIdUnset,  true,  true,
                  kAiCustomReasonUnset,     89u },
                { "key_absent",      "ai_custom_hero_unset",      "",     kAiHeroIdUnset,  false, false,
                  kAiCustomReasonUnset,     89u },
                { "id_out_of_range", "ai_custom_hero_id_invalid", "8",    kAiHeroIdInvalid, false, true,
                  kAiCustomReasonIdInvalid, 90u },
            };
            for (unsigned i = 0; i < sizeof(cc) / sizeof(cc[0]) && !fail; ++i) {
                g_ai[0].heroId = cc[i].id;
                g_ai[0].heroIdSet = cc[i].idSet;
                g_ai[0].heroIdSaw = cc[i].idSaw;
                g_ai[0].heroIdSrc = cc[i].idSet ? "config_file_set" : "config_malformed";
                lstrcpynA(g_ai[0].heroIdRaw, cc[i].raw, sizeof(g_ai[0].heroIdRaw));
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                const unsigned n0 = g_synthNarrowCalls, w0 = g_synthWideCalls;
                const int codeC = SynthRun(&plan, &rep);
                const unsigned nC = g_synthNarrowCalls - n0, wC = g_synthWideCalls - w0;
                char artC1[160], idText[64];
                RowNarrowAscii(row1 + kRowImageOff, artC1, sizeof(artC1));
                AiHeroIdLogText(0u, idText, sizeof(idText));
                Log("FILLCASE 27i step=%s code=%d writes=%u refused=%u why=[%s|%s] id=%s idx=%d "
                    "neutral=%u lbl1=%s narrow=%u wide=%u rows=%u levels=%u cells=%u "
                    "reason=%u host_place=%d",
                    cc[i].step, codeC, rep.aiCustomWrites, rep.aiCustomRefused,
                    rep.aiCustomWhy[0], rep.aiCustomWhy[1], idText, g_ai[0].customHero,
                    (unsigned)(PortraitIsNeutral(artC1) ? 1 : 0), rep.imageRow[1],
                    nC, wC, rep.aiRowsWritten, rep.aiLevelWrites, rep.aiCellWrites,
                    plan.row[1].companion >= 0 ? plan.row[1].aiCustomReason : 0u, rep.hostPlace);
                if (codeC != kVpOk) fail = cc[i].verdict;
                else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = cc[i].verdict;
                else if (lstrcmpA(rep.aiCustomWhy[0], cc[i].want) != 0) fail = cc[i].verdict;
                // THE ROW KEEPS THE NEUTRAL AVATAR, and that is what "nothing is drawn" means
                // here: the tracked table's own value stays, the configured art is NOT written,
                // and the FILL line still names the row's provenance `table`.
                else if (!PortraitIsNeutral(artC1)) fail = cc[i].verdict;
                else if (lstrcmpA(rep.imageRow[1], "table") != 0) fail = cc[i].verdict;
                else if (lstrcmpA(artC1, artC) == 0) fail = cc[i].verdict;
                // ... NOT ONE WRITER CALL FOR THE CONFIGURED ART: the row costs exactly what an
                //     unconfigured row costs (the anchor), so a refusal writes neither the
                //     portrait nor anything else new.
                else if (nC != nPlain || wC != wPlain) fail = cc[i].verdict;
                // ... AND THE airow PRESENTATION IS UNAFFECTED: both companions still take the
                //     persisted level and all seven neutral cells - a refused PORTRAIT may not
                //     cost a row its level or its gear.
                else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = cc[i].verdict;
                else if (rep.aiCellWrites != 2u * kWargearCells) fail = cc[i].verdict;
                // ... and the plan's own per-row reason is the 1-based index of that name, so the
                //     report and the plan cannot say different things.
                else if (plan.row[1].companion >= 0 &&
                         plan.row[1].aiCustomReason != cc[i].reason)
                    fail = cc[i].verdict;
                else if (rep.hostPlace != 0) fail = cc[i].verdict;
            }
            // The same refusal preserves every byte of the engine data row.
            if (!fail) {
                g_ai[0].heroId = 3;
                g_ai[0].heroIdSet = true;
                g_ai[0].heroIdSaw = true;
                SynthBuild(kindData, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentBoth);
                unsigned char hostBefore[kRowStride];
                for (unsigned j = 0; j < kRowStride; ++j)
                    hostBefore[j] = ((const unsigned char*)&g_env.rows[0])[j];
                const unsigned n0 = g_synthNarrowCalls;
                const int codeD = SynthRun(&plan, &rep);
                char artD[160];
                RowNarrowAscii(row1 + kRowImageOff, artD, sizeof(artD));
                bool sameHost = true;
                for (unsigned j = 0; j < kRowStride; ++j)
                    if (((const unsigned char*)&g_env.rows[0])[j] != hostBefore[j]) sameHost = false;
                Log("FILLCASE 27j step=coherent_data_row code=%d writes=%u refused=%u why0=%s "
                    "art1=\"%s\" host_same=%u narrow=%u host_place=%d",
                    codeD, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0], artD,
                    sameHost ? 1u : 0u, g_synthNarrowCalls - n0, rep.hostPlace);
                if (codeD != kVpOk) fail = 91;
                else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 91;
                else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom_hero_conflict") != 0) fail = 91;
                else if (!PortraitIsNeutral(artD)) fail = 91;
                else if (!sameHost) fail = 91;      // the engine's own DATA row, all 0xB8 of it
            }
            // Equal concrete keys accept configured art after the refusal cases.
            if (!fail) {
                g_ai[0].heroId = 4;
                g_ai[0].heroIdSet = true;
                g_ai[0].heroIdSaw = true;
                g_ai[0].heroIdSrc = "config_file_set";
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                const int codeE = SynthRun(&plan, &rep);
                char artE[160];
                RowNarrowAscii(row1 + kRowImageOff, artE, sizeof(artE));
                Log("FILLCASE 27k step=coherent_again code=%d writes=%u refused=%u why0=%s "
                    "art1=\"%s\" lbl1=%s", codeE, rep.aiCustomWrites, rep.aiCustomRefused,
                    rep.aiCustomWhy[0], artE, rep.imageRow[1]);
                if (codeE != kVpOk) fail = 92;
                else if (rep.aiCustomWrites != 1u || rep.aiCustomRefused != 0u) fail = 92;
                else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom") != 0) fail = 92;
                else if (lstrcmpA(artE, artC) != 0) fail = 92;
            }
        }
        // ... and the configuration this case set is put back: the key, its source and the two
        // records (the wholesale `g_ai[]` restore at the end of this test covers the last part).
        g_aiCustom = kAiCustomDefault;
        g_aiCustomSet = false;
        g_aiCustomSrc = "unset";
    }

    // ---- M. Verify per-slot kind parsing, classification and refusal behavior.
    if (!fail) {
        const unsigned row0 = EnvRow(0);
        const unsigned row1 = EnvRow(1);
        const unsigned row2 = EnvRow(2);
        const unsigned kindAll[3] = { 0u, 0u, 0u };
        const char* const artC = lss::HeroPortrait(lss::HERO_CHAOS_SORCERER);   // roster index 4, slot 0's hero
        g_identKnown = false;
        g_identTextValid = false;
        g_identIntsValid = false;
        g_adaptedHostPlace = false;
        g_portraitValid = false; g_portraitChars = 0; g_portrait[0] = '\0';
        g_portraitSrc = "none";
        g_kindBytes = 1u;
        g_aiRow = 1u;
        // THE COMMON SETUP: slot 0 declares AI_CUSTOM with the concrete identity the coherence pair
        // requires (`chaos_sorcerer`, roster 4, `ai1.hero=4`), slot 1 declares AI_RANDOM and carries
        // its own persisted level. Both levels are set so "the other slot still got its level" is a
        // measurement in every sub-case below.
        g_aiCustom = 1u; g_aiCustomSet = true; g_aiCustomSrc = "config_file_on";
        g_ai[0].kind = kAiKindCustom; g_ai[0].kindSaw = true; g_ai[0].kindSrc = "config_file_set";
        g_ai[0].customHero = 4; g_ai[0].customHeroSet = true; g_ai[0].customHeroSrc = "config_file_set";
        g_ai[0].heroId = 4; g_ai[0].heroIdSet = true; g_ai[0].heroIdSaw = true;
        g_ai[0].heroIdSrc = "config_file_set";
        g_ai[0].level = 7u; g_ai[0].levelSet = true; g_ai[0].levelSrc = "config_file_set";
        g_ai[1].kind = kAiKindRandom; g_ai[1].kindSaw = true; g_ai[1].kindSrc = "config_file_set";
        g_ai[1].customHero = kHostHeroNone; g_ai[1].customHeroSet = false;
        g_ai[1].customHeroSrc = "config_key_missing";
        g_ai[1].heroId = kAiHeroIdUnset; g_ai[1].heroIdSet = false; g_ai[1].heroIdSaw = false;
        g_ai[1].heroIdSrc = "config_key_missing";
        g_ai[1].level = 20u; g_ai[1].levelSet = true; g_ai[1].levelSrc = "config_file_set";

        // ---- M1: composition (a) - AI_CUSTOM beside AI_RANDOM, both honoured ----------------
        SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
        char m1art1[160], m1art2[160];
        const unsigned wM1 = g_synthWideCalls, nM1 = g_synthNarrowCalls;
        const int codeM1 = SynthRun(&plan, &rep);
        VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
        RowNarrowAscii(row1 + kRowImageOff, m1art1, sizeof(m1art1));
        RowNarrowAscii(row2 + kRowImageOff, m1art2, sizeof(m1art2));
        Log("FILLCASE 28a step=mixed code=%d writes=%u refused=%u why=[%s|%s] art1=\"%s\" art2=\"%s\" "
            "levels=%u cells=%u narrow=%u wide=%u",
            codeM1, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0], rep.aiCustomWhy[1],
            m1art1, m1art2, rep.aiLevelWrites, rep.aiCellWrites,
            g_synthNarrowCalls - nM1, g_synthWideCalls - wM1);
        if (codeM1 != kVpOk) fail = 93;
        else if (rep.aiCustomWrites != 1u || rep.aiCustomRefused != 0u) fail = 93;
        else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom") != 0) fail = 93;
        // the row that took the portrait is SLOT 0's, by text and by ADDRESS
        else if (lstrcmpA(m1art1, artC) != 0) fail = 93;
        else if (RowFieldBegin(row1 + kRowImageOff) != (unsigned)(ULONG_PTR)artC) fail = 93;
        // ... and the OTHER slot is the neutral AI_RANDOM row, with its own level written
        else if (!PortraitIsNeutral(m1art2)) fail = 93;
        else if (lstrcmpA(m1art2, artC) == 0) fail = 93;
        else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 93;
        // ... and NOT ONE of the two rows carries the other's art (the mixed case's whole hazard)
        else if (lstrcmpA(m1art1, m1art2) == 0) fail = 93;

        // ---- M2: the SAME declaration with the enabler OFF ----------------------------------
        if (!fail) {
            g_aiCustom = 0u; g_aiCustomSet = false; g_aiCustomSrc = "config_key_missing";
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            char m2art1[160], m2art2[160];
            const int codeM2 = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            RowNarrowAscii(row1 + kRowImageOff, m2art1, sizeof(m2art1));
            RowNarrowAscii(row2 + kRowImageOff, m2art2, sizeof(m2art2));
            Log("FILLCASE 28b step=enabler_off code=%d writes=%u refused=%u why=[%s|%s] "
                "art1=\"%s\" art2=\"%s\" levels=%u cells=%u kind1=%s",
                codeM2, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                rep.aiCustomWhy[1], m2art1, m2art2, rep.aiLevelWrites, rep.aiCellWrites,
                AiKindToken(AiEffectiveKind(0u)));
            if (codeM2 != kVpOk) fail = 94;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 94;
            else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom_enabler_off") != 0) fail = 94;
            // THE DECLARATION IS KEPT: the enabler gates the DRAW, never the mode
            else if (AiEffectiveKind(0u) != kAiKindCustom) fail = 94;
            else if (!PortraitIsNeutral(m2art1)) fail = 94;
            // The other slot remains untouched by this slot's refusal.
            else if (!PortraitIsNeutral(m2art2)) fail = 94;
            else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 94;
            g_aiCustom = 1u; g_aiCustomSet = true; g_aiCustomSrc = "config_file_on";
        }

        // ---- M3: nothing to show (no token, and a token the PARSER refused) ------------------
        if (!fail) {
            g_ai[0].customHero = kHostHeroNone; g_ai[0].customHeroSet = false;
            g_ai[0].customHeroSrc = "config_key_missing";
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            char m3art1[160];
            const int codeM3 = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            RowNarrowAscii(row1 + kRowImageOff, m3art1, sizeof(m3art1));
            Log("FILLCASE 28c step=custom_no_hero code=%d writes=%u refused=%u why=[%s|%s] art1=\"%s\" "
                "kind1=%s levels=%u",
                codeM3, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                rep.aiCustomWhy[1], m3art1, AiKindToken(AiEffectiveKind(0u)), rep.aiLevelWrites);
            if (codeM3 != kVpOk) fail = 95;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 95;
            else if (lstrcmpA(rep.aiCustomWhy[0], "config_kind_custom_no_hero") != 0) fail = 95;
            else if (!PortraitIsNeutral(m3art1)) fail = 95;
            else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 95;
            // ... and a token the PARSER refused (`config_not_steerable`) leaves the record in the
            //     SAME shape - and the slot is STILL a declared AI_CUSTOM, never an un-declared one.
            g_ai[0].customHero = kHostHeroNone; g_ai[0].customHeroSet = false;
            g_ai[0].customHeroSrc = kAiHeroNotSteerableWhy;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const int codeM3b = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            Log("FILLCASE 28c2 step=refused_token code=%d writes=%u refused=%u why0=%s kind1=%s",
                codeM3b, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                AiKindToken(AiEffectiveKind(0u)));
            if (codeM3b != kVpOk) fail = 95;
            else if (rep.aiCustomRefused != 1u) fail = 95;
            else if (lstrcmpA(rep.aiCustomWhy[0], "config_kind_custom_no_hero") != 0) fail = 95;
            else if (AiEffectiveKind(0u) != kAiKindCustom) fail = 95;
        }

        // ---- M4: the two CONTRADICTIONS, each with its own name -----------------------------
        if (!fail) {
            // (a) the slot declares AI_RANDOM beside a concrete token it may not promise
            g_ai[0].customHero = 4; g_ai[0].customHeroSet = true;
            g_ai[0].customHeroSrc = "config_file_set";
            g_ai[0].kind = kAiKindRandom;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            char m4art1[160];
            const int codeM4 = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            RowNarrowAscii(row1 + kRowImageOff, m4art1, sizeof(m4art1));
            Log("FILLCASE 28d step=random_conflict code=%d writes=%u refused=%u why=[%s|%s] art1=\"%s\" "
                "levels=%u cells=%u", codeM4, rep.aiCustomWrites, rep.aiCustomRefused,
                rep.aiCustomWhy[0], rep.aiCustomWhy[1], m4art1, rep.aiLevelWrites, rep.aiCellWrites);
            if (codeM4 != kVpOk) fail = 96;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 96;
            else if (lstrcmpA(rep.aiCustomWhy[0], "config_kind_key_conflict") != 0) fail = 96;
            else if (!PortraitIsNeutral(m4art1)) fail = 96;
            // ... the slot KEEPS its declared kind and still takes the AI_RANDOM presentation
            else if (AiEffectiveKind(0u) != kAiKindRandom) fail = 96;
            else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 96;
            else if (rep.aiCellWrites != 2u * kWargearCells) fail = 96;
            // (b) a declared AI_CUSTOM whose token and match id DISAGREE: the coherence rule's own
            //     name, under the new gate, with the neutral avatar left in place
            g_ai[0].kind = kAiKindCustom;
            g_ai[0].heroId = 3;                       // ... roster 3, while the token is roster 4
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const int codeM4b = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            RowNarrowAscii(row1 + kRowImageOff, m4art1, sizeof(m4art1));
            Log("FILLCASE 28d2 step=custom_conflict code=%d writes=%u refused=%u why0=%s art1=\"%s\" "
                "id1=%d", codeM4b, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                m4art1, g_ai[0].heroId);
            if (codeM4b != kVpOk) fail = 96;
            else if (rep.aiCustomWrites != 0u || rep.aiCustomRefused != 1u) fail = 96;
            else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom_hero_conflict") != 0) fail = 96;
            else if (!PortraitIsNeutral(m4art1)) fail = 96;
            g_ai[0].heroId = 4;
        }

        // ---- M5. OPEN/HUMAN rows retain native presentation while eligible
        //          companion rows remain independent; invalid kinds still refuse.
        if (!fail) {
            // The three rows' WHOLE `kRowStride` bytes: "this row was not written" is a comparison
            // against the publish THIS update was handed, the kind pair included. The snapshot is
            // taken after each `SynthBuild` (and after any fixture patch) and before its run, so it
            // is this sub-case's own input rather than the previous one's output.
            static unsigned char m5before[3][kRowStride];
            char m5n1[80], m5n2[80], m5art1[160], m5art2[160];
            unsigned m5moved[3];

            // ---- S1: `OPEN` beside `AI_RANDOM` -----------------------------------------------
            if (!fail) {
                g_ai[0].kind = kAiKindOpen; g_ai[0].kindSaw = true;
                g_ai[0].kindSrc = "config_file_set";
                g_ai[1].kind = kAiKindRandom; g_ai[1].kindSaw = true;
                g_ai[1].kindSrc = "config_file_set";
                g_ai[1].customHero = kHostHeroNone; g_ai[1].customHeroSet = false;
                g_ai[1].customHeroSrc = "config_key_missing";
                g_ai[1].heroId = kAiHeroIdUnset; g_ai[1].heroIdSet = false;
                g_ai[1].heroIdSaw = false; g_ai[1].heroIdSrc = "config_key_missing";
                g_ai[1].level = 20u; g_ai[1].levelSet = true; g_ai[1].levelSrc = "config_file_set";
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                for (unsigned r = 0; r < 3u; ++r)
                    for (unsigned b = 0; b < kRowStride; ++b)
                        m5before[r][b] =
                            ((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b];
                const unsigned wS1 = g_synthWideCalls, nS1 = g_synthNarrowCalls;
                const unsigned fS1 = g_synthFormatCalls;
                const int codeS1 = SynthRun(&plan, &rep);
                VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                for (unsigned r = 0; r < 3u; ++r) {
                    m5moved[r] = 0u;
                    for (unsigned b = 0; b < kRowStride; ++b)
                        if (((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b] !=
                            m5before[r][b]) ++m5moved[r];
                }
                RowNameAscii(row1, m5n1, sizeof(m5n1));
                RowNameAscii(row2, m5n2, sizeof(m5n2));
                RowNarrowAscii(row2 + kRowImageOff, m5art2, sizeof(m5art2));
                Log("FILLCASE 28e step=skip_open code=%d why=%s filled=%u names=%u kinds=%u "
                    "ai_rows=%u levels=%u cells=%u skips=%u skip_map=[%s] row1=\"%s\" b30=%u b31=%u "
                    "moved=[%u|%u|%u] row2=\"%s\" art2_neutral=%u wide=%u narrow=%u fmt=%u",
                    codeS1, rep.why ? rep.why : "-", rep.filled, rep.namesWritten, rep.kindWritten,
                    rep.aiRowsWritten, rep.aiLevelWrites, rep.aiCellWrites, rep.aiSkips,
                    rep.aiSkipMap, m5n1,
                    ((const unsigned char*)(ULONG_PTR)row1)[kRowByte30Off],
                    ((const unsigned char*)(ULONG_PTR)row1)[kRowByte31Off],
                    m5moved[0], m5moved[1], m5moved[2], m5n2, PortraitIsNeutral(m5art2) ? 1u : 0u,
                    g_synthWideCalls - wS1, g_synthNarrowCalls - nS1, g_synthFormatCalls - fS1);
                if (codeS1 != kVpOk) fail = 99;
                // THE SKIPPED ROW IS WHAT THE ENGINE PUBLISHED, byte for byte ...
                else if (m5moved[1] != 0u) fail = 99;
                else if (lstrcmpA(m5n1, "Invite Friend?") != 0) fail = 99;
                // The engine empty kind pair preserves its native isInvite presentation.
                else if (((const unsigned char*)(ULONG_PTR)row1)[kRowByte30Off] !=
                         (unsigned char)kEmptyRowByte30) fail = 99;
                else if (((const unsigned char*)(ULONG_PTR)row1)[kRowByte31Off] !=
                         (unsigned char)kEmptyRowByte31) fail = 99;
                // ... and the OTHER slot still filled, from ITS OWN entry, level and cells included
                else if (lstrcmpA(m5n2, "AI Companion 2") != 0) fail = 99;
                else if (!PortraitIsNeutral(m5art2)) fail = 99;
                else if (rep.aiRowsWritten != 1u || rep.aiLevelWrites != 1u) fail = 99;
                else if (rep.aiCellWrites != kWargearCells) fail = 99;
                else if (rep.filled != 2u || rep.namesWritten != 2u || rep.kindWritten != 2u)
                    fail = 99;
                // ... and the skip is REPORTED, by count and by the slot and kind that caused it
                else if (rep.aiSkips != 1u || lstrcmpA(rep.aiSkipMap, "1:0:OPEN") != 0) fail = 99;
                // ... and the WRITER COST is the skipped row's absence: three wide calls (the
                // host's name, the AI row's name and its level), eight narrow ones (its portrait
                // and its seven cells), ONE formatter call - never two
                else if (g_synthWideCalls - wS1 != 3u || g_synthNarrowCalls - nS1 != 8u) fail = 99;
                else if (g_synthFormatCalls - fS1 != 1u) fail = 99;
            }

            // ---- S2: `HUMAN` beside `AI_RANDOM`, on a row that IS a real player's -------------
            if (!fail) {
                g_ai[0].kind = kAiKindHuman; g_ai[0].kindSaw = true;
                g_ai[0].kindSrc = "config_file_set";
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                // Give the human row distinct name, portrait, and identity sentinels; every
                // field must remain unchanged by companion presentation.
                PutHumanRow(row1);
                for (unsigned r = 0; r < 3u; ++r)
                    for (unsigned b = 0; b < kRowStride; ++b)
                        m5before[r][b] =
                            ((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b];
                const unsigned wS2 = g_synthWideCalls, nS2 = g_synthNarrowCalls;
                const unsigned fS2 = g_synthFormatCalls;
                const int codeS2 = SynthRun(&plan, &rep);
                VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                for (unsigned r = 0; r < 3u; ++r) {
                    m5moved[r] = 0u;
                    for (unsigned b = 0; b < kRowStride; ++b)
                        if (((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b] !=
                            m5before[r][b]) ++m5moved[r];
                }
                RowNameAscii(row1, m5n1, sizeof(m5n1));
                RowNameAscii(row2, m5n2, sizeof(m5n2));
                RowNarrowAscii(row1 + kRowImageOff, m5art1, sizeof(m5art1));
                Log("FILLCASE 28f step=skip_human code=%d why=%s filled=%u ai_rows=%u skips=%u "
                    "skip_map=[%s] row1=\"%s\" art1=\"%s\" moved=[%u|%u|%u] row2=\"%s\" "
                    "wide=%u narrow=%u fmt=%u",
                    codeS2, rep.why ? rep.why : "-", rep.filled, rep.aiRowsWritten, rep.aiSkips,
                    rep.aiSkipMap, m5n1, m5art1, m5moved[0], m5moved[1], m5moved[2], m5n2,
                    g_synthWideCalls - wS2, g_synthNarrowCalls - nS2, g_synthFormatCalls - fS2);
                if (codeS2 != kVpOk) fail = 100;
                // NOT ONE BYTE of the real player's row ...
                else if (m5moved[1] != 0u) fail = 100;
                // ... and every value read back is STILL HIS: his name (by text and by the buffer
                // the field points at) and his own hero art, which is neither the neutral avatar
                // nor any configured companion's portrait
                else if (lstrcmpA(m5n1, kHumanRowName) != 0) fail = 100;
                else if (lstrcmpA(m5art1, kHumanRowArt) != 0) fail = 100;
                else if (PortraitIsNeutral(m5art1)) fail = 100;
                else if (lstrcmpA(m5art1, artC) == 0) fail = 100;
                else if (RowNameBegin(row1) != (unsigned)(ULONG_PTR)g_humanName) fail = 100;
                else if (RowImageBegin(row1) != (unsigned)(ULONG_PTR)g_humanArt) fail = 100;
                // ... and the skip names HIM, not a companion, and the other row still filled
                else if (rep.aiSkips != 1u || lstrcmpA(rep.aiSkipMap, "1:0:HUMAN") != 0) fail = 100;
                else if (rep.aiRowsWritten != 1u || lstrcmpA(m5n2, "AI Companion 2") != 0) fail = 100;
                else if (g_synthWideCalls - wS2 != 3u || g_synthNarrowCalls - nS2 != 8u) fail = 100;
                else if (g_synthFormatCalls - fS2 != 1u) fail = 100;
            }

            // ---- S3: TRUE SOLO - `OPEN` + `OPEN` ---------------------------------------------
            if (!fail) {
                g_ai[0].kind = kAiKindOpen; g_ai[0].kindSaw = true;
                g_ai[1].kind = kAiKindOpen; g_ai[1].kindSaw = true;
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                for (unsigned r = 0; r < 3u; ++r)
                    for (unsigned b = 0; b < kRowStride; ++b)
                        m5before[r][b] =
                            ((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b];
                const unsigned wS3 = g_synthWideCalls, nS3 = g_synthNarrowCalls;
                const unsigned fS3 = g_synthFormatCalls;
                const int codeS3 = SynthRun(&plan, &rep);
                VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                for (unsigned r = 0; r < 3u; ++r) {
                    m5moved[r] = 0u;
                    for (unsigned b = 0; b < kRowStride; ++b)
                        if (((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b] !=
                            m5before[r][b]) ++m5moved[r];
                }
                Log("FILLCASE 28g step=skip_solo code=%d why=%s filled=%u names=%u kinds=%u "
                    "ai_rows=%u levels=%u cells=%u skips=%u skip_map=[%s] moved=[%u|%u|%u] "
                    "wide=%u narrow=%u fmt=%u host_write=%u",
                    codeS3, rep.why ? rep.why : "-", rep.filled, rep.namesWritten, rep.kindWritten,
                    rep.aiRowsWritten, rep.aiLevelWrites, rep.aiCellWrites, rep.aiSkips,
                    rep.aiSkipMap, m5moved[0], m5moved[1], m5moved[2],
                    g_synthWideCalls - wS3, g_synthNarrowCalls - nS3, g_synthFormatCalls - fS3,
                    rep.aiHostPlaceWrites);
                if (codeS3 != kVpOk) fail = 101;
                // NEITHER COMPANION ROW MOVED - not its name, not its portrait, not a cell, not
                // its kind pair ...
                else if (m5moved[1] != 0u || m5moved[2] != 0u) fail = 101;
                else if (rep.aiRowsWritten != 0u || rep.aiLevelWrites != 0u ||
                         rep.aiCellWrites != 0u) fail = 101;
                // ... and the ONLY writer call this whole update makes is the HOST's own row-0
                // name: no portrait writer, no cell writer, and the formatter is never called -
                // the two companion rows cost it nothing at all
                else if (g_synthWideCalls - wS3 != 1u || g_synthNarrowCalls != nS3) fail = 101;
                else if (g_synthFormatCalls != fS3) fail = 101;
                else if (rep.aiSkips != 2u || lstrcmpA(rep.aiSkipMap, "1:0:OPEN|2:1:OPEN") != 0)
                    fail = 101;
                // ... while the HOST's own published place is still the host's: the adapter names
                // row 0 from the engine's own DATA row and never invents one (`filled=1`, one name
                // written, one kind pair), and that row is not a companion's
                else if (rep.filled != 1u || rep.namesWritten != 1u || rep.kindWritten != 1u)
                    fail = 101;
                else if (lstrcmpA(rep.rowName[0], g_hostNameA) != 0) fail = 101;
                else if (rep.aiHostPlaceWrites != 0u) fail = 101;
            }

            // ---- S4: `AI_CUSTOM` beside `OPEN` - composition (c) ------------------------------
            if (!fail) {
                g_ai[0].kind = kAiKindCustom; g_ai[0].kindSaw = true;
                g_ai[0].kindSrc = "config_file_set";
                g_ai[0].customHero = 4; g_ai[0].customHeroSet = true;
                g_ai[0].customHeroSrc = "config_file_set";
                g_ai[0].heroId = 4; g_ai[0].heroIdSet = true; g_ai[0].heroIdSaw = true;
                g_ai[0].heroIdSrc = "config_file_set";
                g_ai[1].kind = kAiKindOpen; g_ai[1].kindSaw = true;
                g_ai[1].kindSrc = "config_file_set";
                SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                           kIdentSentinels);
                for (unsigned r = 0; r < 3u; ++r)
                    for (unsigned b = 0; b < kRowStride; ++b)
                        m5before[r][b] =
                            ((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b];
                const unsigned wS4 = g_synthWideCalls, nS4 = g_synthNarrowCalls;
                const unsigned fS4 = g_synthFormatCalls;
                const int codeS4 = SynthRun(&plan, &rep);
                VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                for (unsigned r = 0; r < 3u; ++r) {
                    m5moved[r] = 0u;
                    for (unsigned b = 0; b < kRowStride; ++b)
                        if (((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b] !=
                            m5before[r][b]) ++m5moved[r];
                }
                RowNarrowAscii(row1 + kRowImageOff, m5art1, sizeof(m5art1));
                RowNameAscii(row1, m5n1, sizeof(m5n1));
                Log("FILLCASE 28h step=custom_open code=%d why=%s writes=%u refused=%u skips=%u "
                    "skip_map=[%s] row1=\"%s\" art1=\"%s\" moved=[%u|%u|%u] ai_rows=%u "
                    "wide=%u narrow=%u fmt=%u",
                    codeS4, rep.why ? rep.why : "-", rep.aiCustomWrites, rep.aiCustomRefused,
                    rep.aiSkips, rep.aiSkipMap, m5n1, m5art1, m5moved[0], m5moved[1], m5moved[2],
                    rep.aiRowsWritten, g_synthWideCalls - wS4, g_synthNarrowCalls - nS4,
                    g_synthFormatCalls - fS4);
                if (codeS4 != kVpOk) fail = 102;
                // the CONFIGURED portrait, by text and by ADDRESS, on slot 0's own row
                else if (lstrcmpA(m5art1, artC) != 0) fail = 102;
                else if (RowFieldBegin(row1 + kRowImageOff) != (unsigned)(ULONG_PTR)artC) fail = 102;
                else if (rep.aiCustomWrites != 1u || rep.aiCustomRefused != 0u) fail = 102;
                else if (rep.aiRowsWritten != 1u || rep.aiLevelWrites != 1u) fail = 102;
                // ... and the OPEN row is byte-identical, with the skip naming it
                else if (m5moved[2] != 0u) fail = 102;
                else if (rep.aiSkips != 1u || lstrcmpA(rep.aiSkipMap, "2:1:OPEN") != 0) fail = 102;
                else if (g_synthWideCalls - wS4 != 3u || g_synthNarrowCalls - nS4 != 8u) fail = 102;
                else if (g_synthFormatCalls - fS4 != 1u) fail = 102;
            }

            // ---- S5: THE THREE INERT STATES STILL REFUSE THE WHOLE UPDATE --------------------
            // The widening's own CONTROL: `OPEN` and `HUMAN` are real declarations and are skipped,
            // an UNREADABLE one is not a mode at all - so it keeps the whole-update refusal under
            // its own parse name, names the slot that declared it, and moves not one byte.
            if (!fail) {
                struct AiKindRefuseCase {
                    const char* step; int k1; int k2; const char* why; unsigned slot;
                };
                const AiKindRefuseCase rf[] = {
                    { "unknown",  kAiKindInertUnknown, kAiKindRandom, "config_kind_unknown", 0u },
                    { "solo_word", kAiKindInertSolo, kAiKindRandom, "config_kind_not_slot", 0u },
                    { "malformed", kAiKindInertMalformed, kAiKindRandom, "config_malformed", 0u },
                    // The refusal names the slot with the unreadable declaration, not its peer.
                    { "other_inert", kAiKindCustom, kAiKindInertUnknown, "config_kind_unknown", 1u },
                };
                for (unsigned i = 0; i < sizeof(rf) / sizeof(rf[0]) && !fail; ++i) {
                    // ... the HEALTHY slot is re-armed for every row, so a pass cannot ride on the
                    // previous row's state: slot 0 is the fully configured AI_CUSTOM of M1.
                    g_ai[0].kind = kAiKindCustom; g_ai[0].kindSaw = true;
                    g_ai[0].kindSrc = "config_file_set";
                    g_ai[0].customHero = 4; g_ai[0].customHeroSet = true;
                    g_ai[0].customHeroSrc = "config_file_set";
                    g_ai[0].heroId = 4; g_ai[0].heroIdSet = true; g_ai[0].heroIdSaw = true;
                    g_ai[0].heroIdSrc = "config_file_set";
                    g_ai[1].kind = kAiKindRandom; g_ai[1].kindSaw = true;
                    g_ai[1].kindSrc = "config_file_set";
                    g_ai[0].kind = rf[i].k1;            // ... and then the case's own declaration
                    g_ai[1].kind = rf[i].k2;
                    SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer,
                               kIdentSentinels);
                    for (unsigned r = 0; r < 3u; ++r)
                        for (unsigned b = 0; b < kRowStride; ++b)
                            m5before[r][b] =
                                ((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b];
                    const unsigned wS5 = g_synthWideCalls, nS5 = g_synthNarrowCalls;
                    const unsigned fS5 = g_synthFormatCalls;
                    const int codeS5 = SynthRun(&plan, &rep);
                    VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                    unsigned movedAll = 0u;
                    for (unsigned r = 0; r < 3u; ++r)
                        for (unsigned b = 0; b < kRowStride; ++b)
                            if (((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b] !=
                                m5before[r][b]) ++movedAll;
                    Log("FILLCASE 28i step=%s code=%d why=%s src_row=%u guard=%s moved_bytes=%u "
                        "wide=%u narrow=%u fmt=%u skips=%u kind1=%s kind2=%s (nothing was written)",
                        rf[i].step, codeS5, rep.why ? rep.why : "-", rep.srcRow, GuardName(codeS5),
                        movedAll, g_synthWideCalls - wS5, g_synthNarrowCalls - nS5,
                        g_synthFormatCalls - fS5, rep.aiSkips,
                        AiKindToken(AiEffectiveKind(0u)), AiKindToken(AiEffectiveKind(1u)));
                    if (codeS5 == kVpOk) fail = 103;
                    else if (rep.why == 0 || lstrcmpA(rep.why, rf[i].why) != 0) fail = 103;
                    else if (rep.srcRow != rf[i].slot) fail = 103;
                    else if (codeS5 != kGuardScenarioRows) fail = 103;
                    else if (movedAll != 0u) fail = 103;
                    else if (g_synthWideCalls != wS5 || g_synthNarrowCalls != nS5) fail = 103;
                    else if (g_synthFormatCalls != fS5) fail = 103;
                    // ... and an INERT slot is NOT a skip: nothing was left alone, because the
                    // update never got as far as a row
                    else if (rep.aiSkips != 0u) fail = 103;
                }
            }

            // ---- S6: A DECLARED SKIP BESIDE A STRUCTURAL FAULT: THE GUARDS STILL FIRE ---------
            // The other half of "fail-closed stays": a real `OPEN` declaration does NOT buy an
            // update a way past the structural guards. Each fault below is driven BESIDE that
            // declaration and must still refuse BY NAME, with the numbers it refused on, and still
            // write nothing at all.
            if (!fail) {
                struct AiFaultCase {
                    const char* step; const char* why; unsigned kindBytes; unsigned slotCount;
                    unsigned badKind31; unsigned emptyRows; unsigned guard;
                };
                const AiFaultCase faults[] = {
                    // three EMPTY rows with the adapter OFF: the empty-row ceiling is the tracked
                    // table again, so a row count the table cannot map refuses by name
                    { "rows_over", "empty_rows_over_table", 0u, kSlotCountMax, 0u, 3u,
                      kGuardScenarioRows },
                    // a row whose `+0x31` is neither of the engine's two kinds
                    { "row_kind", "row_kind_unknown", 1u, kSlotCountMax, 7u, 2u,
                      kGuardRangeChecked },
                    // a slot table whose count is not the engine's own eight
                    { "slot_count", "slot_count", 1u, 3u, 0u, 3u, kGuardScenarioRows },
                };
                for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]) && !fail; ++i) {
                    g_ai[0].kind = kAiKindOpen; g_ai[0].kindSaw = true;   // a REAL declaration ...
                    g_ai[0].kindSrc = "config_file_set";
                    g_ai[1].kind = kAiKindRandom; g_ai[1].kindSaw = true;
                    g_ai[1].kindSrc = "config_file_set";
                    const unsigned savedKindBytesS6 = g_kindBytes;
                    g_kindBytes = faults[i].kindBytes;
                    SynthBuild(kindAll, 3u, faults[i].slotCount, kLayersEmpty, kTypesAllComputer,
                               kIdentSentinels);
                    if (faults[i].badKind31 != 0u)
                        PutU8(row2 + kRowByte31Off, static_cast<unsigned char>(faults[i].badKind31));
                    for (unsigned r = 0; r < 3u; ++r)
                        for (unsigned b = 0; b < kRowStride; ++b)
                            m5before[r][b] =
                                ((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b];
                    const unsigned wS6 = g_synthWideCalls, nS6 = g_synthNarrowCalls;
                    const unsigned fS6 = g_synthFormatCalls;
                    const int codeS6 = SynthRun(&plan, &rep);
                    VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
                    unsigned movedAll = 0u;
                    for (unsigned r = 0; r < 3u; ++r)
                        for (unsigned b = 0; b < kRowStride; ++b)
                            if (((const unsigned char*)(ULONG_PTR)(row0 + r * kRowStride))[b] !=
                                m5before[r][b]) ++movedAll;
                    Log("FILLCASE 28j step=%s code=%d why=%s guard=%s rows=%u data=%u empty=%u "
                        "moved_bytes=%u wide=%u narrow=%u fmt=%u skips=%u kindbytes=%u "
                        "(nothing was written)",
                        faults[i].step, codeS6, rep.why ? rep.why : "-", GuardName(codeS6),
                        rep.rows, rep.dataRows, rep.emptyRows, movedAll,
                        g_synthWideCalls - wS6, g_synthNarrowCalls - nS6,
                        g_synthFormatCalls - fS6, rep.aiSkips, g_kindBytes);
                    if (codeS6 == kVpOk) fail = 104;
                    else if (rep.why == 0 || lstrcmpA(rep.why, faults[i].why) != 0) fail = 104;
                    else if (codeS6 != (int)faults[i].guard) fail = 104;
                    // ... the NUMBERS it refused on are still reported ...
                    else if (rep.rows != 3u) fail = 104;
                    else if (rep.emptyRows != faults[i].emptyRows) fail = 104;
                    // ... and not one byte, not one writer call, not one formatter call ...
                    else if (movedAll != 0u) fail = 104;
                    else if (g_synthWideCalls != wS6 || g_synthNarrowCalls != nS6) fail = 104;
                    else if (g_synthFormatCalls != fS6) fail = 104;
                    // ... and a refused update skipped NOTHING: the declaration never reached a row
                    else if (rep.aiSkips != 0u) fail = 104;
                    g_kindBytes = savedKindBytesS6;
                }
            }

            // ... and THE HEALTHY PAIR STILL FILLS afterwards: the skip and the refusals are per
            // update and leave no state behind that would silence the next one.
            g_ai[0].kind = kAiKindCustom; g_ai[0].kindSaw = true;
            g_ai[1].kind = kAiKindRandom; g_ai[1].kindSaw = true;
            g_ai[0].customHero = 4; g_ai[0].customHeroSet = true;
            g_ai[0].heroId = 4; g_ai[0].heroIdSet = true; g_ai[0].heroIdSaw = true;
            SynthBuild(kindAll, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
            const int codeM5b = SynthRun(&plan, &rep);
            VpObserve(&g_synthWideCalls, &g_synthNarrowCalls, &g_env);
            Log("FILLCASE 28k step=healthy_again code=%d writes=%u refused=%u why0=%s levels=%u "
                "skips=%u skip_map=[%s]",
                codeM5b, rep.aiCustomWrites, rep.aiCustomRefused, rep.aiCustomWhy[0],
                rep.aiLevelWrites, rep.aiSkips, rep.aiSkipMap);
            if (codeM5b != kVpOk) fail = 98;
            else if (rep.aiCustomWrites != 1u || rep.aiCustomRefused != 0u) fail = 98;
            else if (lstrcmpA(rep.aiCustomWhy[0], "ai_custom") != 0) fail = 98;
            else if (rep.aiRowsWritten != 2u || rep.aiLevelWrites != 2u) fail = 98;
            // ... and no skip is reported when NO slot declared one: the shipped path is unchanged
            else if (rep.aiSkips != 0u || rep.aiSkipMap[0] != '\0') fail = 98;
        }
        // ... and the kind configuration this case set is put back WITH the enabler: the wholesale
        // `g_ai[]` restore at the end of this test covers the records, these two the globals.
        g_aiCustom = kAiCustomDefault;
        g_aiCustomSet = false;
        g_aiCustomSrc = "unset";
        g_aiRow = kAiRowDefault;
        g_aiRowSet = false;
        g_aiRowSrc = "unset";
    }

    // A nonlocal session refuses the fill before planning or writing. Exercise
    // nonlocal, unreadable, and local session shapes and restore the seam.
    if (!fail) {
        const unsigned kindAllG[3] = { 0u, 0u, 0u };
        SynthBuild(kindAllG, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        char reason[64];

        // (a) the measured LOCAL shape still fills: this guard cannot stand the module down where it
        //     must act (every other case in this test has already relied on that, and this states it)
        SetSessionForTest(0);
        const unsigned zeroG = g_sessionShapeZero;
        VpPlan pG; VpReport rG;
        const int codeG = SynthRun(&pG, &rG);
        Log("FILLCASE 28L step=local_shape code=%d why=%s filled=%u session_zero=%u held=%u",
            codeG, rG.why ? rG.why : "-", rG.filled, g_sessionShapeZero, g_sessionShapeHeld);
        if (codeG != kVpOk) fail = 105;
        else if (rG.filled == 0u) fail = 105;
        else if (g_sessionShapeZero != zeroG + 1u) fail = 105;

        // (b) A FORMED SESSION: not one byte, not one writer call, one NAMED refusal
        SetSessionForTest(3);
        const unsigned heldG = g_sessionShapeHeld, nzG = g_sessionShapeNotZero;
        const unsigned wG = g_synthWideCalls, nG = g_synthNarrowCalls;
        SynthBuild(kindAllG, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        VpPlan pG2; VpReport rG2;
        const int codeG2 = SynthRun(&pG2, &rG2);
        reason[0] = '\0';
        lstrcpynA(reason, rG2.why ? rG2.why : "-", sizeof(reason));
        Log("FILLCASE 28L step=session_formed code=%d guard=%s why=%s filled=%u data=%u empty=%u "
            "wide=%u narrow=%u held=%u",
            codeG2, GuardName(codeG2), reason, rG2.filled, rG2.dataRows, rG2.emptyRows,
            g_synthWideCalls - wG, g_synthNarrowCalls - nG, g_sessionShapeHeld);
        if (codeG2 != kGuardSessionNotZero) fail = 106;
        else if (lstrcmpA(reason, "session_count_not_zero") != 0) fail = 106;
        else if (rG2.filled != 0u) fail = 106;
        else if (g_synthWideCalls != wG || g_synthNarrowCalls != nG) fail = 106;
        else if (g_sessionShapeHeld != heldG + 1u || g_sessionShapeNotZero != nzG + 1u) fail = 106;
        // ... and the refusal did NOT name the roster guard: this is the stand-down's own decision,
        // not an accident of roster guard seeing a party
        else if (GuardName(codeG2) != 0 && lstrcmpA(GuardName(codeG2), "session_count_not_zero") != 0)
            fail = 106;

        // (c) AN UNREADABLE SESSION: unknown is a refusal, never an assumed local shape
        SetSessionForTest(-1);
        const unsigned unG = g_sessionShapeUnreadable, heldG2 = g_sessionShapeHeld;
        const unsigned wG2 = g_synthWideCalls, nG2 = g_synthNarrowCalls;
        SynthBuild(kindAllG, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        VpPlan pG3; VpReport rG3;
        const int codeG3 = SynthRun(&pG3, &rG3);
        Log("FILLCASE 28L step=session_unreadable code=%d guard=%s why=%s filled=%u wide=%u "
            "narrow=%u", codeG3, GuardName(codeG3), rG3.why ? rG3.why : "-", rG3.filled,
            g_synthWideCalls - wG2, g_synthNarrowCalls - nG2);
        if (codeG3 != kGuardSessionUnreadable) fail = 107;
        else if (rG3.filled != 0u) fail = 107;
        else if (g_synthWideCalls != wG2 || g_synthNarrowCalls != nG2) fail = 107;
        else if (g_sessionShapeUnreadable != unG + 1u || g_sessionShapeHeld != heldG2 + 1u) fail = 107;

        // ... and the two refusal NAMES are the family's own (a rename fails here by name)
        if (!fail) {
            if (lstrcmpA(GuardName(kGuardSessionUnreadable), "session_count_unreadable") != 0 ||
                lstrcmpA(GuardName(kGuardSessionNotZero), "session_count_not_zero") != 0) fail = 108;
            else if (kSessionTableCountOffset != kSessionTableBaseOffset + 8u ||
                     kShapeSessionCount != 0u || kSessionGlobalVa != 0x01335030u ||
                     kSessionMatchInternalOff != 0x1908u) fail = 108;
        }

        // (d) and the LOCAL shape is back for whatever runs next
        SetSessionForTest(0);
        SynthBuild(kindAllG, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        VpPlan pG4; VpReport rG4;
        const int codeG4 = SynthRun(&pG4, &rG4);
        Log("FILLCASE 28L step=local_again code=%d filled=%u", codeG4, rG4.filled);
        if (codeG4 != kVpOk || rG4.filled == 0u) fail = 109;
    }

    // ---- restore every seam and every module state this test touched ----------
    g_rootReader = savedRoot;
    g_gmReader = savedGm;
    g_wideTarget = savedWide;
    g_narrowTarget = savedNarrow;
    g_shaChecked = savedShaChecked; g_shaOk = savedShaOk;
    g_siteVerified = savedSite; g_inFill = savedInFill;
    g_histBaselineSet = savedHistSet; g_histBaseline = savedHist;
    g_portraitValid = savedPortraitValid; g_portraitChars = savedPortraitChars;
    g_portraitSrc = savedPortraitSrc;
    g_kindBytes = savedKindBytes;
    for (unsigned i = 0; i <= kMaxPortraitChars; ++i) g_portrait[i] = savedPortrait[i];
    g_synthReenter = savedReenter;
    g_identTextValid = savedIdentText; g_identIntsValid = savedIdentInts;
    g_identLevelUnits = savedIdentLevelUnits; g_identSrcRow = savedIdentSrcRow;
    g_identGemChars = savedIdentGem; g_identBadgeChars = savedIdentBadge;
    g_identWord2C = savedIdentWord2C; g_identWordA0 = savedIdentWordA0;
    for (unsigned k = 0; k < kWargearCells; ++k) g_identCellChars[k] = savedIdentCells[k];
    g_adaptedHostPlace = savedAdaptedHostPlace;
    g_identKnown = savedIdentKnown;
    g_hostHero = savedHostHeroIndex;
    // Restore the session seam.
    g_sessionGlobalVa = savedSessionVa;
    // ... and the `airow` presentation's own state (case 26's key, formatter seams and records).
    g_aiRow = savedAiRow;    g_aiRowSet = savedAiRowSet;
    g_aiRowSrc = savedAiRowSrc;
    // ... and the gear probe's own seam, its scratch file included (case N armed and disarmed it).
    DisarmGearProbe();
    g_gearProbeTestOn = savedGearOn;
    for (unsigned i = 0; i < MAX_PATH; ++i) g_gearProbeTestPath[i] = savedGearPath[i];
    g_aiCustom = savedAiCustom;  g_aiCustomSet = savedAiCustomSet;
    g_aiCustomSrc = savedAiCustomSrc;
    g_aiLevelNoSource = savedAiLevelNoSource;
    for (unsigned c = 0; c < kCompanionRows; ++c) g_ai[c] = savedAiState[c];
    g_formatText = savedFormatText;
    g_formatTextIntact = savedFormatIntact;
    g_aiRowTargetCheck = savedAiRowTargetCheck;

    if (fail) {
        Log("FILLSELFTEST detail=%u (1=no synthetic page, 2=the empty-row bound, 3=writer counts, "
            "4=name readback, 5=wrote outside the planned spans, 6=data-row case, 7=portrait "
            "capture, 8=the data row was touched, 9=image readback, 10=the capture did not "
            "survive, 11=G1 image_sha256, 12=G2 site_signature, 13=G7 latch, 14=G7 nested fill, "
            "15=G3 vector_count, 16=G9 row_bound, 17=G8 unmapped rows, 18=G10 partial write, "
            "19=G10 read-only span, 20=G4 roster_counts, 21=G5 scenario_rows (the row map and the "
            "census), 22=G5 unreadable root, 23=G6 invariant, 24=G6 histogram, 25=no-frame, "
            "26=the ORDER rule (a data row wrote, or row k did not take name k), 27=+0x0C/+0x2C/"
            "+0x30/+0x31 were touched, 28=the thunk convention, 29=G4 no empty row, "
            "30=the slot table changed the outcome (it must not), "
            "31=the decoy descriptor at [frame+0x0C] was read, 32=the derived descriptor, "
            "33=cap < end, 34=the kindbytes switch, 35=a data row got kind bytes, "
            "36=an unknown row kind moved G10, 37=the measured one-data-row mapping, "
            "38=the mapping is not positional, 39=the adapter's all-placeholder publish, "
            "40=the identity re-apply ran (or the plan flags) with NO capture, "
            "41=an uncaptured identity moved the writer counters, "
            "42=an uncaptured identity field was NOT left alone, "
            "43=an uncaptured identity update wrote outside its spans, "
            "44=the identity capture off the DATA row, 45=the capture changed the writer counts, "
            "46=the DATA row's own bytes moved, 47=the identity re-apply's plan or counts, "
            "48=the re-apply's writer counts, 49=the re-applied value, its row or its cell, "
            "50=+0x0C or another row's identity field moved, "
            "51=the re-apply wrote outside its spans, "
            "52=the identity knowledge an earlier capture produced was lost, "
            "53=the host's place is not the re-apply's target, "
            "54=the re-apply's own write counts, "
            "55=the re-apply went to another row, "
            "56=the neutral pair did not fill from the tracked table, "
            "57=a duplicated CONCRETE table portrait was not refused by name, "
            "58=the host's row did not keep the engine's own portrait, "
            "59=a CONCRETE art colliding with the engine's own row was not refused (or the "
            "engine's own neutral pair was not allowed to fill), "
            "60=the configured host art was not written in the engine's form (or a row took "
            "another row's art), 61=hosthero=none did not leave the host's row byte-identical, "
            "62=the declared host art colliding with a companion entry was not refused by name as "
            "host_portrait_collision with nothing written, 63=the host's published place on the "
            "all-placeholder publish did not take the declared art, "
            "64=airow=0 moved an identity byte or called the formatter, "
            "65=the writer arithmetic with the presentation off, "
            "66=the airow presentation's plan or write counts (or the formatter's own arguments), "
            "67=the companion's level text, its own buffer or its units, "
            "68=the seven gear cells are not the ONE neutral member on both companion rows, "
            "69=the host's place moved, or a companion row revealed a configured/concrete art, "
            "70=the airow writer arithmetic or a write outside the planned spans, "
            "71=the engine's own DATA row was touched or took the presentation, "
            "72=an unavailable formatter did not refuse by name with nothing written, "
            "73=a formatter that produced nothing did not cost the LEVEL alone, "
            "74=the airow key's own parsing on the module's test path, "
            "75=the evidence did not name the ROW each companion's presentation went to (the row "
            "map's `host@`/`empty@` pairing, the AI_ROW line's `ai_row=`, or the buffers behind "
            "them), 76=a presentation aimed at the host's own place did not refuse by name as "
            "ai_row_host_place with nothing written and no formatter call, "
            "77=the shipped target rule no longer accepts the healthy two-companion publish, "
            "78=aicustom=0 (the compiled default) moved a portrait byte or a write it does not own, "
            "79=the configured AI_CUSTOM portrait is not the ROSTER table's own value by address and "
            "by text, or the unconfigured companion did not keep the neutral avatar, or a companion "
            "portrait reached the HUMAN row, "
            "80=the configured portrait's writer arithmetic or a write outside the planned spans, "
            "81=the configured portrait was not drawn on the publish that carries the engine's own "
            "DATA row (or that row moved), "
            "82=an index outside the steerable roster did not refuse by name as "
            "ai_custom_hero_not_steerable with the neutral avatar left in place, "
            "83=a table entry with no art did not refuse by name as ai_custom_hero_no_art with "
            "nothing written (or the table was not restored), "
            "84=the AI_CUSTOM namespace is not the STEERABLE roster (a host-only token resolved, or "
            "a roster token did not), 85=the AI_CUSTOM hero table's own invariant failed, "
            "86=the coherence anchor (the AGREEING pair did not draw the configured art, the "
            "UNCONFIGURED control was not the plain case, or the two costs differ), "
            "87=the two keys DISAGREED on the roster index without refusing as "
            "ai_custom_hero_conflict with the neutral avatar and no writer call for the configured "
            "art, 88=ai<N>.hero=auto did not refuse as ai_custom_hero_auto, "
            "89=ai<N>.hero=none (or an ABSENT key) did not refuse as ai_custom_hero_unset, "
            "90=an invalid ai<N>.hero did not refuse as ai_custom_hero_id_invalid, "
            "91=the coherence refusal did not hold on the publish carrying the engine's own DATA "
            "row (or that row moved), 92=the shipped rule no longer accepts the healthy agreeing "
            "pair after the refusals, "
            "93=THE PER-SLOT KIND's mixed composition (a declared AI_CUSTOM beside a declared "
            "AI_RANDOM did not draw exactly one configured portrait, by address, with the other "
            "row neutral and both levels written), "
            "94=a declared AI_CUSTOM with the enabler OFF did not refuse as ai_custom_enabler_off "
            "with the declaration kept and the other slot still filled, "
            "95=a declared AI_CUSTOM with nothing to show did not refuse as "
            "config_kind_custom_no_hero (or a refused token un-declared the slot), "
            "96=a declared AI_RANDOM beside a concrete promise did not refuse as "
            "config_kind_key_conflict - or a declared AI_CUSTOM whose keys disagree did not keep "
            "the coherence rule's own name, "
            "97=unused (the whole-update refusal this code once covered is the per-row skip now, "
            "codes 99-104), "
            "98=the healthy pair did not fill again after the refusals, "
            "99=the per-row skip's `OPEN` case (the skipped row moved a byte, was no longer "
            "`Invite Friend?` or no longer the engine's empty KIND pair, the other slot did not "
            "fill from its own entry, the skip was not reported as `1:0:OPEN`, or the writer/"
            "formatter counts were not the skipped row's absence), "
            "100=the per-row skip's `HUMAN` case (a row built as a REAL PLAYER's - his own name, "
            "his own hero art, sentinel identity fields - moved a byte, was overwritten with the "
            "module's own value, or the skip was not reported as `1:0:HUMAN`), "
            "101=True SOLO (`OPEN`+`OPEN`) wrote a companion byte or called a writer or the "
            "formatter, was not reported as `1:0:OPEN|2:1:OPEN`, or stopped naming the HOST's own "
            "published place, "
            "102=`AI_CUSTOM` beside `OPEN` (composition (c)) did not draw the CONFIGURED portrait "
            "on exactly one row by address while leaving the OPEN row byte-identical, "
            "103=an UNREADABLE kind did not still refuse the WHOLE update by its parse name with "
            "the declaring slot (or it moved a byte, called a writer/the formatter, or was "
            "reported as a skip), "
            "104=a structural fault driven BESIDE a declared `OPEN` (the empty-row count, an "
            "unknown row-kind byte, a slot count that is not the engine's) did not still refuse "
            "BY NAME with its numbers and not one byte written) diff=%u code=%d "
            "why=%s desc=0x%08X begin=0x%08X cap=0x%08X rows=%u empty=%u data=%u filled=%u "
            "names=%u images=%u kind_written=%u gm=0x%08X rec=%u/%u el=%u/%u hist=%u "
            "image_source=%s wide_calls=%u narrow_calls=%u hist_baseline=%u names=[%s][%s][%s] "
            "begin=[0x%08X,0x%08X,0x%08X] want1=0x%08X rowmap=[%s] host_row=%d host_name=\"%s\"",
            fail, DiffEnv().count, rep.code, rep.why ? rep.why : "-", rep.descriptorVa,
            rep.descBegin, rep.descCap, plan.rows, plan.emptyRows, plan.dataRows, rep.filled,
            rep.namesWritten, rep.imagesWritten, rep.kindWritten, rep.gm, rep.recCount,
            rep.recCap, rep.elCount, rep.elCap, rep.histSum,
            rep.imageSource, g_synthWideCalls, g_synthNarrowCalls,
            g_histBaselineSet ? g_histBaseline : 0u,
            dbgNames[0], dbgNames[1], dbgNames[2], dbgBegin[0], dbgBegin[1], dbgBegin[2],
            dbgWant[1], rep.rowmap, rep.hostRow, rep.hostName);
        Log("FILLSELFTEST debug dest=0x%08X rowNameVa=0x%08X srcVa=0x%08X planRow=0x%08X "
            "fillFlags=%u slot0Name=0x%08X", dbgDest, dbgRowVa, dbgSrcVa, dbgPlanRow, dbgHits,
            (unsigned)(ULONG_PTR)g_slotName[0]);
        Log("FILLSELFTEST debug2 img=[0x%08X,0x%08X,0x%08X] portrait=0x%08X diff_now=%u "
            "portrait_chars=%u portrait_valid=%u row0=0x%08X row1=0x%08X",
            dbgImg[0], dbgImg[1], dbgImg[2], dbgPortrait, dbgDiffNow, g_portraitChars,
            g_portraitValid ? 1u : 0u, EnvRow(0), EnvRow(1));
        Log("FILLSELFTEST debug3 plan2=[0x%08X,0x%08X,0x%08X] flags2=[%u,%u,%u] lastNarrow=0x%08X "
            "lastWide=0x%08X row2=0x%08X",
            dbgPlanRow2[0], dbgPlanRow2[1], dbgPlanRow2[2], dbgFlags2[0], dbgFlags2[1],
            dbgFlags2[2], dbgLastNarrow, dbgLastWide, EnvRow(2));
        Log("FILLSELFTEST debug4 wide_log=[(0x%08X,0x%08X),(0x%08X,0x%08X),(0x%08X,0x%08X),"
            "(0x%08X,0x%08X)] narrow_log=[(0x%08X,0x%08X),(0x%08X,0x%08X),(0x%08X,0x%08X),"
            "(0x%08X,0x%08X)]",
            g_synthWideLog[0][0], g_synthWideLog[0][1], g_synthWideLog[1][0], g_synthWideLog[1][1],
            g_synthWideLog[2][0], g_synthWideLog[2][1], g_synthWideLog[3][0], g_synthWideLog[3][1],
            g_synthNarrowLog[0][0], g_synthNarrowLog[0][1], g_synthNarrowLog[1][0], g_synthNarrowLog[1][1],
            g_synthNarrowLog[2][0], g_synthNarrowLog[2][1], g_synthNarrowLog[3][0], g_synthNarrowLog[3][1]);
        Log("FILLSELFTEST debug5 identity level_ok=%u gem_ok=%u badge_ok=%u cell0_ok=%u "
            "ident_writes=%u ident_row=%u wargear_on=%u mask=0x%02X cap_level=%u cap_gem=%u "
            "cap_badge=%u cap_cell=%u/%u/%u/%u/%u/%u/%u row0_level=0x%08X want_level=0x%08X",
            dbgIdent[0], dbgIdent[1], dbgIdent[2], dbgIdent[3], dbgIdent[4], dbgIdent[5],
            dbgIdent[6], dbgIdent[7], g_identLevelUnits, g_identGemChars, g_identBadgeChars,
            g_identCellChars[0], g_identCellChars[1], g_identCellChars[2], g_identCellChars[3],
            g_identCellChars[4], g_identCellChars[5], g_identCellChars[6],
            RowFieldBegin(EnvRow(0) + kRowLevelOff), (unsigned)(ULONG_PTR)g_identLevelW);
    } else {
        Log("FILLSELFTEST ok: the k-th EMPTY row takes the k-th tracked companion name BY KIND AND "
            "ORDER and nothing else changes (canaries, the LocString at +0x0C, +0x2C, +0x30, +0x31 "
            "and the slot table all byte-identical, whatever the slots hold); EACH ROW TAKES ITS "
            "OWN PORTRAIT - the k-th companion entry's own art (the ONE neutral AI_RANDOM member "
            "for both, which the table is allowed to share), proved by the buffer address the "
            "row's +0x14 points at, a duplicated CONCRETE table entry refused by name "
            "(`portrait_table_duplicate`) and a CONCRETE art colliding with the engine's own "
            "captured path refused by name (`portrait_row_collision`), each writing nothing at "
            "all, while the engine's own captured path made EQUAL to the neutral member still "
            "fills (a placeholder is not an identity); THE HOST'S OWN ART (`hosthero`) is written "
            "ONLY when the operator "
            "declared a token, in the engine's own form and through the engine's own narrow writer, "
            "counted separately, leaving the host's row BYTE-IDENTICAL at the compiled default, "
            "and a clash between that DECLARED art and a companion entry refuses by name "
            "(`host_portrait_collision`) with nothing written and both entries named; the engine's "
            "own DATA "
            "row is never written in ANY position, its own portrait included, and its name is only "
            "READ into the row map; the "
            "portrait capture survives a later update; the HOST'S OWN IDENTITY - the level text, "
            "the gem, the badge, the seven wargear cells and the two ints - is captured off that "
            "DATA row and re-applied to the host's published row through the engine's own writers, "
            "a field that was never captured is left EXACTLY as the engine wrote it, and rows 1-2 "
            "get none of it; THE COMPANION ROWS' OWN PRESENTATION (`airow`) writes the persisted "
            "level - the ENGINE'S OWN `Level N`, produced by the engine's own formatter with the "
            "DATA arm's own call site, loc id and cap, from each companion's OWN number, into that "
            "companion's own buffer - and the seven generic neutral wargear placeholders from ONE "
            "race-neutral vanilla member, on the two TRACKED COMPANION rows only: the host's place "
            "keeps every one of its identity bytes, the engine's own DATA row keeps all 0xB8 of "
            "them and never takes the presentation, a CONCRETE AI_CUSTOM identity and loadout "
            "configured in the same records change NOTHING on the row (no reveal), an unavailable "
            "formatter refuses the whole update BY NAME (`level_formatter_unavailable`) with "
            "nothing written, a formatter that produces nothing costs the row its LEVEL alone, and "
            "with the key OFF (the compiled default) not one byte moves and no formatter is ever "
            "called; and every guard - %s, %s, %s, %s, %s, %s, "
            "%s, %s, %s, %s - refuses BY NAME, with the whole synthetic engine byte-identical and "
            "NOT ONE writer call",
            GuardName(kGuardImageSha256), GuardName(kGuardSiteSignature), GuardName(kGuardVectorCount),
            GuardName(kGuardRosterCounts), GuardName(kGuardScenarioRows),
            GuardName(kGuardParticipantInvariant), GuardName(kGuardOneWritePerUpdate),
            GuardName(kGuardRangeChecked), GuardName(kGuardRowBound), GuardName(kGuardNoPartialWrite));
    }
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 18. THE EXECUTED-STUB SELF-TEST: the real bytes, on the real CPU
// ===========================================================================
// The strongest check this module can make without a game, and the only one that can
// prove the things a byte dump cannot:
//   * that the stub's ONE argument really is EBP - the renderer's frame - as resolved by
//     the real ABI, because the handler it calls is the REAL handler and the fill it
//     runs is the REAL fill on the synthetic engine;
//   * that the seven replayed bytes really execute with the engine's own ECX (the value
//     0x0048FD18 loaded) and that the write they perform leaves the SEH chain exactly
//     as it was;
//   * that the continuation position is entered with ESP EXACTLY where the engine's own
//     fall-through would leave it. This window's seven stolen bytes are the
//     `mov fs:[0],ecx` alone - the engine's two pops at 0x0048FD1B/0x0048FD1C belong to the
//     five bytes the GAME-STATE owns - so the stub must be stack-neutral, and this check is
//     what fails if the stub's `add esp, 4` is wrong or if `popad` were replaced by anything
//     that restores ESP;
//   * that the flags the continuation sees are the flags the engine's own fall-through
//     would have handed it.
//
// The stub is entered the way the ENGINE enters it - by falling into it with ESP set to
// the site's stack - not by a `call`, because a `call` would put its return address where
// the engine has the first saved register.
unsigned g_execEcx = 0, g_execEdi = 0, g_execEsi = 0, g_execEsp = 0;
unsigned g_execEax = 0, g_execArg0 = 0, g_execArg1 = 0;
unsigned g_execFlags = 0;
unsigned g_execPadRetVa = 0;
volatile unsigned g_execNever = 0;
unsigned g_execSavedEsp = 0, g_execStubVa = 0, g_execFrameVa = 0, g_execContVa = 0;
unsigned g_execSavedEbp = 0, g_execSavedEbx = 0, g_execSavedEsi = 0, g_execSavedEdi = 0;
unsigned g_execEntryFlags = 0, g_execEntryFs = 0, g_execE = 0;
unsigned g_execHandlerCalls = 0, g_execHandlerArg = 0;
unsigned g_execPageVa = 0;
const unsigned kExecMarker = 0x7A4E1001u;

void EmitPad(unsigned char* at, unsigned marker);
extern "C" void __cdecl ExecPadReturn();
LONG CALLBACK ExecVeh(PEXCEPTION_POINTERS p);

// The pad the emitted `jmp` is retargeted to. It records the registers the continuation is
// entered with - including EAX, which the replayed `lea eax,[ebp-0x18]` must leave holding
// the DESCRIPTOR'S ADDRESS, exactly as vanilla leaves it for `call 0x0048FF09` - the two
// dwords the replayed pushes left ON THE STACK (the publisher's arg1 and arg2), and the
// flags, then hands back a marker in EAX and leaves through an ABSOLUTE INDIRECT JUMP to a C
// function that restores the driver's registers and resumes it - never a `ret`, so this test
// does not have to prove a stack balance it also depends on.
void EmitPad(unsigned char* at, unsigned marker) {
    unsigned n = 0;
    at[n++] = 0xA3; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execEax; n += 4;
    at[n++] = 0x89; at[n++] = 0x0D; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execEcx; n += 4;
    at[n++] = 0x89; at[n++] = 0x3D; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execEdi; n += 4;
    at[n++] = 0x89; at[n++] = 0x35; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execEsi; n += 4;
    at[n++] = 0x89; at[n++] = 0x25; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execEsp; n += 4;
    at[n++] = 0x8B; at[n++] = 0x0C; at[n++] = 0x24;                       // mov ecx,[esp]
    at[n++] = 0x89; at[n++] = 0x0D; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execArg0; n += 4;
    at[n++] = 0x8B; at[n++] = 0x4C; at[n++] = 0x24; at[n++] = 0x04;       // mov ecx,[esp+4]
    at[n++] = 0x89; at[n++] = 0x0D; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execArg1; n += 4;
    at[n++] = 0x9C;                                  // pushfd
    at[n++] = 0x58;                                  // pop eax
    at[n++] = 0xA3; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execFlags; n += 4;
    at[n++] = 0xB8; *(unsigned*)(at + n) = marker; n += 4;
    at[n++] = 0xFF; at[n++] = 0x25; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_execPadRetVa;
}

const unsigned kPadLength = 66u;

unsigned ReadFsHead() {
    unsigned v = 0;
    __asm__ __volatile__("movl %%fs:0, %0" : "=r"(v));
    return v;
}

// A probe handler for the executed-stub test's first run: the stub's `mov eax, handler`
// operand is retargeted to this, so the stub's own machinery - the argument it hands over in
// EBP, the ESP it leaves, the flags, the SEH write - is checked without the fill's own work.
extern "C" void __cdecl ExecProbeHandler(const unsigned long* frame) {
    ++g_execHandlerCalls;
    g_execHandlerArg = (unsigned)(ULONG_PTR)frame;
}

LONG CALLBACK ExecVeh(PEXCEPTION_POINTERS p) {
    char stubHex[VP_HEX_CAP(32u)];
    HexLine(g_execPageVa, 32u, stubHex, sizeof(stubHex));
    Log("STUBEXEC exception code=0x%08X address=0x%08X eip=0x%08X esp=0x%08X eax=0x%08X "
        "ebp=0x%08X page=0x%08X stub=[%s]",
        (unsigned)p->ExceptionRecord->ExceptionCode,
        (unsigned)(ULONG_PTR)p->ExceptionRecord->ExceptionAddress,
        (unsigned)p->ContextRecord->Eip, (unsigned)p->ContextRecord->Esp,
        (unsigned)p->ContextRecord->Eax, (unsigned)p->ContextRecord->Ebp, g_execPageVa, stubHex);
    Log("STUBEXEC state E=0x%08X savedEsp=0x%08X entryFs=0x%08X cont=0x%08X stub=0x%08X "
        "frame=0x%08X desc=0x%08X pad=[eax=0x%08X ecx=0x%08X edi=0x%08X esi=0x%08X esp=0x%08X "
        "flags=0x%08X arg0=0x%08X arg1=0x%08X] E4=0x%08X E8=0x%08X",
        g_execE, g_execSavedEsp, g_execEntryFs, g_execContVa, g_execStubVa, g_execFrameVa,
        g_execFrameVa - kWrapDescDisp, g_execEax, g_execEcx, g_execEdi, g_execEsi, g_execEsp,
        g_execFlags, g_execArg0, g_execArg1,
        (g_execE ? *(const unsigned*)(ULONG_PTR)(g_execE + 4u) : 0u),
        (g_execE ? *(const unsigned*)(ULONG_PTR)(g_execE + 8u) : 0u));
    return EXCEPTION_CONTINUE_SEARCH;
}

// --- the driver: the stub entered the way the ENGINE enters it -----------------
// The stub's contract is inherited from the site, and the site is 0x0048FD1D - the ESP there
// is AFTER the engine's own two pops at 0x0048FD1B/0x0048FD1C, which belong to the five bytes
// the GAME-STATE owns. This module steals the seven bytes of `mov fs:[0],ecx` alone, so its stub
// is STACK-NEUTRAL: it must leave ESP exactly where it found it and jump to 0x0048FD24.
//
// WHAT THE DRIVER SETS UP, and why it is all absolute addressing: the four dwords the stub's
// world consists of - [E] = where the pad's `ret` returns, [E+4] and [E+8] = sentinels that must
// SURVIVE, [E+12] = the stub's own entry - are pushed onto the REAL stack, and EBP is loaded from
// a global, so no value the block needs lives in a register GCC allocated. That is not a
// stylistic choice: with `"r"` operands GCC allocated the stub pointer to EBP - the register this
// block has to set to the synthetic frame - so `jmp *%ebp` jumped into that frame and the self-test
// host died with an access violation. Every memory operand below is an absolute global, and the
// only registers the block modifies (ESP, EBP) are restored by the continuation before any C code
// runs again.
// The pad's exit. It puts the driver's own ESP, EBP and callee-saved registers back and jumps
// to the continuation label, so the driver resumes exactly where it left off. The values live
// in globals precisely because this function must not touch the registers beyond restoring
// them; EAX carries the pad's marker through untouched.
extern "C" void __cdecl ExecPadReturn() {
    __asm__ __volatile__(
        "movl %0, %%esp\n\t"
        "movl %1, %%ebp\n\t"
        "movl %2, %%ebx\n\t"
        "movl %3, %%esi\n\t"
        "movl %4, %%edi\n\t"
        "jmp *%5\n\t"
        : : "m"(g_execSavedEsp), "m"(g_execSavedEbp), "m"(g_execSavedEbx), "m"(g_execSavedEsi),
            "m"(g_execSavedEdi), "m"(g_execContVa)
        : "memory");
}

// --- the driver: the stub entered the way the ENGINE enters it -----------------
// The stub's contract is inherited from the site, and the site is 0x004900DC: the seven
// replayed bytes are `lea eax,[ebp-0x18] ; push eax ; push [ebp+8]`, so the continuation
// (the publisher call 0x004900E3) is entered with ESP exactly EIGHT BELOW the site's entry
// ESP and with the publisher's two arguments on the stack. The driver's sentinels are at
// E+4/E+8 - ABOVE E, where this module claims nothing - and the stub's own pushes go below.
//
// EVERY value the block needs is an ABSOLUTE memory operand, and that is not style: with
// `"r"` operands GCC allocated the stub pointer to EBP - the register this block has to load
// with the synthetic frame - so `jmp *%ebp` jumped into that frame and the host died with an
// access violation. The four dwords the stub's world consists of are pushed onto the REAL
// stack ([E] = the pad's exit, [E+4] and [E+8] = sentinels that must survive, [E+12] = the
// stub's own entry), EBP is loaded from a global, and the only registers modified are ESP and
// EBP - restored by ExecPadReturn before any C code runs again.
unsigned __attribute__((noinline)) __cdecl RunStubOnOwnStack(unsigned stubVa, unsigned frameVa) {
    unsigned result = 0;
    g_execStubVa = stubVa;
    g_execFrameVa = frameVa;
    g_execContVa = (unsigned)(ULONG_PTR)&&exec_cont;
    __asm__ __volatile__(
        "movl %%esp, %0\n\t"          /* the ESP to come back to                      */
        "movl %%ebp, %1\n\t"          /* the registers ExecPadReturn must restore     */
        "movl %%ebx, %2\n\t"
        "movl %%esi, %3\n\t"
        "movl %%edi, %4\n\t"
        "pushfl\n\t"
        "popl %5\n\t"                 /* the entry flags                              */
        "movl %%fs:0, %%ecx\n\t"
        "movl %%ecx, %6\n\t"          /* the live SEH head                            */
        "movl %8, %%ebp\n\t"          /* EBP = the synthetic wrapper frame            */
        "pushl %10\n\t"               /* [E+12] = the stub's own entry                */
        "pushl $0x22222222\n\t"       /* [E+8]  = a sentinel that must survive        */
        "pushl $0x11111111\n\t"       /* [E+4]  = a sentinel that must survive        */
        "pushl %9\n\t"                /* [E]    = the pad's exit value                */
        "movl %%esp, %7\n\t"          /* E, the site's entry ESP                      */
        "jmp *%10\n\t"                /* absolute memory-indirect: into the stub      */
        : "=m"(g_execSavedEsp), "=m"(g_execSavedEbp), "=m"(g_execSavedEbx),
          "=m"(g_execSavedEsi), "=m"(g_execSavedEdi), "=m"(g_execEntryFlags),
          "=m"(g_execEntryFs), "=m"(g_execE)
        : "m"(g_execFrameVa), "m"(g_execPadRetVa), "m"(g_execStubVa)
        : "eax", "ecx", "edx", "memory", "cc");
    // THE LABEL MUST START A BASIC BLOCK OF ITS OWN. `&&exec_cont` is only the address of the
    // block that begins at the label: with nothing but the opaque asm above it, GCC put the
    // label in the SAME block as the function entry, so `&&exec_cont` resolved to the ENTRY -
    // the pad's exit re-entered the driver from the top and the test looped for ever (the
    // measured symptom was a build that never finished and a log that stopped at
    // `run1 entering`; the disassembly showed `movl $<entry>, g_execContVa`). `g_execNever` is
    // volatile and never written, so this branch is real to the optimiser and never taken at
    // run time; its target block below keeps the registers untouched, which is what the
    // continuation needs - EAX still carries the pad's marker.
    if (g_execNever != 0u) goto exec_failed;
exec_cont:
    __asm__ __volatile__("" : "=a"(result));
    return result;
exec_failed:
    return 0xFFFFFFFFu;
}

int StubExecSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned fail = 0;

    unsigned (*savedRoot)() = g_rootReader;
    unsigned (*savedGm)() = g_gmReader;
    const unsigned savedWide = g_wideTarget, savedNarrow = g_narrowTarget;
    const bool savedShaChecked = g_shaChecked, savedShaOk = g_shaOk;
    const bool savedSite = g_siteVerified, savedInFill = g_inFill;
    const bool savedHistSet = g_histBaselineSet;
    const bool savedPortraitValid = g_portraitValid;
    const unsigned savedPortraitChars = g_portraitChars;
    const bool savedReenter = g_synthReenter;
    // The stub fixture uses the local session shape and restores the seam.
    const unsigned savedSessionVa5 = g_sessionGlobalVa;

    Log("STUBEXECSELFTEST begin");
    void* veh = AddVectoredExceptionHandler(1, &ExecVeh);
    if (!BuildSynthWriters()) { *detail = 1u; return 0; }
    SynthSeamsOn();
    SetSessionForTest(0);
    g_inFill = false;
    g_histBaselineSet = false;
    g_portraitValid = false; g_portraitChars = 0;
    g_synthReenter = false;
    // ... and the probe armed PRESENT: the executed-stub case asserts the SHIPPED member's
    // address in the companion rows' cells, and the shipped member is the composed one - which is
    // what the probe answers for while its loose file exists. The restore below disarms it and
    // removes the scratch file this test created.
    bool gearArmed5 = false;
    if (BuildGearProbeFixturePath()) {
        g_gearProbeTestOn = true;
        gearArmed5 = WriteGearProbeFixture(GearProbePathForTest(),
                                   "DDS stub - the executed-stub case proves the shipped member\n")
                     ? true : false;
    }
    if (!gearArmed5) { *detail = 1u; RemoveVectoredExceptionHandler(veh); return 0; }
    Log("STUBEXEC writers ready");

    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) {
        *detail = 1u;
        return 0;
    }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    g_execPageVa = pageVa;
    const unsigned offPad = 0x200u;
    const unsigned stubLen = BuildStub(page, pageVa);
    EmitPad(page + offPad, kExecMarker);
    // The ONLY byte this test changes in the emitted stub: the rel32 field of the final
    // `jmp`, retargeted from the engine's 0x004900E3 (the publisher call) to the pad.
    *(int*)(page + kStubOffJmpField) = (int)((pageVa + offPad) - (pageVa + kStubOffJmpField + 4u));
    if (stubLen != kStubLength) fail = 2;
    else if (!Rel32LandsOn(page, kStubOffJmpField, pageVa, pageVa + offPad)) fail = 3;
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
    g_execPadRetVa = (unsigned)(ULONG_PTR)&ExecPadReturn;
    Log("STUBEXEC page=0x%08X pad=0x%08X len=%u padret=0x%08X", pageVa, pageVa + offPad,
        stubLen, g_execPadRetVa);

    // ---- run 1: the stub's OWN machinery, with a probe handler -------------------
    // The handler operand is retargeted (the same technique as the rel32 field): the stub
    // must hand the frame over in EBP, leave EAX holding the descriptor, leave the
    // publisher's two arguments on the stack, reach the continuation's position with ESP
    // exactly EIGHT below the entry ESP and with the entry flags - and it must do all of
    // that with a handler that does nothing, so a failure here is the stub's and not the
    // fill's. The wrapper's ECX (0x004900E3's argument setup does not use it) and the SEH
    // chain are checked here too: this window touches neither.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const unsigned savedHandler = *(const unsigned*)(page + kStubOffHandler);
        *(unsigned*)(page + kStubOffHandler) = (unsigned)(ULONG_PTR)&ExecProbeHandler;
        FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
        const unsigned fsBefore = ReadFsHead();
        g_execEcx = g_execEdi = g_execEsi = g_execEsp = g_execFlags = 0;
        g_execEax = g_execArg0 = g_execArg1 = 0;
        g_execEntryFlags = g_execEntryFs = 0;
        g_execHandlerCalls = 0; g_execHandlerArg = 0;
        Log("STUBEXEC run1 entering (frame=0x%08X desc=0x%08X fs=0x%08X handler=0x%08X)",
            EnvFrame(), EnvFrame() - kWrapDescDisp, fsBefore,
            (unsigned)(ULONG_PTR)&ExecProbeHandler);
        const unsigned got = RunStubOnOwnStack(pageVa, EnvFrame());
        Log("STUBEXEC run1 returned got=0x%08X calls=%u arg=0x%08X eax=0x%08X edi=0x%08X "
            "esi=0x%08X esp=0x%08X ecx=0x%08X arg0=0x%08X arg1=0x%08X", got, g_execHandlerCalls,
            g_execHandlerArg, g_execEax, g_execEdi, g_execEsi, g_execEsp, g_execEcx, g_execArg0,
            g_execArg1);
        *(unsigned*)(page + kStubOffHandler) = savedHandler;
        FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
        if (got != kExecMarker) fail = 4;                       // the pad was not reached
        else if (g_execHandlerCalls != 1u) fail = 4;
        else if (g_execHandlerArg != EnvFrame()) fail = 4;      // EBP arrived as the argument
        else if (g_execEntryFs != fsBefore) fail = 5;           // the driver read the live head
        else if (g_execEcx != fsBefore) fail = 5;               // ... and the replay left ECX alone
        else if (ReadFsHead() != fsBefore) fail = 6;            // the chain is untouched
        // THE DESCRIPTOR, PROVED ON THIS CPU. The replayed `lea eax,[ebp-0x18]` must leave EAX
        // holding the descriptor's address (that is what vanilla hands `call 0x0048FF09`), the
        // two replayed pushes must have left exactly the publisher's arg2 = that address and
        // arg1 = the panel word at [ebp+8], and the continuation must be entered with ESP
        // exactly EIGHT below the site's entry ESP - the stack the engine's own fall-through
        // leaves, and the stack the publisher call is about to consume.
        else if (g_execEax != EnvFrame() - kWrapDescDisp) fail = 16;   // the lea's result
        else if (g_execEsp != g_execE - 8u) fail = 7;                  // the two pushes
        else if (g_execArg1 != EnvFrame() - kWrapDescDisp) fail = 17;  // arg2 = the descriptor
        else if (g_execArg0 != kSynthPanel) fail = 18;                 // arg1 = [ebp+8]
        else if (g_execFlags != g_execEntryFlags) fail = 10;           // the continuation's flags
    }

    // ---- run 2: the same bytes with the REAL handler -----------------------------
    if (!fail) {
        const unsigned kind[3] = { 1u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        const unsigned wideBefore = g_synthWideCalls;
        const unsigned got = RunStubOnOwnStack(pageVa, EnvFrame());
        if (got != kExecMarker) fail = 11;
        else if (g_synthWideCalls != wideBefore + 2u) fail = 11;   // the REAL fill ran
        else {
            char t1[80];
            RowNameAscii(EnvRow(1), t1, sizeof(t1));
            if (lstrcmpA(t1, "AI Companion 1") != 0) fail = 11;
        }
    }

    // ---- run 2: the same bytes with a guard refusing ----------------------------
    // The stub's own mechanics must be identical, and NOT ONE row byte may change.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        g_rootReader = &FakeRootNone;
        const unsigned wideBefore = g_synthWideCalls;
        const unsigned fsBefore = ReadFsHead();
        g_execEcx = g_execEdi = g_execEsi = g_execEsp = g_execFlags = 0;
        g_execEntryFlags = g_execEntryFs = 0;
        const unsigned got = RunStubOnOwnStack(pageVa, EnvFrame());
        g_rootReader = &FakeRoot;
        if (got != kExecMarker) fail = 12;                      // the same exit, same marker
        else if (g_execEsp != g_execE - 8u) fail = 13;          // the same argument stack
        else if (g_execEax != EnvFrame() - kWrapDescDisp) fail = 13;
        else if (g_execFlags != g_execEntryFlags) fail = 13;    // same flags at the exit
        else if (g_execEcx != fsBefore || ReadFsHead() != fsBefore) fail = 13;
        else if (g_synthWideCalls != wideBefore) fail = 14;     // the guard refused: no write
        else if (DiffEnv().count != 0u) fail = 14;
    }

    // ---- run 3: the same bytes with a REFUSING descriptor ------------------------
    // The stub's mechanics must be identical on a refusing path - same exit, same argument
    // stack, same EAX, same flags - and NOT ONE row byte may change. The frame itself stays
    // VALID here on purpose: the replayed bytes are the engine's own instruction, and they
    // dereference EBP (`push [ebp+8]`), so a NULL frame would fault inside vanilla's own
    // instruction rather than in this module. The NULL-frame direction is driven at the plan
    // level instead (fill case 17), where no engine instruction is replayed.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer);
        PutU32(EnvDesc() + kDescCapOff, EnvRows() + 2u * kRowStride);   // cap < end: refuse
        const unsigned wideBefore = g_synthWideCalls;
        g_execEcx = g_execEdi = g_execEsi = g_execEsp = g_execFlags = 0;
        g_execEax = g_execArg0 = g_execArg1 = 0;
        g_execEntryFlags = 0;
        const unsigned fsBefore = ReadFsHead();
        const unsigned got = RunStubOnOwnStack(pageVa, EnvFrame());
        if (got != kExecMarker) fail = 15;
        else if (g_synthWideCalls != wideBefore) fail = 15;
        else if (g_execEsp != g_execE - 8u) fail = 15;
        else if (g_execEax != EnvFrame() - kWrapDescDisp) fail = 15;
        else if (g_execArg1 != EnvFrame() - kWrapDescDisp) fail = 15;
        else if (g_execArg0 != kSynthPanel) fail = 15;
        else if (g_execFlags != g_execEntryFlags) fail = 15;
        else if (ReadFsHead() != fsBefore) fail = 15;
        else if (DiffEnv().count != 0u) fail = 15;
    }

    // ---- run 4: the COMPANION ROWS' presentation, through the REAL STUB -------------------
    // The `airow` path executed the way the engine executes it: the emitted bytes on THIS CPU,
    // the REAL handler and the REAL fill, against a synthetic ALL-PLACEHOLDER publish with the
    // kind-bytes adapter on - the shape the visible lobby is drawn from, where row 0 is the
    // HOST's own place and rows 1-2 are the two tracked companions. What this adds over the
    // fill-level case is that nothing here is called directly: the frame arrives as EBP through
    // the stub and every fact below is read back OUT of the synthetic engine.
    if (!fail) {
        const unsigned kind[3] = { 0u, 0u, 0u };
        const unsigned savedKindBytes4 = g_kindBytes;
        const unsigned savedAiRow4 = g_aiRow;
        AiCompanionState savedAi4[kCompanionRows];
        for (unsigned c = 0; c < kCompanionRows; ++c) savedAi4[c] = g_ai[c];
        const bool savedIdentKnown4 = g_identKnown;
        const bool savedIdentText4 = g_identTextValid;
        const bool savedIdentInts4 = g_identIntsValid;
        const bool savedAdapted4 = g_adaptedHostPlace;
        g_kindBytes = 1u;
        g_aiRow = 1u;
        g_ai[0].level = 7u;  g_ai[0].levelSet = true; g_ai[0].levelSrc = "config_file_set";
        g_ai[1].level = 20u; g_ai[1].levelSet = true; g_ai[1].levelSrc = "config_file_set";
        // The host's identity knowledge OFF: this run measures the COMPANION rows, so row 0's
        // sentinels are a real measurement of "not one byte of the presentation reached it".
        g_identKnown = false; g_identTextValid = false; g_identIntsValid = false;
        g_adaptedHostPlace = false;
        SynthBuild(kind, 3u, kSlotCountMax, kLayersEmpty, kTypesAllComputer, kIdentSentinels);
        RowFieldImage sent4, img0Before4;
        SnapshotStrWords(EnvRow(0) + kRowLevelOff, &sent4);
        SnapshotStrWords(EnvRow(0) + kRowImageOff, &img0Before4);
        const unsigned wideBefore4 = g_synthWideCalls, narrowBefore4 = g_synthNarrowCalls;
        const unsigned fmtBefore4 = g_synthFormatCalls;
        const unsigned got = RunStubOnOwnStack(pageVa, EnvFrame());
        char lvl4a[64], lvl4b[64];
        RowWideAscii(EnvRow(1) + kRowLevelOff, lvl4a, sizeof(lvl4a));
        RowWideAscii(EnvRow(2) + kRowLevelOff, lvl4b, sizeof(lvl4b));
        const unsigned lvlA4 = RowFieldBegin(EnvRow(1) + kRowLevelOff);
        const unsigned lvlB4 = RowFieldBegin(EnvRow(2) + kRowLevelOff);
        const unsigned images4 = 2u +
            (RowHasImage(EnvRow(0) + kRowImageOff, img0Before4) ? 0u : 1u);
        Log("STUBEXEC run4 airow=1 kindbytes=1 got=0x%08X lvl1=\"%s\" lvl2=\"%s\" wide=%u "
            "narrow=%u format=%u hostname_ready=%u", got, lvl4a, lvl4b,
            g_synthWideCalls - wideBefore4, g_synthNarrowCalls - narrowBefore4,
            g_synthFormatCalls - fmtBefore4, HostNameReady() ? 1u : 0u);
        if (got != kExecMarker) fail = 19;
        else if (!HostNameReady()) fail = 19;         // the adapter needs the host's own name
        else if (lstrcmpA(lvl4a, "Level 7") != 0 || lstrcmpA(lvl4b, "Level 20") != 0) fail = 19;
        else if (lvlA4 != (unsigned)(ULONG_PTR)g_aiLevelW[0]) fail = 19;
        else if (lvlB4 != (unsigned)(ULONG_PTR)g_aiLevelW[1]) fail = 19;
        else if (g_synthFormatCalls - fmtBefore4 != 2u) fail = 19;   // once per companion row
        else if (g_synthWideCalls - wideBefore4 != 3u + 2u) fail = 19;   // 3 names + 2 levels
        else {
            // THE HOST'S OWN PLACE KEEPS ITS SENTINEL LEVEL, and every one of the fourteen cells
            // on the two companion rows is the ONE neutral member, by ADDRESS.
            const unsigned neutral4 = (unsigned)(ULONG_PTR)kAiNeutralGearAsset;
            bool cells4 = RowHasImage(EnvRow(0) + kRowLevelOff, sent4);
            for (unsigned k = 0; k < kWargearCells && cells4; ++k) {
                const unsigned c1 = EnvRow(1) + kRowWargearBase + k * kRowWargearStride;
                const unsigned c2 = EnvRow(2) + kRowWargearBase + k * kRowWargearStride;
                if (RowFieldBegin(c1) != neutral4) cells4 = false;
                if (RowFieldBegin(c2) != neutral4) cells4 = false;
            }
            // ... and the writer arithmetic is exact: three names, two levels, the row portraits
            // the update planned, and the fourteen cells.
            if (!cells4) fail = 19;
            else if (g_synthNarrowCalls - narrowBefore4 != images4 + 2u * kWargearCells) fail = 19;
        }
        g_kindBytes = savedKindBytes4;
        g_aiRow = savedAiRow4;
        for (unsigned c = 0; c < kCompanionRows; ++c) g_ai[c] = savedAi4[c];
        g_identKnown = savedIdentKnown4;
        g_identTextValid = savedIdentText4;
        g_identIntsValid = savedIdentInts4;
        g_adaptedHostPlace = savedAdapted4;
    }

    if (veh) RemoveVectoredExceptionHandler(veh);
    VirtualFree(page, 0, MEM_RELEASE);
    // ... and the gear probe's own seam, its scratch file included (armed present at the top).
    DisarmGearProbe();

    g_rootReader = savedRoot;
    g_gmReader = savedGm;
    g_wideTarget = savedWide;
    g_narrowTarget = savedNarrow;
    g_shaChecked = savedShaChecked; g_shaOk = savedShaOk;
    g_siteVerified = savedSite; g_inFill = savedInFill;
    g_histBaselineSet = savedHistSet;
    g_portraitValid = savedPortraitValid; g_portraitChars = savedPortraitChars;
    g_synthReenter = savedReenter;
    // Restore the session-shape seam exactly as found.
    g_sessionGlobalVa = savedSessionVa5;

    if (fail) {
        Log("STUBEXECSELFTEST detail=%u (1=no page, 2=stub length, 3=rel32, 4=the pad was not "
            "reached, 5=the replay's ECX, 6=the SEH chain moved, 7=the continuation's ESP, "
            "8=unused, 9=unused, 10=the flags, 11=the real fill did not run, 12..14=the "
            "refusing run, 15=the null-frame run, 16=EAX does not hold the descriptor, "
            "17=the pushed arg2 is not the descriptor, 18=the pushed arg1 is not [ebp+8], "
            "19=the `airow` presentation did not reach the two COMPANION rows through the real "
            "stub (or reached the host's place, or the writer arithmetic moved)) "
            "eax=0x%08X ecx=0x%08X edi=0x%08X esi=0x%08X esp=0x%08X E=0x%08X desc=0x%08X "
            "arg0=0x%08X arg1=0x%08X E4=0x%08X E8=0x%08X E12=0x%08X flags=0x%08X entryFlags=0x%08X",
            fail, g_execEax, g_execEcx, g_execEdi, g_execEsi, g_execEsp, g_execE,
            g_execFrameVa - kWrapDescDisp, g_execArg0, g_execArg1,
            g_execE ? *(const unsigned*)(ULONG_PTR)(g_execE + 4u) : 0u,
            g_execE ? *(const unsigned*)(ULONG_PTR)(g_execE + 8u) : 0u,
            g_execE ? *(const unsigned*)(ULONG_PTR)(g_execE + 12u) : 0u,
            g_execFlags, g_execEntryFlags);
    } else {
        Log("STUBEXECSELFTEST ok: the emitted %u bytes executed on this CPU - the stub's one "
            "argument arrived as EBP (the REAL handler ran the REAL fill on the synthetic "
            "engine and wrote the three names); the seven replayed bytes left EAX holding the "
            "DESCRIPTOR's address (%u below the frame, exactly what the site's own "
            "`8D 45 E8` says) and left the publisher's two arguments on the stack (arg2 = that "
            "descriptor, arg1 = the word at [ebp+8]); the continuation position was reached "
            "with ESP exactly EIGHT below the entry ESP - the stack `call 0x0048FF09` is about "
            "to consume - and with the entry flags; and neither the SEH chain nor the two "
            "sentinels above E moved. The COMPANION ROWS' presentation was driven through the "
            "same bytes as well: on the all-placeholder publish the two companions' rows took "
            "the ENGINE's own `Level 7`/`Level 20` texts (their own buffers) and all fourteen "
            "cells of the ONE neutral gear member, the host's place kept its identity sentinel, "
            "and the writer calls were exactly the names, the two level texts, the planned "
            "portraits and the fourteen cells", stubLen, kWrapDescDisp);
    }
    *detail = fail;
    return fail ? 0 : 1;
}

// The current session provider supplies these values; this test does not read files.
bool ProductPresentationSelfTest(unsigned* detail) {
    if (!detail) return false;
    *detail = 0u;
    AiCompanionState savedAi[kCompanionRows] = { g_ai[0], g_ai[1] };
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedInvalid = g_productSessionConfigInvalid;
    const char* savedConfigSrc = g_productSessionConfigSrc;
    const LssSessionStateV1 savedState = g_productSessionState;
    const bool savedSeen = g_productSessionStateSeen, savedGood = g_productSessionStateGood;
    const bool savedPresentation = g_productSessionPresentationAi;
    const unsigned savedGeneration = g_productSessionGeneration;
    const unsigned savedFreeze = g_productSessionFreezeGeneration;
    const char* savedFailure = g_productSessionFailure;
    const unsigned savedRow = g_aiRow, savedCustom = g_aiCustom;
    const bool savedRowSet = g_aiRowSet, savedCustomSet = g_aiCustomSet;
    const char* savedRowSrc = g_aiRowSrc; const char* savedCustomSrc = g_aiCustomSrc;
    const bool savedSeam = g_productSessionTestSeam;
    const bool savedPresent = g_productSessionTestProviderPresent;
    const bool savedQuery = g_productSessionTestQueryOk;
    const LssSessionStateV1 savedTestState = g_productSessionTestState;

    LssSessionStateV1 state = {};
    state.abi_version = LSS_SESSION_STATE_ABI_V1; state.struct_size = sizeof(state);
    state.phase = LSS_SESSION_EDITABLE; state.start_kind = LSS_START_NONE;
    state.global_mode = LSS_MODE_AI; state.generation = 1u;
    state.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
                     LSS_SNAPSHOT_CUSTOM_COMPLETE;
    state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    state.slots[0].level = 7u; state.slots[0].gear_count = 2u;
    state.slots[0].gear[0] = 1001u; state.slots[0].gear[1] = 1002u;
    lstrcpynA(state.slots[0].hero, "farseer", sizeof(state.slots[0].hero));
    state.slots[1].kind = LSS_SLOT_EMPTY; state.slots[1].fields = LSS_SLOT_HAS_KIND;
    g_productSessionRequired = 1u; g_productSessionConfigInvalid = false;
    g_productSessionTestSeam = true; g_productSessionTestProviderPresent = true;
    g_productSessionTestQueryOk = true; g_productSessionTestState = state;
    g_productSessionStateSeen = false;
    unsigned fail = 0u;
    AiLobbyView lobby; AiMatchIdentity match;
    if (!RefreshProductSession()) fail = 1u;
    else if (!AiResolveLobby(0u, (int)kAiSlotCustom, &lobby) || !lobby.identityKnown ||
             lobby.hero != 0 || lobby.level != 7u || !lobby.authoritative ||
             lobby.wargear != kAiWargearConfigured || lobby.wargearCount != 2u ||
             !lobby.wargearIds || lobby.wargearIds[0] != 1001u || lobby.wargearIds[1] != 1002u)
        fail = 2u;
    else if (!AiResolveLobby(0u, (int)kAiSlotRandom, &lobby) || lobby.identityKnown ||
             lobby.hero != kHostHeroNone || lobby.portrait != kAiRandomAvatarAsset ||
             lobby.level != 7u || lobby.authoritative || lobby.wargearCount != 0u)
        fail = 3u;
    else if (!AiResolveLobby(1u, (int)kAiSlotCustom, &lobby) || lobby.identityKnown ||
             lobby.hero != kHostHeroNone || lobby.portrait || lobby.authoritative ||
             lobby.level != kAiLevelDefault) fail = 4u;
    else if (AiResolveLobby(0u, (int)kAiSlotOpen, &lobby) ||
             AiResolveLobby(0u, (int)kAiSlotHuman, &lobby) ||
             AiResolveLobby(kCompanionRows, (int)kAiSlotCustom, &lobby)) fail = 5u;
    else if (!AiResolveMatch(0u, (int)kAiSlotRandom, 3, &match) || match.hero != 3 ||
             match.wargear != kAiWargearDefaultCompatible || match.wargearCount != 0u ||
             lstrcmpA(match.source, "random_roll") != 0) fail = 6u;
    else if (AiResolveMatch(0u, (int)kAiSlotRandom, -1, &match) ||
             AiResolveMatch(0u, (int)kAiSlotRandom, (int)kAiCustomHeroCount, &match)) fail = 7u;
    else if (!AiResolveMatch(0u, (int)kAiSlotCustom, -1, &match) || match.hero != 0 ||
             match.wargear != kAiWargearConfigured || match.wargearCount != 2u ||
             match.wargearIds[0] != 1001u || match.wargearIds[1] != 1002u ||
             AiResolveMatch(1u, (int)kAiSlotCustom, -1, &match)) fail = 8u;
    if (!fail) {
        g_productSessionTestProviderPresent = false;
        if (RefreshProductSession() || g_productSessionStateGood ||
            lstrcmpA(g_productSessionFailure, "provider_missing") != 0) fail = 9u;
    }
    for (unsigned c = 0; c < kCompanionRows; ++c) g_ai[c] = savedAi[c];
    g_productSessionRequired = savedRequired; g_productSessionConfigInvalid = savedInvalid;
    g_productSessionConfigSrc = savedConfigSrc; g_productSessionState = savedState;
    g_productSessionStateSeen = savedSeen; g_productSessionStateGood = savedGood;
    g_productSessionPresentationAi = savedPresentation; g_productSessionGeneration = savedGeneration;
    g_productSessionFreezeGeneration = savedFreeze; g_productSessionFailure = savedFailure;
    g_aiRow = savedRow; g_aiRowSet = savedRowSet; g_aiRowSrc = savedRowSrc;
    g_aiCustom = savedCustom; g_aiCustomSet = savedCustomSet; g_aiCustomSrc = savedCustomSrc;
    g_productSessionTestSeam = savedSeam; g_productSessionTestProviderPresent = savedPresent;
    g_productSessionTestQueryOk = savedQuery; g_productSessionTestState = savedTestState;
    *detail = fail;
    return fail == 0u;
}

} // namespace vp

// ===========================================================================
// 20. the exports: the loader's entry points, and the self-test host's
// ===========================================================================
extern "C" __declspec(dllexport) int VpSelfTest(char* detail, unsigned cap) {
    return vp::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int VpFillSelfTest(unsigned* detail) {
    return vp::FillSelfTest(detail);
}
extern "C" __declspec(dllexport) int VpStubExecSelfTest(unsigned* detail) {
    return vp::StubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) int VpProductSessionSelfTest(unsigned* detail) {
    return vp::ProductSessionSelfTest(detail);
}
extern "C" __declspec(dllexport) int VpInstall() { return vp::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void VpUninstall() { vp::Uninstall(); }
extern "C" __declspec(dllexport) int VpInstalled() { return vp::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) int VpDisabled() { return vp::g_disabled ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned VpRefusals() { return vp::g_refusals; }
extern "C" __declspec(dllexport) unsigned VpTailCalls() { return vp::g_tailCalls; }
extern "C" __declspec(dllexport) unsigned VpFills() { return vp::g_fills; }
extern "C" __declspec(dllexport) unsigned VpRowsFilled() { return vp::g_rowsFilled; }
extern "C" __declspec(dllexport) unsigned VpNamesWritten() { return vp::g_namesWritten; }
extern "C" __declspec(dllexport) unsigned VpImagesWritten() { return vp::g_imagesWritten; }
// THE IDENTITY RE-APPLY's own counters, so "the capture happened and what it carried" is
// readable from the module's outside as well as from its log line and the self-test's own
// readback (`IDENTITY` prints the per-field evidence, which the counters cannot).
extern "C" __declspec(dllexport) unsigned VpIdentCaptures() { return vp::g_identCaptures; }
extern "C" __declspec(dllexport) unsigned VpIdentUpdates() { return vp::g_identUpdates; }
extern "C" __declspec(dllexport) unsigned VpIdentCellsWritten() { return vp::g_identCellsWritten; }
// THE PER-ROW PORTRAIT's own counters: what the panel's `+0x14` was filled from, and how many
// times a duplicated portrait refused an update (which must stay 0 in a healthy run - it is the
// acceptance property's own counter).
extern "C" __declspec(dllexport) unsigned VpImageRowsTable() { return vp::g_imageRowsTable; }
extern "C" __declspec(dllexport) unsigned VpImageRowsEngine() { return vp::g_imageRowsEngine; }
extern "C" __declspec(dllexport) unsigned VpPortraitCollisions() { return vp::g_portraitCollisions; }
// THE HOST'S OWN ART: how many rows took the art the `hosthero` key declared. It must stay 0 with
// the key at its compiled default, and it is what proves from OUTSIDE the module that the key
// reached the panel rather than merely being parsed.
extern "C" __declspec(dllexport) unsigned VpHostArtRows() { return vp::g_hostArtRows; }
extern "C" __declspec(dllexport) const char* VpCompanionPortrait(unsigned index) {
    return (index < vp::kCompanionPortraitCount) ? vp::kCompanionTable[index].portrait : 0;
}
extern "C" __declspec(dllexport) unsigned VpGuardCount(unsigned guard) {
    return (guard < 16u) ? vp::g_guardCounts[guard] : 0u;
}
extern "C" __declspec(dllexport) const char* VpGuardName(unsigned guard) { return vp::GuardName((int)guard); }
// The verifier's own view of the contract, so it can check the module's pins against the
// image without parsing C++.
extern "C" __declspec(dllexport) unsigned VpSiteVa() { return vp::kSiteVa; }
extern "C" __declspec(dllexport) unsigned VpSiteSteal() { return vp::kSiteSteal; }
extern "C" __declspec(dllexport) unsigned VpResumeVa() { return vp::kResumeVa; }
extern "C" __declspec(dllexport) unsigned VpStubLength() { return vp::kStubLength; }
extern "C" __declspec(dllexport) unsigned VpGameStateTailVa() { return vp::kGameStateTailVa; }
extern "C" __declspec(dllexport) unsigned VpGameStateTailSteal() { return vp::kGameStateTailSteal; }
extern "C" __declspec(dllexport) unsigned VpBuildStub(unsigned char* out, unsigned stubVa) {
    return vp::BuildStub(out, stubVa);
}
extern "C" __declspec(dllexport) unsigned VpBuildSynthWideWriter(unsigned char* out, unsigned va) {
    return vp::BuildSynthWideWriter(out, va);
}
extern "C" __declspec(dllexport) unsigned VpBuildSynthNarrowWriter(unsigned char* out, unsigned va) {
    return vp::BuildSynthNarrowWriter(out, va);
}
extern "C" __declspec(dllexport) unsigned VpWideAssignVa() { return vp::kWideAssignVa; }
extern "C" __declspec(dllexport) unsigned VpNarrowAssignVa() { return vp::kNarrowAssignVa; }

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLobbyPartyPresentation(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "lobby_party_presentation_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLobbyPartyPresentation, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "lobby_party_presentation_module_mismatch"};
    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_LOBBY_PARTY_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "lobby_party_presentation_selftest_only"};
    const bool installed = vp::Install();
    if (installed && vp::g_installed) return {ComponentState::Ready, "lobby_party_presentation_ready"};
    if (installed && vp::g_disabled) return {ComponentState::Disabled, "lobby_party_presentation_disabled"};
    return {ComponentState::Failed, "lobby_party_presentation_install_refused"};
}
ComponentStatus StopLobbyPartyPresentation() {
    if (vp::g_installed || vp::g_stub)
        return {ComponentState::Failed, "lobby_party_presentation_quiescence_unproven"};
    return {ComponentState::Stopped, "lobby_party_presentation_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_LOBBY_PARTY_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[220];
            int ok = vp::SelfTest(detail, sizeof(detail));
            vp::LogInit();
            vp::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        vp::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        vp::Uninstall();
    }
    return TRUE;
}
#endif
