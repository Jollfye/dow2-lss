// Last Stand match participant identity adapter.
//
// The engine's session-to-race-manager synchronization reads each GameInfo
// slot's wide name at +0x04 and race name at +0x10. The slot vector has stride
// 0xA8, with its base and count at GameInfo +0x810/+0x814. A missing race or wide
// name cannot safely supply the engine's participant record.
//
// The entry hook at 0x0041B39A displaces the complete five-byte
// mov eax,0xF0EB7E instruction. Its stub preserves registers and flags, passes
// the GameInfo argument to the handler, replays the instruction and resumes at
// 0x0041B39F. The site is after the engine's slot builder and before this sync
// reads the same fields, so the builder cannot overwrite a completed identity.
//
// Native narrow assignment FUN_00410078 takes ECX = source and [esp+4] =
// destination, ret 4. Native wide assignment FUN_00419E80 takes ESI = source
// and [esp+4] = destination, ret 4. These writers preserve engine string
// ownership; the adapter does not install its own pointers in engine objects.
//
// Game-build identity, instruction windows, stub allocation and readback are
// checked before installing. At each hit, session, slot bounds, participant
// kind, source identity, pointer ranges and write ownership must be valid before
// a write. Host and already-valid non-target rows retain their native identity.
// The module's session-state writes are distinct from restoration of hook bytes.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../runtime/game_image/product_session_gate.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/services/diagnostics_sink.h"
#endif
#include "../../../core/match/match_runtime.h"
#include "../../../core/model/heroes/hero_identity.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace scn {

// ===========================================================================
// 1. constants - every VA here is re-read out of DOW2.exe by the build script
// ===========================================================================
const unsigned kImageBase    = 0x00400000u;
const unsigned kSizeOfImage  = 0x01375000u;
const unsigned kTimeStamp    = 0x57080767u;

// SOLO-only correction to the race-element publisher. The call at 0x00423286 passes five
// stack arguments plus the descriptor vector in EAX and the records vector in ECX. The wrapper
// changes only the builder's flags argument to 0x02 for a frozen SOLO manager whose record vector
// has a valid active extent; FUN_0079E880 then takes its existing count-bounded path.
const unsigned kDescriptorBuildSiteVa = 0x00423286u;
const unsigned char kDescriptorBuildSiteBytes[5] = { 0xE8, 0xF5, 0xB5, 0x37, 0x00 };
const unsigned kDescriptorBuilderVa = 0x0079E880u;
const unsigned kDescriptorCountRouteVa = 0x0079E8A2u;
const unsigned char kDescriptorCountRouteBytes[3] = { 0xF6, 0xC3, 0x0A };
const unsigned kDescriptorCountBoundVa = 0x0079E8A7u;
const unsigned char kDescriptorCountBoundBytes[3] = { 0x8B, 0x5D, 0x04 };
const unsigned kDescriptorFixedRouteVa = 0x0079E90Du;
const unsigned char kDescriptorFixedRouteBytes[3] = { 0xF6, 0x02, 0x60 };
const unsigned kDescriptorFixedBoundVa = 0x0079E958u;
const unsigned char kDescriptorFixedBoundBytes[3] = { 0x83, 0xFF, 0x08 };
const unsigned kDescriptorBuilderReturnVa = 0x0079E901u;
const unsigned char kDescriptorBuilderReturnBytes[3] = { 0xC2, 0x14, 0x00 };
const unsigned kDescriptorCapacity = 8u;
const unsigned kDescriptorRecordStride = 0x60u;
const unsigned kDescriptorRecordsFirstOff = 0x0Cu;
const unsigned kDescriptorRecordsCountOff = 0x10u;
const unsigned kDescriptorRecordsCapacityOff = 0x14u;
const unsigned kDescriptorRecordsInlineOff = 0x18u;
const unsigned kDescriptorFlagsCountMask = 0x0Au;
const unsigned kDescriptorFlagsFixedMask = 0x60u;

const unsigned kSiteVa       = 0x0041B39Au;
const unsigned kHookLen      = 5u;
const unsigned char kHookOpcode = 0xE9u;
const unsigned char kSiteBytes[5]   = { 0xB8, 0x7E, 0xEB, 0xF0, 0x00 };   // mov eax,0xF0EB7E
const unsigned kContVa       = 0x0041B39Fu;
const unsigned char kPrologBytes[5] = { 0xE8, 0x30, 0xFB, 0x98, 0x00 };   // call __EH_prolog

const unsigned kCountReadVa  = 0x0041B4F9u;
const unsigned char kCountReadBytes[6] = { 0x8D, 0x87, 0x14, 0x08, 0x00, 0x00 };
const unsigned kNameReadVa   = 0x0041B59Au;
const unsigned char kNameReadBytes[4] = { 0x8B, 0x77, 0x04, 0x8D };
const unsigned kRaceReadVa   = 0x0041B5B6u;
const unsigned char kRaceReadBytes[3] = { 0x8B, 0x47, 0x10 };

const unsigned kAccessorVa   = 0x00419FC1u;
const unsigned char kAccessorBytes[10] = { 0x69, 0xC0, 0xA8, 0x00, 0x00, 0x00,
                                           0x03, 0x87, 0x10, 0x08 };
const unsigned kWideAssignVa = 0x00419E80u;
const unsigned char kWideAssignBytes[6] = { 0x56, 0xFF, 0x15, 0x74, 0x7F, 0xF8 };
const unsigned kNarrowAssignVa = 0x00410078u;
const unsigned char kNarrowAssignBytes[6] = { 0x8B, 0xC1, 0x56, 0x8D, 0x70, 0x01 };

const unsigned kLocalHumanVa = 0x0108F948u;
const unsigned char kLocalHumanBytes[24] = {
    0x4C, 0x00, 0x6F, 0x00, 0x63, 0x00, 0x61, 0x00, 0x6C, 0x00, 0x20, 0x00,
    0x48, 0x00, 0x75, 0x00, 0x6D, 0x00, 0x61, 0x00, 0x6E, 0x00, 0x00, 0x00 };
const unsigned kAiLiteralVa  = 0x0108F960u;
const unsigned char kAiLiteralBytes[6] = { 0x41, 0x00, 0x49, 0x00, 0x00, 0x00 };

// The engine uses Unknown_Race as an unresolvable sentinel. A nonempty race
// string alone is therefore insufficient to identify a placeholder row.
const unsigned kUnknownRaceVa = 0x010CA850u;
const unsigned char kUnknownRaceBytes[13] = { 0x55, 0x6E, 0x6B, 0x6E, 0x6F, 0x77, 0x6E, 0x5F,
                                              0x52, 0x61, 0x63, 0x65, 0x00 };
const unsigned kUnknownRaceLen = 12u;      // "Unknown_Race" without its terminator

// The loading row reads the hero roster index from slot+0x1C and checks it
// against the type-7 heroPBG count; an invalid index selects neutral art.
// The art token is at group entry+0x628. This field controls art, while the
// race-name text is a separate slot field.
const unsigned kSlotHeroId      = 0x1Cu;  // dword; index into the type-7 heroPBG group (roster id)
const unsigned kSlotRaceId      = 0x28u;  // dword; the RACE id - NOT written (see the report/caveat)
const unsigned kHeroWriterVa    = 0x004A06A2u;
const unsigned char kHeroWriterBytes[6] = { 0x8B, 0x45, 0x08, 0x8B, 0x70, 0x1C };
const unsigned kHeroWriterCallVa = 0x004A1961u;    // the ONLY call site (the loading row builder)
const unsigned char kHeroWriterCallBytes[5] = { 0xE8, 0xE9, 0xEC, 0xFF, 0xFF };
const unsigned kHeroRowBuildVa  = 0x004A183Eu;      // the row build itself (3 LOAD_Game)
const unsigned char kHeroRowBuildBytes[8] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x0C, 0x03, 0x00 };
const unsigned kHeroRangeVa     = 0x004A06B8u;
const unsigned char kHeroRangeBytes[2] = { 0x3B, 0xF0 };        // cmp esi,eax
const unsigned char kHeroRangeJumpBytes[2] = { 0x73, 0x54 };    // jae 0x004A0710
const unsigned kHeroNeutralVa   = 0x004A0710u;
const unsigned char kHeroNeutralBytes[5] = { 0x68, 0xE0, 0x83, 0x09, 0x01 };  // push mp_status_random
const unsigned kHeroStride      = 0x880u;
const unsigned kHeroArtOff      = 0x628u;
const unsigned kHeroGroupVa     = 0x004458A4u;                  // PropertyBagGroupManager::GetGroup(7,0)
const unsigned char kHeroGroupBytes[6] = { 0x53, 0x56, 0x57, 0x8B, 0x3D, 0x30 };
// The group accessor ends in a plain ret: the caller owns its argument bytes.
// It must be called as cdecl so the stack frame remains balanced.
const unsigned kHeroGroupRetVa  = 0x004458DEu;
const unsigned char kHeroGroupRetBytes[1] = { 0xC3 };
const unsigned kHeroGroupBeginOff = 0x04u;  // the returned group: begin +0x04, end +0x08
const unsigned kHeroGroupEndOff   = 0x08u;
const unsigned kHeroBuilderHumanVa = 0x00446824u;
const unsigned char kHeroBuilderHumanBytes[5] = { 0x89, 0x46, 0x1C, 0x8B, 0x85 };
const unsigned kHeroBuilderOtherVa = 0x0044684Fu;
const unsigned char kHeroBuilderOtherBytes[5] = { 0x89, 0x46, 0x1C, 0x8B, 0x43 };
const unsigned kHeroPristineVa  = 0x0041A815u;
const unsigned char kHeroPristineBytes[6] = { 0x83, 0x48, 0x1C, 0xFF, 0xE8, 0xB0 };
const unsigned kLoadArtPrefixVa = 0x010983F4u;   // "DATA:ui/textures/generic/fe/game_load/"
const unsigned char kLoadArtPrefixBytes[18] = {
    0x44, 0x41, 0x54, 0x41, 0x3A, 0x75, 0x69, 0x2F, 0x74, 0x65, 0x78, 0x74, 0x75, 0x72, 0x65,
    0x73, 0x2F, 0x67 };
const unsigned kRandomKeyVa     = 0x010983E0u;   // "mp_status_random"
const unsigned char kRandomKeyBytes[16] = {
    0x6D, 0x70, 0x5F, 0x73, 0x74, 0x61, 0x74, 0x75, 0x73, 0x5F, 0x72, 0x61, 0x6E, 0x64, 0x6F,
    0x6D };
const unsigned kRandomLocVa     = 0x008AD7D6u;   // the localisation token the neutral arm resolves

// The engine's own RNG seed, stored by the match-setup dispatcher (`mov [edi+0xD78],eax` at
// `0x00447496`, right after `srand`). The `auto` draw is mixed from THIS value - the engine's own
// randomness - and never from a mod-invented list; an absent/zero seed falls back to the row's own
// address, which is still this run's, never a constant.
const unsigned kGiSeedOff       = 0xD78u;
const unsigned char kSeedStoreBytes[6] = { 0x89, 0x87, 0x78, 0x0D, 0x00, 0x00 };

// The companion identity store is read-only; an absent hero key writes nothing.
const char* const kAiConfigRelPath = "lss\\ai_identity_config.ini";
const char* const kWorkspaceMarker = "\\dow2-last-stand\\";
const char* const kAiHeroKey1      = "ai1.hero";
const char* const kAiHeroKey2      = "ai2.hero";
// Each slot's kind declaration determines whether its match identity may be
// steered. Kind and hero values come from the same read-only identity store.
//
//   * ABSENT          -> today's behaviour, byte for byte: the id is written (or not) exactly as the
//                        compiled default and the value say. This is the compatibility contract - the
//                        shipped store and the armed CASE A/D shapes carry no `kind` key at all;
//   * `AI_CUSTOM`     -> the slot is an AI companion with a concrete identity: the id may be written;
//   * `AI_RANDOM`     -> the slot is an AI companion whose hero the ENGINE rolls: `none`/absent and
//                        `auto` are its own values, and an EXPLICIT id contradicts the declaration -
//                        refused by name (`config_kind_key_conflict`), nothing written, so the slot
//                        really does behave as the roll it declared;
//   * `OPEN`/`HUMAN`  -> NOT an AI companion this module may steer. `aikind_slot_not_ai`, nothing
//                        written: spawning a hero for a slot the operator declared empty (or a real
//                        player's place) is the one thing the declaration forbids;
//   * UNREADABLE      -> the slot is INERT (`config_kind_unknown`, `config_kind_not_slot`,
//                        `config_malformed`): a declaration this build cannot read is never steered,
//                        and it never falls back to the absent case.
//
// A value this module accepts is one the party presentation reader also accepts: the same case-insensitive
// tokens and the same 31-byte value bound (`kAiValMax`), so the two modules cannot disagree about a
// slot's mode. Nothing here writes the key, and no branch of it can write a game value.
const char* const kAiKindKey1      = "ai1.kind";
const char* const kAiKindKey2      = "ai2.kind";
const unsigned kAiKindOpen         = 0u;
const unsigned kAiKindHuman        = 1u;
const unsigned kAiKindCustom       = 2u;
const unsigned kAiKindRandom       = 3u;
const unsigned kAiKindAbsent       = 0xFFFFFFF0u;   // the key is not there: the legacy behaviour
const unsigned kAiKindInert        = 0xFFFFFFF1u;   // present but unreadable: the slot is INERT
// Which refusal an unreadable value carries, kept apart exactly as party presentation keeps them apart (`SOLO`
// is a real preset of this product, not an unknown word).
const char* const kAiKindWhyUnknown   = "config_kind_unknown";
const char* const kAiKindWhyNotSlot   = "config_kind_not_slot";
const char* const kAiKindWhyMalformed = "config_malformed";
// The two refusals THIS module adds, in its own `aihero_*`-beside-the-config-name idiom: the slot
// declares it is not an AI companion (`aikind_slot_not_ai`), or it declares the engine's own roll
// beside a pinned id (`config_kind_key_conflict`, the SAME name party presentation reports for the same
// contradiction, because one condition must have one name).
const char* const kRejectAiKindSlot     = "aikind_slot_not_ai";
const char* const kRejectAiKindConflict = "config_kind_key_conflict";
// ... and the THIRD one: a declared-`OPEN`/`HUMAN` row keeps the ENGINE'S OWN race and name
// through the row completion. It is its own name and not `aikind_slot_not_ai`, because the two are
// different facts about a run: one says "no hero id was committed to this row", the other says "this
// module wrote no IDENTITY into this row at all" - and a case log must be able to read which of them
// happened (the same reason the two above are spelled apart).
const char* const kRejectShapeKind      = "aikind_shape_not_ai";
// ... and the FOURTH, for the READ-BACK of a held row: the completion promised to leave the
// engine's own race and name alone, and this is the name a violation of that promise is refused
// under. It is separate from `slot_readback` because the two verify different claims - "the bytes I
// wrote are there" and "the bytes I did NOT write are still the engine's" - and a case log that could
// not tell them apart could not say which one failed.
const char* const kRejectShapeKept      = "aikind_shape_changed";
const unsigned kAiKeyMax           = 63u;    // the longest key the parser will consider
const unsigned kAiValMax           = 31u;    // the longest value it will consider
const unsigned kAiMaxLine          = 255u;
const unsigned kAiMaxRead          = 4095u;
const unsigned kAiHeroNone         = 0xFFFFFFFFu;   // `none`: write nothing
const unsigned kAiHeroAuto         = 0xFFFFFFFEu;   // `auto`: one draw from the engine's own roster
const unsigned kAiHeroUnset        = 0xFFFFFFFDu;   // the key is absent / malformed
const unsigned kAiHeroMaxExplicit  = 7u;            // the engine's own roster ids are 0..7

// Spawn identity seam: use the committed loading-row identity for the match.
// The committed row identity decides what the LOADING screen DRAWS; this seam makes the
// SPAWNED companion use that SAME identity instead of the mission's own SCAR roll. The roll is
// the engine's `World_GetRand(min, max)`; the mission's own SCAR call is
//
//     local hero = heroData[World_GetRand(1, #heroData)]     -- survive\data\heroes.scar:482
//
// and in the mounted 005_laststand table `#heroData == 8`, i.e. the call is `World_GetRand(1, 8)`.
//
// WHY THE WINDOW IS 0x008D1CB4 AND NOT THE EPILOGUE 0x008D1CBC. `World_GetRand`'s exit is
//
//   0x008D1CB4  F3 0F 5C CB        subss   xmm1,xmm3     <- THIS SITE (8 bytes = two whole insns)
//   0x008D1CB8  F3 0F 2C C1        cvttss2si eax,xmm1   ; EAX = the drawn OFFSET
//   0x008D1CBC  03 C7              add     eax,edi      ; + MIN
//   0x008D1CBE  5F                 pop     edi          ;   (7 bytes, 0x008D1CBC..0x008D1CC2)
//   0x008D1CBF  5E                 pop     esi
//   0x008D1CC0  C2 08 00           ret     8
//
// so the seam window ENDS cleanly before the final add/epilogue instructions.
// At the seam EDI = MIN (`mov edi,[esp+0xC]` at 0x008D1C26 - the function's own arg1) and
// ESI = RANGE = MAX-MIN (`sub esi,edi` at 0x008D1C80 is its last writer). The stub replays both stolen
// instructions VERBATIM - so the engine's own draw still happens and the RNG advances exactly as
// vanilla, which is what keeps the twelve wargear draws that follow the hero pick unchanged - and
// then rewrites only EAX (the OFFSET the engine is about to add MIN to) with the value the handler
// answers. Control then continues at 0x008D1CBC.
const unsigned kGetRandSiteVa   = 0x008D1CB4u;   // the two floats-to-offset instructions
const unsigned kGetRandSiteLen  = 8u;
const unsigned char kGetRandSiteBytes[8] = { 0xF3, 0x0F, 0x5C, 0xCB,     // subss xmm1,xmm3
                                             0xF3, 0x0F, 0x2C, 0xC1 };   // cvttss2si eax,xmm1
const unsigned kGetRandContVa   = 0x008D1CBCu;   // `add eax,edi` - the engine's own epilogue
const unsigned char kGetRandContBytes[7] = { 0x03, 0xC7, 0x5F, 0x5E, 0xC2, 0x08, 0x00 };
const unsigned kGetRandEntryVa  = 0x008D1C20u;   // `World_GetRand`'s entry (evidence, not a site)
const unsigned char kGetRandEntryBytes[10] = { 0x56, 0x8B, 0x74, 0x24, 0x0C,
                                               0x57, 0x8B, 0x7C, 0x24, 0x0C };
const unsigned kGetRandZeroRangeVa = 0x008D1C3Cu;  // the `min == max` early return: `mov eax,edi`
const unsigned char kGetRandZeroRangeBytes[7] = { 0x8B, 0xC7, 0x5F, 0x5E, 0xC2, 0x08, 0x00 };
                                                   // ...so min == max NEVER reaches the seam
const unsigned char kGetRandDetourOpcode = 0xE9u;  // optional continuation detour opcode at kGetRandContVa
const unsigned char kGetRandSiteTail[3] = { 0x90, 0x90, 0x90 };  // NOPs after `E9 rel32`
// THE HERO PICK'S SHAPE, pinned: `World_GetRand(1, 8)` -> MIN 1 and RANGE 7. min == max never
// reaches the seam (the function answers MIN at 0x008D1C3C without drawing), so the hero pick can
// only ever arrive with a NON-ZERO range.
const unsigned kHeroOrdinalMin   = 1u;    // the SCAR call's first argument
const unsigned kHeroTableCount   = 8u;    // `#heroData` in the mounted 005_laststand table
static_assert(kHeroTableCount == lss::kHeroCount, "mission and companion roster counts differ");
const unsigned kHeroOrdinalRange = kHeroTableCount - kHeroOrdinalMin;   // 7 == 8 - 1
// THE INDEX -> ORDINAL RELATION, MEASURED, NEVER GUESSED. `slot+0x1C` is an index into the
// engine's own type-7 heroPBG group, whose order the engine itself prints in the run's
// `warnings.txt` (`LastStand -- Adding heroPBG <sbp> at index N`):
//
//   index 0 farseer_hero         1 mekboy_hero          2 tactical_marine_hero
//         3 hive_tyrant_hero     4 chaos_sorcerer_hero  5 ig_commander_hero
//         6 commander_hero (Tau) 7 necron_overlord_hero
//
// The SCAR draw returns a 1-BASED ORDINAL into `heroData`, and the mounted `heroes.scar` orders
// that table DIFFERENTLY (its eight `sbp` lines sit at file offsets 4, 64, 123, 182, 240, 294,
// 354, 419):
//
//   ordinal 1 chaos_sorcerer_hero  2 farseer_hero        3 tactical_marine_hero
//           4 mekboy_hero          5 hive_tyrant_hero     6 ig_commander_hero
//           7 commander_hero (Tau) 8 necron_overlord_hero
//
// Roster order and mission heroData order differ. The table maps each roster
// index to its one-based mission ordinal for the supported eight-entry roster.
const unsigned kHeroOrdinalOfRosterIndex[kHeroTableCount] = {
    2u,   // 0 farseer_hero         -> heroData[2]
    4u,   // 1 mekboy_hero          -> heroData[4]
    3u,   // 2 tactical_marine_hero -> heroData[3]
    5u,   // 3 hive_tyrant_hero     -> heroData[5]
    1u,   // 4 chaos_sorcerer_hero  -> heroData[1]
    6u,   // 5 ig_commander_hero    -> heroData[6]
    7u,   // 6 commander_hero (Tau) -> heroData[7]   <- MEASURED (draw 7 -> Tau)
    8u    // 7 necron_overlord_hero -> heroData[8]   <- MEASURED (draw 8 -> Necron)
};
const unsigned kAiHeroUncommitted = 0xFFFFFFFFu;   // the pristine `or dword [eax+0x1C],-1`
// The seam's own page layout (the FIFTH emitted stub; the page is 0x1000 bytes and the four
// earlier stubs end at page+0xC4).
const unsigned kGetRandStubOff     = 0x100u;
const unsigned kGetRandHandlerSlot = 0xE0u;
const unsigned kGetRandStubLen     = 33u;
// Product mode installs a dynamic name hook even when the legacy per_player switch is OFF. The
// handler returns the sentinel only when the frozen-local gate is unavailable; this stub then replays
// the original `mov eax,edi ; call 0x0079FF20` before the native resume.
const unsigned kProductNameStubOff = 0x200u;
const unsigned kProductNameHandlerSlot = 0x240u;
const unsigned kProductNameStubLen = 35u;
const unsigned kProductNameCmpOff = 12u;
const unsigned kProductNameJneOff = 15u;
const unsigned kProductNameNativeMovOff = 17u;
const unsigned kProductNameNativeCallOff = 19u;
const unsigned kProductNameStoreOff = 24u;
const unsigned kProductNamePopfdOff = 28u;
const unsigned kProductNamePopadOff = 29u;
const unsigned kProductNameResumeJmpOff = 30u;
const unsigned kProductNameFallbackSentinel = 1u;
const unsigned kNativeNameResolverVa = 0x0079FF20u;
// The wrapper is page-local so the engine callsite always reaches it through a checked rel32.
// Its helper slot and emitted bytes occupy unused space after the product-name stub.
const unsigned kDescriptorWrapperOff = 0x250u;
const unsigned kDescriptorHandlerSlot = 0x2C0u;
const unsigned kDescriptorWrapperLen = 69u;
const unsigned kDescriptorForceFlags = 0x02u;
const unsigned kDescriptorHandlerCallOff = 15u;
const unsigned kDescriptorNativeCallOff = 60u;
static_assert(kProductNameStubOff + kProductNameStubLen <= kProductNameHandlerSlot,
              "the product name stub does not reach its handler slot");
static_assert(kProductNameStubOff >= kGetRandStubOff + kGetRandStubLen,
              "the product name stub follows the spawn identity stub");
static_assert(kProductNameCmpOff == 12u && kProductNameJneOff == 15u &&
              kProductNameStoreOff == 24u && kProductNameResumeJmpOff + 5u == kProductNameStubLen,
              "the product name stub's dispatch and resume offsets are pinned");
const unsigned kGetRandStubRepOff  = 2u;    // the two replayed instructions, verbatim
const unsigned kGetRandStubPushOff = 10u;   // 50  push eax  (the engine's own OFFSET)
const unsigned kGetRandStubPush2Off= 11u;   // 56  push esi  (ESI = RANGE)
const unsigned kGetRandStubPush3Off= 12u;   // 57  push edi  (EDI = MIN)
const unsigned kGetRandStubCallOff = 13u;   // FF 15 <abs32 -> page + kGetRandHandlerSlot>
const unsigned kGetRandStubAddOff  = 19u;   // 83 C4 0C   (cdecl: three arguments dropped)
const unsigned kGetRandStubStoreOff= 22u;   // 89 44 24 20  (pushad's saved-EAX slot)
const unsigned kGetRandStubPopfdOff= 26u;   // 9D
const unsigned kGetRandStubPopadOff= 27u;   // 61  -> EAX = the answer the handler returned
const unsigned kGetRandStubJmpOff  = 28u;   // E9 rel32 -> kGetRandContVa
const unsigned kGetRandMaxLines    = 16u;   // a hard bound on the seam's own log lines
const unsigned kGetRandMaxCalls    = 0x40000000u;  // a runaway guard on the call counter

// The slot table, pinned by kAccessorBytes / kNameReadBytes / kRaceReadBytes above.
const unsigned kGiSlotsPtr   = 0x810u;    // [gi+0x810] = the slot array base
const unsigned kGiSlotCount  = 0x814u;    // [gi+0x814] = the slot count
const unsigned kSlotStride   = 0xA8u;
const unsigned kSlotType     = 0x00u;     // dword; 0 == the local human (FUN_0044CC8F writes 0/1)
const unsigned kSlotWideName = 0x04u;     // basic_string<wchar_t> {start, finish, capacity}
const unsigned kSlotRaceName = 0x10u;     // basic_string<char>     {start, finish, capacity}

// The host's scenario: the rows below his own, and their names, in row order.
const unsigned kTargetCount        = 2u;
const unsigned kTargetSlots[2]     = { 1u, 2u };
const wchar_t* const kCompanion[2] = { L"AI Companion 1", L"AI Companion 2" };
// Every other non-human row gets a generic name; rows 1 and 2 keep the numbered ones the host asked
// for. The name only has to be non-empty for the engine (the hero's display name comes from the
// GameInfo slot itself), so a generic name for rows >= 3 is honest rather than a guess.
const wchar_t* CompanionName(unsigned idx) {
    static const wchar_t kGeneric[] = L"AI Companion";
    return (idx >= 1u && idx <= kTargetCount) ? kCompanion[idx - 1u] : kGeneric;
}
// The race-manager handles the census reads: `[0x01335678]` is the 12-byte handle, `[handle+4]` the
// gm object, and both vectors are `stlexsmallvector` instances (first/count/capacity + inline buffer).
const unsigned kGmHandleVa       = 0x01335678u;
const unsigned kGmPtrOff         = 0x04u;
const unsigned kRecordsFirstOff  = 0x0Cu;
const unsigned kRecordsCountOff  = 0x10u;
const unsigned kRecordsCapOff    = 0x14u;
const unsigned kElementStride    = 12u;
const unsigned kElementsFirstOff = 0x320u;
const unsigned kElementsCountOff = 0x324u;
const unsigned kElementsCapOff   = 0x328u;
const unsigned kCensusMax        = 8u;
const unsigned kMinSlots           = 3u;   // Last Stand is a three-row party
const unsigned kMaxSlots           = 8u;   // the GameInfo vector's own initial capacity
const unsigned kMaxRaceNameLen     = 64u;

// When Player+0xC is empty, the native fallback may read an unconstructed
// record name. The constant-name patch supplies a safe wide string at the
// fetch site; the native setter still applies it. Players with names skip it.
const unsigned kNameFetchVa    = 0x007E7472u;   // mov eax,edi ; call 0x0079FF20
const unsigned kNameFetchLen   = 7u;
const unsigned char kNameFetchBytes[7] = { 0x8B, 0xC7, 0xE8, 0xA7, 0x8A, 0xFB, 0xFF };
const unsigned kNameEmptyVa    = 0x007E745Fu;   // jne 0x007E749B - "the Player already has a name"
const unsigned char kNameEmptyBytes[2] = { 0x75, 0x3Au };
const unsigned kNameResumeVa   = 0x007E7479u;   // mov ecx,eax - the patch resumes exactly here
const unsigned char kNameResumeBytes[2] = { 0x8B, 0xC8u };
const unsigned kPlayerVtblVa   = 0x010D033Cu;   // the Player vtable the warning probe also reports
const unsigned kPlayerNameSetterOff = 0x10u;    // [vtbl+0x10] = the engine's own name setter
const unsigned kPlayerNameSetterVa  = 0x007E4EC0u;
const unsigned char kPlayerNameSetterBytes[6] = { 0x83, 0xEC, 0x08, 0x8B, 0x44, 0x24 };
const wchar_t kPlayerWideName[] = L"AI Companion";

// The optional per-player name handler resolves the matching slot name so the
// host and the two companions retain their distinct names.
// THE FIX. The site answers PER PLAYER: a 7-byte `E9 rel32 90 90` jumps to a stub that pushes the
// live `Player` (EBX - the displaced code's own `mov ecx,ebx` at `0x007E746C` proves EBX holds it)
// and calls a handler which resolves THAT player's own slot name with the engine's own lookup,
// re-implemented guarded: `GI = *(0x01335A78) + 0x118`, scan `slot+0x9C == Player::GetID()`, return
// `*(wchar_t**)(slot+0x04)`. That is exactly what `Misc_GetPlayerNameLocalized` (`0x004402EA`) does
// (`0x41A00B` walks `[GI+0x810]`/`[GI+0x814]` with stride `0xA8` comparing `[slot+0x9C]`, `0x419FCE`
// is the checked `slots + i*0xA8` accessor, and `0x00440323` pushes `[slot+0x04]`) - the slot name
// the SCAR side already reads through `Misc_GetPlayerNameLocalized`.
//
// WHAT IT WRITES: NOTHING. The handler only reads `Player`, the `GameInfo` slot table and a
// `basic_string`'s data pointer, and returns a pointer - to an engine-owned slot name or to this
// module's own literal. The engine's own setter (`0x007E4EC0`, vtable `+0x10`) then COPIES the string
// into the `Player`, exactly as it did for the (a0) constant.
//
// THE INVARIANT THE RESUME RESTS ON: **the handler's answer is NEVER NULL and never unreadable.**
// `NameResolveForPlayer` seeds its result with the module's own wide literal and every one of its
// nine refusal paths leaves that seed (or the engine's own slot name) in place, so the single exit
// returns a pointer `0x007E7480 mov dx,[ecx]` can always walk. That is why the stub needs no
// null-check and no branch: a later edit to a refusal path that let a NULL or a wild pointer out
// would break the resume, so that seed-and-refuse structure is the contract, not a detail. (The
// branch that WOULD have been needed - "if the answer is null, run the engine's own block" - is dead
// code by this invariant and could not fit anyway: the 23-byte stub ends at page +0xBF and
// `kNameHandlerSlot` is the very next dword at page +0xC0.)
//
// The handler validates pointers, Player vtable and a bounded slot walk. Any
// unreadable or unverified step returns the module's constant fallback.
const unsigned kNameJumpLen     = 7u;        // the same seven bytes the (a0) patch occupies
const unsigned char kNameJumpTail[2] = { 0x90, 0x90 };   // two NOPs after `E9 rel32`
const unsigned kNameStubOff     = 0xA8u;     // inside the module's own stub page, past site 4
// The name stub passes the Player in EBX to the handler. The continuation at
// 0x007E7479 consumes EAX and dereferences the result, so the stub stores the
// handler's answer into pushad's saved-EAX slot before popad. The slot is
// [esp+0x20] after argument cleanup; 0x24 would corrupt the engine frame.
const unsigned kNameStubLen     = 23u;       // pushad,pushfd,push ebx,call,add,store,popfd,popad,jmp
const unsigned kNameStubPushOff = 2u;        // 53         push ebx  <- THE LIVE Player
const unsigned kNameStubPushLen = 1u;        // 53
const unsigned kNameStubCallOff = 3u;        // FF 15 <abs32 -> pageVa + kNameHandlerSlot>
// The resume contract, as arithmetic rather than as a copied number: the stub is entered by a `jmp`,
// so ESP at entry (E) is the engine's own; `pushad` writes EIGHT slots at E-4 (EAX) down to E-32
// (EDI), the saved EAX being the TOP one; `pushfd` puts the flags at E-36; `push ebx` pushes the
// argument at E-40 and the `call` its return address at E-44; the handler is cdecl and cleans
// nothing, so `add esp,4` drops the argument and leaves ESP at E-36 - from which the saved EAX is
// (E-4) - (E-36) = 32 = 0x20. A `static_assert` pins that chain, and the emitted bytes are read back
// by the build's cross-check and by the guard self-test.
const unsigned kNameStubStoreOff = 12u;      // 89 44 24 20   mov [esp+0x20],eax  (pushad's EAX slot)
const unsigned kNameStubStoreDisp = 0x20u;   // 4 (pushfd) + 7 (the pushad slots below the saved EAX) * 4
const unsigned kNameStubStoreLen = 4u;       // 89 44 24 disp8
const unsigned kNameStubAddOff  = 9u;        // 83 C4 04
const unsigned kNameStubPopfdOff = 16u;      // 9D
const unsigned kNameStubPopadOff = 17u;      // 61   <- restores the ANSWER written at kNameStubStoreOff
const unsigned kNameStubJmpOff  = 18u;       // E9 <rel32 -> kNameResumeVa>   (the (a0) resume point)
const unsigned kNameHandlerSlot = 0xC0u;     // the page dword this stub's `call [abs32]` reads

// --- the ENGINE'S OWN SLOT LOOKUP, re-implemented guarded (the per-player answer rests on it) -----
// `0x41A00B(GameInfo, playerId)` -> the slot index whose `+0x9C` equals the id, `-1` when none does.
// `0x419FCE(GameInfo, index)` -> the bounds-checked `slots + i*0xA8`. Both are pinned as windows, so
// a differently built engine refuses at INSTALL instead of being walked wrongly at run time.
const unsigned kGiGlobalVa   = 0x01335A78u;   // the GameInfo container global the engine reads
const unsigned kGiInContainer = 0x118u;       // GameInfo = *(0x01335A78) + 0x118 (NOT a GI field)
const unsigned kSlotPlayerId = 0x9Cu;         // dword; the slot's PLAYER ID (the join key)
const unsigned kPlayerIdOff  = 0x08u;         // dword; Player::GetID() == `mov eax,[ecx+8]`
// The engine invokes Player::GetID through [vtbl+8]; the accessor reads the id
// at Player+0x08. The handler reads this field only after validation.
const unsigned kPlayerGetIdCallVa = 0x007E74A9u;
const unsigned char kPlayerGetIdCallBytes[15] = {
    0x8B, 0x42, 0x08,             // 0x007E74A9  mov eax,[edx+8]    [vtbl+8] = Player::GetID()
    0x8B, 0x3D, 0x78, 0x56, 0x33, 0x01,   // 0x007E74AC  mov edi,[0x01335678]  the manager handle
    0x6A, 0x00,                   // 0x007E74B2  push 0             GetID's argument
    0x8B, 0xCB,                   // 0x007E74B4  mov ecx,ebx        this = the Player
    0xFF, 0xD0                    // 0x007E74B6  call eax           -> EAX = the player id
};
const unsigned kSlotScanVa   = 0x0041A00Bu;   // the engine's own scan: `mov ecx,[edx+0x814]`
const unsigned char kSlotScanBytes[20] = {
    0x8B, 0x8A, 0x14, 0x08, 0x00, 0x00,             // mov ecx,[edx+0x814]   GI->slotCount
    0x81, 0xC2, 0x10, 0x08, 0x00, 0x00,             // add edx,0x810         GI->slots
    0x69, 0xC9, 0xA8, 0x00, 0x00, 0x00,             // imul ecx,ecx,0xA8     stride
    0x56, 0x8B                                      // push esi ; mov esi,[edx]
};
const unsigned kSlotScanCmpVa = 0x0041A02Eu;   // `8B 90 9C 00 00 00`  mov edx,[eax+0x9C]
const unsigned char kSlotScanCmpBytes[6] = { 0x8B, 0x90, 0x9C, 0x00, 0x00, 0x00 };
const unsigned kSlotAccessorVa = 0x00419FCEu;  // `3B B7 14 08 00 00`  cmp esi,[edi+0x814]
const unsigned char kSlotAccessorBytes[6] = { 0x3B, 0xB7, 0x14, 0x08, 0x00, 0x00 };

// The [names] per_player setting selects the constant fallback (default 0) or
// the per-player name handler (1).
const char* const kNamesConfigRelPath = "lss\\scenario_config.ini";
const char* const kNamesSection       = "names";
const char* const kNamesKey           = "per_player";
const unsigned kNamesConfigDefault    = 0u;

// Race and name accessors resolve player IDs through elements into records.
// Record completion runs after both vectors exist and before those accesses.
// It writes only the race dword at record+0x14; the string at +0x04 may not
// be constructed and must not be assigned.
const unsigned kRecSiteVa    = 0x007E73D0u;   // FUN_007E73D0 entry
const unsigned kRecSiteLen   = 6u;            // push ebp ; mov ebp,esp ; and esp,-8
const unsigned char kRecSiteBytes[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8 };
const unsigned kRecContVa    = 0x007E73D6u;   // the instruction after the stolen prologue
const unsigned char kRecContBytes[2] = { 0x6A, 0xFF };
const unsigned kRecStubOff      = 0x40u;      // inside the module's own stub page, away from site 1
const unsigned kRecHandlerSlot  = 0x60u;      // the dword this stub's `call [abs32]` reads
const unsigned kRecStubLen      = 21u;        // pushad,pushfd,call,popfd,popad,6 stolen,jmp
const unsigned kRecCallOff      = 2u;         // FF 15 <abs32>
const unsigned kRecPopfdOff     = 8u;         // 9D
const unsigned kRecPopadOff     = 9u;         // 61
const unsigned kRecMovOff       = 10u;        // the six displaced bytes, verbatim
const unsigned kRecJmpOff       = 16u;        // E9 <rel32 -> kRecContVa>
const unsigned kRecordStride    = 96u;        // the 96-byte record
const unsigned kRecordRaceIdOff = 0x14u;      // the race id dword inside a record

// The start gate compares the member count filled by MatchInternal::vtbl+0x0C.
// The getter's out vector is {begin, capacity, count} and count is at +0x08.
// The gate keeps this count in its frame. The getter tail at 0x005F6EA6
// still has the out vector as its second argument and replays pop edi,
// pop esi, ret 8; the latch reads that count without modifying the vector.
const unsigned kMemGetterVa        = 0x005F6E60u;   // MatchInternal::vtbl+0x0C
const unsigned kMemSiteVa          = 0x005F6EA6u;   // pop edi (the getter's tail)
const unsigned kMemSiteLen         = 5u;
const unsigned char kMemSiteBytes[5] = { 0x5F, 0x5E, 0xC2, 0x08, 0x00 };  // pop edi/pop esi/ret 8
// The getter's own entry, pinned as evidence that the tail site belongs to it (cross-checked against
// the image by the build; `push esi ; mov esi,[esp+0xC] ; mov ecx,[esi+8]`).
const unsigned kMemGetterLen = 8u;
const unsigned char kMemGetterBytes[8] = { 0x56, 0x8B, 0x74, 0x24, 0x0C, 0x8B, 0x4E, 0x08 };
const unsigned kMemOutCountOff     = 0x08u;   // out vector: begin +0x00, capacity +0x04, COUNT +0x08
const unsigned kMemStubOff         = 0x80u;   // inside the module's own stub page, past site 3
const unsigned kMemHandlerSlot     = 0xA0u;
const unsigned kMemStubLen         = 22u;     // pushad,pushfd,push arg,call,add,popfd,popad,5 stolen
const unsigned kMemStubPushOff     = 2u;      // FF 74 24 34 - the getter's own arg2, from the stack
const unsigned kMemStubPushDisp    = 0x34u;   // 36 (pushad+pushfd) + 0x10 (arg2 at the site)
const unsigned kMemStubCallOff     = 6u;      // FF 15 <abs32 -> page + kMemHandlerSlot>
const unsigned kMemStubAddOff      = 12u;     // 83 C4 04
const unsigned kMemStubPopfdOff    = 15u;     // 9D
const unsigned kMemStubPopadOff    = 16u;     // 61
const unsigned kMemStubMovOff      = 17u;     // the five displaced bytes, verbatim (ends in `ret 8`)

// --- THE SESSION-SHAPE GUARD (section 8b): the two fields of the ALLOW-LIST ---
// The rule, shared with start eligibility's copy of it (its section 8c), is
//     proceed  <=>  the gate's own member count == 1
//                   AND the persistent session table's count == 0
// with the same four refusal names and the same offsets the game-state telemetry publishes:
// `session + 0x1D8` (base) / `session + 0x1E0` (COUNT), where `session` is
// `RLink::MatchInternal` = `[0x01335030] + 0x1908` - the object the gate loads
// itself (`call [eax+0x24]` -> `0x004C9030` -> `0x00548060` = `add eax,0x1908`),
// so this module reads the gate's OWN session object without calling anything.
const unsigned kSessionGlobalVa         = 0x01335030u;
const unsigned kSessionMatchInternalOff = 0x1908u;
const unsigned kSessionTableBaseOffset  = 0x1D8u;
const unsigned kSessionTableCountOffset = 0x1E0u;
const unsigned kShapeMemberCount        = 1u;
const unsigned kShapeSessionCount       = 0u;
const unsigned kMaxMemberCountLines     = 4u;    // bounded logging for the latch
// The three-row bound is ordinal, not proof of ally ownership. The completion
// operates on the host and two requested rows and leaves other rows untouched.
const unsigned kPartyRowBound    = 3u;

// The engine counts human types 0 and 3 and computer types 1 and 4. Last
// Stand uses eight participant rows, including mission NPC rows.
//
// The builder (`FUN_0044618C`, `0x004466D1`..`0x004466DF`) selects a computer's type as host -> 1,
// client -> 4 (`neg al / sbb eax,eax / and eax,0xFFFFFFFD / add eax,4`), and a human's as local -> 0,
// remote -> 3. THIS machine is the host, so every computer row it owns is type 1 - which makes the
// engine's own arithmetic read 1 Human and 7 Computers, exactly the shape a solo+2AI match needs.
const unsigned kVanillaRows        = 8u;
const unsigned kTypeHumanLocal     = 0u;
const unsigned kTypeHumanRemote    = 3u;
const unsigned kTypeComputerHost   = 1u;
const unsigned kTypeComputerClient = 4u;
const unsigned kTypeSelectVa       = 0x004466D1u;   // neg al / sbb eax,eax / and eax,-3 ...
const unsigned char kTypeSelectBytes[8] = { 0xF6, 0xD8, 0xC6, 0x45, 0xFC, 0x0D, 0x1B, 0xC0 };
const unsigned kCountCodeVa        = 0x00420194u;   // push 3 ; push esi ; call FUN_0041B21B ...
const unsigned char kCountCodeBytes[11] = { 0x6A, 0x03, 0x56, 0xE8, 0x7F, 0xB0, 0xFF, 0xFF,
                                            0x6A, 0x00, 0x56 };
const unsigned kMaxRowsPerSlot   = 8u;   // a runaway guard, not a session limit: the identity
const unsigned kMaxRowsTotal     = 32u;  // predicate is what makes repeated calls inert
const unsigned kMaxLogText         = 96u;

// --- the emitted stub ------------------------------------------------------
const unsigned kStubLen         = 27u;
const unsigned kStubPushadOff   = 0u;      // 60
const unsigned kStubPushfdOff   = 1u;      // 9C
const unsigned kStubPushGiOff   = 2u;      // FF 74 24 28   push dword [esp+0x28]
const unsigned kStubCallOff     = 6u;      // FF 15 <abs32> call dword [handler slot]
const unsigned kStubAddOff      = 12u;     // 83 C4 04
const unsigned kStubPopfdOff    = 15u;     // 9D
const unsigned kStubPopadOff    = 16u;     // 61
const unsigned kStubMovOff      = 17u;     // B8 7E EB F0 00  (the displaced instruction)
const unsigned kStubJmpOff      = 22u;     // E9 <rel32 -> kContVa>
const unsigned kJmpLen          = 5u;
const unsigned kStubHandlerSlot = 0x20u;   // the page dword holding the handler's VA
const unsigned kStubPageBytes   = 0x1000u;

static_assert(kProductNameHandlerSlot + 4u <= kStubPageBytes,
              "the product name handler slot fits in the page");
static_assert(kProductNameHandlerSlot + 4u <= kDescriptorWrapperOff,
              "the descriptor wrapper follows the product name handler slot");
static_assert(kDescriptorWrapperOff + kDescriptorWrapperLen <= kDescriptorHandlerSlot,
              "the descriptor wrapper ends before its handler slot");
static_assert(kDescriptorHandlerSlot + 4u <= kStubPageBytes,
              "the descriptor handler slot fits in the page");
static_assert(kDescriptorRecordsInlineOff == kDescriptorRecordsFirstOff + 0x0Cu,
              "the eight profile records are inline after the small-vector header");
static_assert(kDescriptorRecordStride == 0x60u && kDescriptorCapacity == 8u,
              "the active record vector uses the pinned 96-byte stride and eight-row capacity");
static_assert(kDescriptorHandlerCallOff == 15u && kDescriptorNativeCallOff == 60u &&
              kDescriptorWrapperLen == 69u,
              "the descriptor wrapper offsets are pinned for the custom engine ABI");

static_assert(kStubPushGiOff == kStubPushadOff + 1u + 1u, "pushad/pushfd precede the push");
static_assert(kStubCallOff == kStubPushGiOff + 4u, "push dword [esp+0x28] is four bytes");
static_assert(kStubAddOff == kStubCallOff + 6u, "call dword [abs32] is six bytes");
static_assert(kStubPopfdOff == kStubAddOff + 3u, "add esp,4 is three bytes");
static_assert(kStubPopadOff == kStubPopfdOff + 1u, "popfd is one byte");
static_assert(kStubMovOff == kStubPopadOff + 1u, "popad is one byte");
static_assert(kStubJmpOff == kStubMovOff + 5u, "the displaced mov is five bytes");
static_assert(kStubLen == kStubJmpOff + kJmpLen, "the stub is exactly 27 bytes");
static_assert(kStubHandlerSlot >= kStubLen, "the handler slot sits past the emitted bytes");
static_assert(kStubHandlerSlot + 4u <= kStubPageBytes, "the handler slot fits in the page");
// 0x28 = pushad (32) + pushfd (4) + the return address (4): the function's own argument.
static_assert(0x28u == 8u * 4u + 4u + 4u, "the gi operand is the function's own first argument");

// The per-player name stub passes EBX (Player) and stores the handler answer
// in pushad's saved EAX before popad. After pushfd and argument cleanup that
// slot is [esp+0x20]; [esp+0x24] is above the pushad block in the native frame.
static_assert(kNameStubStoreDisp == 4u + 7u * 4u,
              "the store lands on pushad's saved EAX slot: pushfd's 4 + the seven slots below EAX");
static_assert(kNameStubStoreDisp != 0x24u,
              "0x24 was the first revision's slip: it wrote the word ABOVE the pushad block");
static_assert(kNameStubStoreOff == kNameStubAddOff + 3u,
              "the store sits between the call's `add esp,4` and the pops, so EAX is live there");
static_assert(kNameStubPushOff + kNameStubPushLen == kNameStubCallOff,
              "push ebx is one byte and the call follows it");
static_assert(kNameStubPopfdOff == kNameStubStoreOff + kNameStubStoreLen,
              "popfd follows the store, so the flags of the CALLER are what gets restored");
static_assert(kNameStubPopadOff > kNameStubStoreOff,
              "popad must come AFTER the store: that ordering is the whole EAX fix");
static_assert(kNameStubJmpOff + kJmpLen == kNameStubLen, "the name stub ends with its continuation jump");
static_assert(kNameStubJmpOff == 18u,
              "the continuation jump starts at 18: 1 + 1 + 1 + 6 + 3 + 4 + 1 + 1");
static_assert(kNameStubCallOff == kNameStubPushOff + kNameStubPushLen,
              "push ebx is one byte");
static_assert(kNameStubAddOff == kNameStubCallOff + 6u, "call dword [abs32] is six bytes");
static_assert(kNameStubPopfdOff == kNameStubAddOff + 3u + kNameStubStoreLen,
              "add esp,4 then the store, in that order");
static_assert(kNameStubPopadOff == kNameStubPopfdOff + 1u, "popfd is one byte");
static_assert(kNameStubJmpOff == kNameStubPopadOff + 1u, "popad is one byte");
static_assert(kNameStubLen == kNameStubJmpOff + kJmpLen, "the name stub is exactly 23 bytes");
static_assert(kNameStubOff + kNameStubLen <= kNameHandlerSlot, "the name stub does not reach its slot");
static_assert(kNameHandlerSlot >= kNameStubOff + kNameStubLen, "the handler slot sits past the stub");
static_assert(kNameHandlerSlot + 4u <= kStubPageBytes, "the handler slot fits in the page");
static_assert(kNameStubOff >= kMemHandlerSlot + 4u, "site 4's handler slot ends before the name stub");
// The name hook's site and the (a0) patch's site are the same seven bytes, so the two shapes cannot
// drift apart: the jump displaces exactly what the constant load displaced.
static_assert(kNameJumpLen == kNameFetchLen, "the per-player jump is the (a0) patch's own length");
static_assert(kNameJumpLen == 5u + 2u, "E9 rel32 plus the two NOPs fills the seven-byte window");

// The SPAWN-IDENTITY seam's own stub (section 8e). The offsets below are the whole layout, and
// every one of them is arithmetic rather than a copied number: the two stolen instructions are
// replayed FIRST (so the engine's own xmm1 -> EAX conversion still happens and the RNG has already
// advanced), then the three arguments are pushed so that the LAST push is arg1 (cdecl), the
// handler is called through the PAGE's own dword, and the answer is written into pushad's
// saved-EAX slot before `popad` - exactly the name stub's EAX fix, and here it is what puts the
// steered OFFSET in front of the engine's own `add eax,edi`.
static_assert(kGetRandStubRepOff == 1u + 1u, "pushad then pushfd precede the replay");
static_assert(kGetRandStubPushOff == kGetRandStubRepOff + kGetRandSiteLen,
              "the replay is the eight stolen bytes, verbatim");
static_assert(kGetRandStubPush2Off == kGetRandStubPushOff + 1u, "push eax is one byte");
static_assert(kGetRandStubPush3Off == kGetRandStubPush2Off + 1u, "push esi is one byte");
static_assert(kGetRandStubCallOff == kGetRandStubPush3Off + 1u, "push edi is one byte");
static_assert(kGetRandStubAddOff == kGetRandStubCallOff + 6u, "call dword [abs32] is six bytes");
static_assert(kGetRandStubStoreOff == kGetRandStubAddOff + 3u, "add esp,0xC is three bytes");
static_assert(kGetRandStubPopfdOff == kGetRandStubStoreOff + 4u, "the store is `89 44 24 disp8`");
static_assert(kGetRandStubPopadOff == kGetRandStubPopfdOff + 1u, "popfd is one byte");
static_assert(kGetRandStubJmpOff == kGetRandStubPopadOff + 1u, "popad is one byte");
static_assert(kGetRandStubLen == kGetRandStubJmpOff + kJmpLen, "the seam stub is exactly 33 bytes");
// THE ARGUMENT ORDER IS THE HANDLER'S CONTRACT, and it is asserted here because a swapped pair
// would steer the WRONG hero while every byte check still passed: `push eax` (the engine's own
// OFFSET) is arg3, `push esi` (RANGE) is arg2 and `push edi` (MIN) is arg1 - i.e. arg1 = MIN,
// arg2 = RANGE, arg3 = OFFSET, matching `ScnOnGetRand`'s declaration.
static_assert(kGetRandStubPushOff < kGetRandStubPush2Off &&
              kGetRandStubPush2Off < kGetRandStubPush3Off,
              "the pushes run offset, range, min - so MIN arrives as arg1");
// The same saved-EAX arithmetic as the name stub, and the same forbidden value.
static_assert(4u + 7u * 4u == 0x20u, "pushad's saved EAX is 4 + 7*4 from the post-pushfd ESP");
static_assert(kGetRandHandlerSlot >= kNameHandlerSlot + 4u, "the seam's slot is past the name slot");
static_assert(kGetRandStubOff >= kGetRandHandlerSlot + 4u, "the seam stub is past its own slot");
static_assert(kGetRandStubOff + kGetRandStubLen <= kStubPageBytes, "the seam stub fits in the page");
// The seam site and continuation window are ADJACENT AND DISJOINT: the seam ends at the
// continuation's first byte.
static_assert(kGetRandSiteVa + kGetRandSiteLen == kGetRandContVa,
              "the seam window ends before the continuation epilogue begins");
static_assert(kGetRandContVa != kGetRandSiteVa, "the continuation is outside the stolen window");
static_assert(kHeroOrdinalRange + kHeroOrdinalMin == kHeroTableCount,
              "the hero pick is World_GetRand(1, #heroData) with #heroData == 8");

// ===========================================================================
// 2. the image abstraction (the guards run on an Image, so the self-test drives the real chain)
// ===========================================================================
struct Image {
    unsigned char* map;
    unsigned  size;
    unsigned  reportedBase;
    bool      synthetic;
};

bool InRange(const Image& im, unsigned va, unsigned len) {
    if (!im.map || va < kImageBase) return false;
    const unsigned off = va - kImageBase;
    if (len == 0u) return off <= im.size;
    return off < im.size && len <= im.size - off;
}

bool Accessible(unsigned addr, unsigned len) {
    if (addr == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)addr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    // PAGE_GUARD is a flag: test it before masking protection values, since a
    // guarded page must not be treated as readable.
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (addr + len < addr) return false;
    return (const unsigned char*)addr + len <=
           (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

bool SafeReadU32(unsigned addr, unsigned* out) {
    if (!out || !Accessible(addr, 4u)) return false;
    *out = *(volatile const unsigned*)addr;
    return true;
}

// THE WRITE-SIDE QUESTION. `Accessible` answers "may I READ this?"; a write needs the stronger
// question, and the difference is not academic: the module's own code and `.rdata` are READABLE
// and NOT writable, so a pointer into them would pass a readability test and fault on the store.
// This ward asks VirtualQuery for a COMMITTED, WRITABLE page covering the whole dword - the same
// primitive, the same style, and it touches no engine address (so the module's engine footprint
// stays the four sites of section 5).
bool Writable(unsigned addr, unsigned len) {
    if (addr == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)addr, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    // Test PAGE_GUARD and PAGE_NOACCESS flags before masking the protection value.
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const DWORD p = mbi.Protect & 0xFFu;
    if (p != PAGE_READWRITE && p != PAGE_WRITECOPY && p != PAGE_EXECUTE_READWRITE &&
        p != PAGE_EXECUTE_WRITECOPY) return false;
    if (addr + len < addr) return false;
    return (const unsigned char*)addr + len <=
           (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

bool ReadByteRaw(const Image& im, unsigned va, unsigned char* out) {
    if (!InRange(im, va, 1u)) return false;
    const unsigned addr = (unsigned)(ULONG_PTR)(im.map + (va - kImageBase));
    if (!im.synthetic && !Accessible(addr, 1u)) return false;
    *out = *(volatile const unsigned char*)addr;
    return true;
}

bool ReadBytes(const Image& im, unsigned va, unsigned char* out, unsigned len) {
    for (unsigned i = 0; i < len; ++i)
        if (!ReadByteRaw(im, va + i, out + i)) return false;
    return true;
}

bool WriteBytesRaw(const Image& im, unsigned va, const unsigned char* src, unsigned len) {
    if (!InRange(im, va, len)) return false;
    unsigned char* p = im.map + (va - kImageBase);
    if (im.synthetic) { memcpy(p, src, len); return true; }
    if (!Accessible((unsigned)(ULONG_PTR)p, len)) return false;
    DWORD old = 0;
    if (!VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(p, src, len);
    FlushInstructionCache(GetCurrentProcess(), p, len);
    DWORD back = 0;
    VirtualProtect(p, len, old, &back);
    return true;
}

bool WindowMatches(const Image& im, unsigned va, const unsigned char* want, unsigned len) {
    unsigned char b = 0;
    for (unsigned i = 0; i < len; ++i) {
        if (!ReadByteRaw(im, va + i, &b)) return false;
        if (b != want[i]) return false;
    }
    return true;
}

// --- refusal names ---------------------------------------------------------
const char* kRejectIdentity = "identity";
const char* kRejectSite     = "site_bytes";
const char* kRejectProlog   = "prolog_bytes";
const char* kRejectCount    = "count_read";
const char* kRejectNameRead = "name_read";
const char* kRejectRaceRead = "race_read";
const char* kRejectAccessor = "accessor";
const char* kRejectWideW    = "wide_assign";
const char* kRejectNarrowW  = "narrow_assign";
const char* kRejectLiterals = "literals";
const char* kRejectUnknown  = "unknown_race";   // the engine's unresolved-race sentinel window
const char* kRejectPage     = "stub_page";
const char* kRejectRel32    = "stub_rel32";
const char* kRejectProtect  = "site_protect";
const char* kRejectReadback = "site_readback";
const char* kRejectNameSite = "name_site";       // the (a0) patch window
const char* kRejectNameVtbl = "name_vtable";     // [Player vtbl+0x10] is not the verified setter
const char* kRejectNameBack = "name_readback";   // the (a0) patch read back wrong
const char* kRejectNameStub = "name_stub";       // the per-player name stub's own reach/arithmetic
const char* kRejectRecSite  = "rec_site";        // the record-completion site window
const char* kRejectRecBack  = "rec_readback";    // the record-completion patch read back wrong
const char* kRejectMemSite  = "mem_site";        // the member-count latch site window
const char* kRejectMemBack  = "mem_readback";    // the member-count latch patch read back wrong
const char* kRejectMemSlot  = "mem_handler_slot";  // the latch stub's handler-slot arithmetic
const char* kRejectDescriptorSite = "descriptor_builder_site";
const char* kRejectDescriptorRoute = "descriptor_builder_route";
const char* kRejectDescriptorWrapper = "descriptor_builder_wrapper";
const char* kRejectDescriptorReadback = "descriptor_builder_readback";
// the AI hero-id commit (section 8c) - all five refuse by name and write nothing
const char* kRejectAiValue  = "aihero_value";      // the key's value is neither `none`, `auto` nor 0..7
const char* kRejectAiDup    = "aihero_pair";       // both companions resolve to the SAME hero id
const char* kRejectAiRoster = "aihero_roster";     // the engine's own hero group is unreadable/hollow
const char* kRejectAiRange  = "aihero_range";      // an explicit id outside the LIVE roster's count
const char* kRejectAiBack   = "aihero_readback";   // the committed dword read back differently
// The roster count out-parameter is checked at entry and again immediately
// before each write; invalid or nonwritable pointers refuse as aihero_out.
const char* kRejectAiOut    = "aihero_out";        // the roster read's out-parameter is not a writable dword
// the SPAWN-IDENTITY SEAM (section 8e) - each one refuses, writes nothing and never steers
const char* kRejectGrSite   = "getrand_site";      // the seam window is not the analysed two instructions
const char* kRejectGrCont   = "getrand_cont";      // the continuation is neither the epilogue nor a detour
const char* kRejectGrShape  = "getrand_shape";     // an armed companion's hero draw never arrived as (1,7)
const char* kRejectGrExtra  = "getrand_extra";     // more hero-shaped draws than target rows
const char* kRejectGrNokey  = "getrand_nokey";     // a hero draw for a companion the store never armed
const char* kRejectGrAbsent = "getrand_absent";    // the committed index is absent from the row
const char* kRejectGrRange  = "getrand_range";     // the committed index is outside the pinned 8
const char* kRejectGrSlot   = "getrand_slot";      // the GameInfo slot table could not be read
const char* kRejectGrBack   = "getrand_readback";  // the seam patch did not read back and was restored

// ===========================================================================
// 3. logging
// ===========================================================================
char g_logPath[MAX_PATH];
bool g_logged = false;
const unsigned kLogLineBytes = 1024u;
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
    if (g_logged) return;
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LogInit, &self);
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
    wsprintfA(g_logPath, "%s\\scenario_logs", dll);
    CreateDirectoryA(g_logPath, 0);
    char file[MAX_PATH];
    wsprintfA(file, "%s\\scenario-%lu.log", g_logPath, (unsigned long)GetCurrentProcessId());
    lstrcpynA(g_logPath, file, sizeof(g_logPath));
    g_logged = true;
#endif
}

#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[1024u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::MatchParticipantIdentity,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, kLogLineBytes - 1u, fmt, ap);
    va_end(ap);
    line[kLogLineBytes - 1u] = '\0';
    const unsigned len = (unsigned)lstrlenA(line);
    if (len == 0) return;
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, 0, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    SetFilePointer(h, 0, 0, FILE_END);
    WriteFile(h, line, len, &wrote, 0);
    WriteFile(h, "\r\n", 2, &wrote, 0);
    CloseHandle(h);
}
#endif
#if defined(LSS_UNIFIED_RUNTIME)
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#endif

void Hex(const Image& im, unsigned va, unsigned len, char* out, unsigned cap) {
    const char* hex = "0123456789ABCDEF";
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 4u <= cap; ++i) {
        unsigned char b = 0;
        if (!ReadByteRaw(im, va + i, &b)) { out[n++] = '?'; out[n++] = '?'; }
        else { out[n++] = hex[(b >> 4) & 0xF]; out[n++] = hex[b & 0xF]; }
        if (i + 1 < len && n + 1 < cap) out[n++] = ' ';
    }
    out[n] = '\0';
}

void HexOf(const unsigned char* p, unsigned len, char* out, unsigned cap) {
    const char* hex = "0123456789ABCDEF";
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 4u <= cap; ++i) {
        out[n++] = hex[(p[i] >> 4) & 0xF];
        out[n++] = hex[p[i] & 0xF];
        if (i + 1 < len && n + 1 < cap) out[n++] = ' ';
    }
    out[n] = '\0';
}

// Live formatting is optional; synthetic verification keeps its byte strings.
void OptionalInstallHex(const Image& im, unsigned va, unsigned len, char* out, unsigned cap) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!im.synthetic && !lss::runtime::LastStandDiagnostics().ShouldLog()) {
        if (out && cap) out[0] = '\0';
        return;
    }
#endif
    Hex(im, va, len, out, cap);
}
void OptionalInstallHexOf(const Image& im, const unsigned char* data, unsigned len,
                          char* out, unsigned cap) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!im.synthetic && !lss::runtime::LastStandDiagnostics().ShouldLog()) {
        if (out && cap) out[0] = '\0';
        return;
    }
#else
    (void)im;
#endif
    HexOf(data, len, out, cap);
}

// --- a bounded wide -> ascii copy, for logging only --------------------------------------------
void WideToAscii(const wchar_t* w, char* out, unsigned cap) {
    unsigned n = 0;
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!w) { lstrcpynA(out, "(null)", cap); return; }
    for (unsigned i = 0; i < cap - 1u; ++i) {
        const wchar_t c = w[i];
        if (c == 0) break;
        out[n++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[n] = '\0';
}

void AsciiBounded(const char* s, char* out, unsigned cap) {
    unsigned n = 0;
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!s) { lstrcpynA(out, "(null)", cap); return; }
    for (unsigned i = 0; i < cap - 1u; ++i) {
        const char c = s[i];
        if (c == 0) break;
        out[n++] = (c >= 0x20 && c < 0x7F) ? c : '?';
    }
    out[n] = '\0';
}

// "Does this race NAME resolve?" - the question the identity test really needs, in the engine's own
// terms: a name is ABSENT when it is NULL, empty, or exactly the engine's unknown-race sentinel
// (case-insensitively, and as the WHOLE string - a longer real name that merely starts with it is not
// the sentinel). The candidate is only read after Accessible() said it is readable, and at most
// kUnknownRaceLen bytes are compared, so this cannot walk off a short allocation.
bool IsUnknownRace(const char* race) {
    if (!race || race[0] == '\0') return true;
    for (unsigned i = 0; i < kUnknownRaceLen; ++i) {
        const char c = race[i];
        if (c == '\0') return false;                       // shorter than the sentinel: a real name
        const char a = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        const char w = (char)kUnknownRaceBytes[i];
        const char b = (w >= 'A' && w <= 'Z') ? (char)(w + 32) : w;
        if (a != b) return false;
    }
    return race[kUnknownRaceLen] == '\0';                  // exactly it, not a prefix of something
}

// ===========================================================================
// 3b. THE AI HERO-ID COMMIT - the operator's identity store and its parser
// ===========================================================================
// The optional companion hero setting writes slot+0x1C for loading art;
// the lobby remains neutral.
//
// The operator-owned identity store is read-only. Hero choice is per-slot
// identity and is not written back by this module.
// THE KEY AND ITS VALUE SPACE (per companion, beside party presentation's own `ai1.*`/`ai2.*` keys):
//     [ai]
//     ai1.hero=none            ; write nothing (THE COMPILED DEFAULT: the key absent means this)
//     ai2.hero=auto            ; one draw from the engine's OWN roster at commit time, logged
//     ai1.hero=3               ; an explicit engine roster id, 0..7 (the ENGINE's own order:
//                              ; 0 eldar/farseer, 1 ork/mekboy, 2 marine, 3 tyranid,
//                              ; 4 chaos/sorcerer, 5 ig, 6 tau, 7 necron)
// Any other value - including `8`, `-1`, `0x3`, `yes`, an empty value or a malformed line -
// REFUSES BY NAME (`aihero_value`) and writes nothing.
//
// THE PARSER'S RULES (the module's own, mirrored from party presentation's reader): whole-line section match
// on `[ai]` (a line whose first non-blank character is `[`), per-key last valid value wins, a
// malformed value refuses by name, the read is bounded (kAiMaxRead bytes, kAiMaxLine per line,
// kAiKeyMax/kAiValMax per key/value), comments (`;`/`#`) and blank lines are skipped, and the file
// is read with READ access only.
struct AiHeroChoice {
    unsigned value;      // kAiHeroNone / kAiHeroAuto / an explicit 0..7 / kAiHeroUnset
    bool     seen;       // the key was present
    bool     parsed;     // the value was one of the three accepted forms
    const char* src;     // "unset" / "file" / "config_malformed"
};
// ... and THE SLOT'S OWN KIND beside it, per row: the parsed state, whether the key was there at
// all, and which rule produced the state (`unset`, `file`, or the name of the refusal). One struct
// per row so no caller can read row 1's declaration for row 2 - the module's own rule for the two
// companions' identities.
struct AiKindChoice {
    unsigned value;      // kAiKind{Open,Human,Custom,Random} / kAiKindAbsent / kAiKindInert
    bool     seen;       // the key was present
    const char* why;     // the refusal an unreadable value carries (its own name), else "none"
    const char* src;     // "unset" / "file" / a refusal name
};

const unsigned kAiHeroDefaultValue = kAiHeroNone;

void AiHeroChoiceDefault(AiHeroChoice* c) {
    c->value = kAiHeroDefaultValue;
    c->seen = false;
    c->parsed = true;
    c->src = "unset";
}
// The ABSENT state, which is the one every shipped store is in: it is NOT a default KIND (that
// would be a mode nobody declared) - it is the state that takes the legacy reading.
void AiKindChoiceDefault(AiKindChoice* c) {
    c->value = kAiKindAbsent;
    c->seen = false;
    c->why = "none";
    c->src = "unset";
}

// Resolve the legacy relative path from the module's workspace root marker.
bool ResolveWorkspaceFile(const char* relPath, char* out, unsigned cap) {
    if (!out || cap < 2u || !relPath) return false;
    out[0] = '\0';
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveWorkspaceFile, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    const unsigned mlen = (unsigned)lstrlenA(kWorkspaceMarker);
    const char* hit = 0;
    for (const char* p = dll; *p; ++p) {
        bool match = true;
        for (unsigned i = 0; i < mlen; ++i) if (p[i] != kWorkspaceMarker[i]) { match = false; break; }
        if (match) { hit = p + mlen; break; }
    }
    if (!hit) return false;
    const unsigned rootLen = (unsigned)(hit - dll);
    const unsigned relLen = (unsigned)lstrlenA(relPath);
    if (rootLen + relLen + 1u >= cap) return false;
    for (unsigned i = 0; i < rootLen; ++i) out[i] = dll[i];
    out[rootLen] = '\0';
    lstrcatA(out, relPath);
    return true;
}

bool AiResolveConfigPath(char* out, unsigned cap) {
    return ResolveWorkspaceFile(kAiConfigRelPath, out, cap);
}

// The [names] per_player switch selects the per-player handler (1) or the
// constant fallback (0, the compiled default). Missing or invalid input keeps
// the default. Parsing is bounded by file, line, key, value and iteration limits;
// it does not write the file or touch engine state.
unsigned g_nameResolveSrc  = kNamesConfigDefault;   // the parsed value (the compiled default = 0)
unsigned g_nameResolveSeen = 0u;                    // 1 = a valid key was found in the file
bool     g_nameConfigLoaded = false;                // the carrier was read (the load is idempotent)
const char* g_nameResolveSrcName = "default";       // "file" | "config_malformed" | "config_absent"
char g_namesConfigPath[MAX_PATH];
unsigned g_productSessionRequired = 0u;
const char* g_productSessionSource = "unset";
bool g_productSessionTestOverride = false;
unsigned g_productSessionHeld = 0u;
MatchRuntime g_matchRuntime;
unsigned g_descriptorBuilderCalls = 0u;
unsigned g_descriptorCountRouteCalls = 0u;
unsigned g_descriptorPolicyRefusals = 0u;
bool g_descriptorHookInstalled = false;
void ResetSession();
void ResetProductMatch();

unsigned ProductHeroRosterIndex(const char* token) {
    if (!token) return kHeroTableCount;
    for (unsigned i = 0u; i < kHeroTableCount; ++i) {
        const char* expected = lss::HeroToken(i);
        if (expected && lstrcmpiA(token, expected) == 0) return i;
    }
    return kHeroTableCount;
}

bool ProductSnapshotValid(const LssSessionStateV1* state, const char** reason) {
    if (reason) *reason = "snapshot_invalid";
    if (!state || state->generation != state->freeze_generation) {
        if (reason) *reason = "generation_mismatch";
        return false;
    }
    if (state->global_mode == LSS_MODE_SOLO) {
        for (unsigned i = 0u; i < 2u; ++i) {
            const LssSessionSlotV1& slot = state->slots[i];
            if (slot.kind != LSS_SLOT_EMPTY || slot.fields != LSS_SLOT_HAS_KIND) return false;
        }
        if (reason) *reason = "solo_snapshot";
        return true;
    }
    if (state->global_mode != LSS_MODE_AI) return false;
    if ((state->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) !=
        (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) return false;
    unsigned aiRows = 0u, vacantRows = 0u, humanRows = 0u, openRows = 0u;
    for (unsigned i = 0u; i < 2u; ++i) {
        const LssSessionSlotV1& slot = state->slots[i];
        if (!(slot.fields & LSS_SLOT_HAS_KIND)) return false;
        if (slot.kind == LSS_SLOT_HUMAN) {
            ++humanRows;
            if (state->phase != LSS_SESSION_FROZEN ||
                slot.fields != LSS_SLOT_HAS_KIND ||
                slot.level != 0u || slot.gear_count != 0u) return false;
            for (unsigned k = 0u; k < sizeof(slot.hero); ++k)
                if (slot.hero[k] != 0) return false;
            for (unsigned k = 0u; k < 7u; ++k)
                if (slot.gear[k] != 0u) return false;
        } else if (slot.kind == LSS_SLOT_EMPTY || slot.kind == LSS_SLOT_OPEN) {
            ++vacantRows;
            if (slot.kind == LSS_SLOT_OPEN) ++openRows;
            if (slot.fields != LSS_SLOT_HAS_KIND) return false;
            if (slot.kind == LSS_SLOT_OPEN) {
                if (slot.level != 0u || slot.gear_count != 0u) return false;
                for (unsigned k = 0u; k < sizeof(slot.hero); ++k)
                    if (slot.hero[k] != 0) return false;
                for (unsigned k = 0u; k < 7u; ++k)
                    if (slot.gear[k] != 0u) return false;
            }
        } else if (slot.kind == LSS_SLOT_AI_RANDOM) {
            ++aiRows;
            if ((slot.fields & (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL)) !=
                    (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL) ||
                slot.level < 1u || slot.level > 20u || slot.hero[0] != '\0' || slot.gear_count != 0u ||
                (slot.fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) != 0u) return false;
        } else if (slot.kind == LSS_SLOT_AI_CUSTOM) {
            ++aiRows;
            if ((slot.fields & (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                                LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) !=
                    (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR) ||
                !(state->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ||
                slot.level < 1u || slot.level > 20u ||
                slot.gear_count > 7u || ProductHeroRosterIndex(slot.hero) >= kHeroTableCount)
                return false;
        } else {
            return false;
        }
    }
    if (humanRows > 2u) return false;
    if (humanRows == 2u) {
        if (state->slots[0].kind != LSS_SLOT_HUMAN || state->slots[1].kind != LSS_SLOT_HUMAN ||
            aiRows != 0u || vacantRows != 0u || openRows != 0u) {
            return false;
        }
    } else if (humanRows == 1u) {
        if (state->slots[0].kind != LSS_SLOT_HUMAN || vacantRows > 1u || openRows != 0u)
            return false;
    } else if (aiRows == 0u || vacantRows > 1u) {
        return false;
    }
    if (reason) *reason = "ai_snapshot";
    return true;
}

bool QueryProductSession(LssSessionStateV1* out, const char** reason) {
    if (g_productSessionRequired == 0u) {
        if (reason) *reason = "product_gate_off";
        return true;
    }
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = g_productSessionTestOverride
                                         ? &LssProductSessionFakeQueryV1
                                         : providerLease.Find(&providerReason);
    if (!query) {
        if (reason) *reason = providerReason ? providerReason : "provider_missing";
        return false;
    }
    if (!LssProductSessionDecisionV1(g_productSessionRequired, query, out, reason)) return false;
    return ProductSnapshotValid(out, reason);
}

// Called by the page-local call wrapper immediately before FUN_0079E880. This is an argument-only
// selection: it leaves gm->flags and every record untouched, and asks the native builder to take
// its existing flags&0x0A loop only for the exact frozen local SOLO tuple. The manager metadata is
// bounded to the verified eight-record small vector; any unavailable or inconsistent evidence is
// a passthrough to the engine's original fixed-eight choice.
unsigned SoloDescriptorCountMode(unsigned manager) {
    ++g_descriptorBuilderCalls;
    if (!g_productSessionRequired || manager < 0x10000u || manager > 0xFFFFF000u) {
        ++g_descriptorPolicyRefusals;
        return 0u;
    }

    unsigned flags = 0u, recordsFirst = 0u, recordsCount = 0u, recordsCapacity = 0u;
    if (!SafeReadU32(manager, &flags) ||
        !SafeReadU32(manager + kDescriptorRecordsFirstOff, &recordsFirst) ||
        !SafeReadU32(manager + kDescriptorRecordsCountOff, &recordsCount) ||
        !SafeReadU32(manager + kDescriptorRecordsCapacityOff, &recordsCapacity) ||
        (flags & kDescriptorFlagsCountMask) != 0u ||
        (flags & kDescriptorFlagsFixedMask) == 0u ||
        recordsFirst != manager + kDescriptorRecordsInlineOff ||
        recordsCapacity != kDescriptorCapacity || recordsCount == 0u ||
        recordsCount > recordsCapacity) {
        ++g_descriptorPolicyRefusals;
        return 0u;
    }

    LssSessionStateV1 state;
    const char* reason = 0;
    memset(&state, 0, sizeof(state));
    if (!g_matchRuntime.Captured() || !QueryProductSession(&state, &reason) ||
        state.phase != LSS_SESSION_FROZEN ||
        state.start_kind != LSS_START_LOCAL || state.global_mode != LSS_MODE_SOLO ||
        state.generation != g_matchRuntime.Generation() ||
        memcmp(&state, &g_matchRuntime.Snapshot(), sizeof(state)) != 0) {
        ++g_descriptorPolicyRefusals;
        return 0u;
    }

    ++g_descriptorCountRouteCalls;
    if (g_descriptorCountRouteCalls == 1u) {
        Log("SCN descriptor_builder mode=frozen_local_solo manager_flags=0x%X active_records=%u "
            "capacity=%u argument_flags=0x%02X (native count-bounded route; manager flags and "
            "records unchanged)", flags, recordsCount, recordsCapacity, kDescriptorForceFlags);
    }
    return 1u;
}

void LoadProductSessionConfig() {
    g_productSessionRequired = 1u;
    g_productSessionSource = "runtime_product";
    return;
}

void ApplyProductSnapshot(const LssSessionStateV1* state);

bool ProductSnapshotForSimulation(LssSessionStateV1* out, const char** reason) {
    if (!out) {
        if (reason) *reason = "snapshot_output_missing";
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!QueryProductSession(out, reason)) return false;
    const MatchRuntime::SnapshotChange change = g_matchRuntime.Classify(*out);
    if (change == MatchRuntime::First || change == MatchRuntime::DifferentGeneration) {
        if (change == MatchRuntime::DifferentGeneration) ResetProductMatch();
        g_matchRuntime.Capture(*out);
        ApplyProductSnapshot(out);
        Log("SCN product_snapshot generation=%u mode=%u slots=%u,%u (first frozen local sync; no UI/store reload)",
            out->generation, out->global_mode, out->slots[0].kind, out->slots[1].kind);
    } else if (change == MatchRuntime::Drift) {
        if (reason) *reason = "frozen_snapshot_changed";
        return false;
    }
    return true;
}

bool ProductSnapshotStillCurrent(const char** reason) {
    if (!g_matchRuntime.Captured()) {
        if (reason) *reason = "snapshot_not_captured";
        return false;
    }
    LssSessionStateV1 state;
    memset(&state, 0, sizeof(state));
    if (!QueryProductSession(&state, reason)) return false;
    if (!g_matchRuntime.Matches(state)) {
        if (reason) *reason = "frozen_snapshot_changed";
        return false;
    }
    if (reason) *reason = "frozen_snapshot_cached";
    return true;
}

void NamesConfigLoad() {
    g_nameConfigLoaded = true;
    g_nameResolveSeen = 1u;
    g_nameResolveSrc = 1u;
    g_nameResolveSrcName = "product_default";
    g_namesConfigPath[0] = '\0';
    return;
}

// Is the per-player answer armed? Only the exact value 1 from the carrier's own `[names]` section
// arms it; everything else - an absent file, an absent key, a malformed value - leaves the site
// exactly as it has always been.
bool NameResolveArmed() { return g_nameResolveSrc == 1u; }

// ===========================================================================
// 4. counters and the two writer targets (the seam the self-test drives)
// ===========================================================================
unsigned g_installs = 0;      // successful installs (live + self-test)
unsigned g_hooks    = 0;      // hook windows written and read back exactly
unsigned g_stubs    = 0;      // stubs emitted
unsigned g_namePatches = 0;   // the (a0) name patch written and read back (either shape)
unsigned g_nameHooks   = 0;   // ... of which the PER-PLAYER `E9` form (section 8d)
unsigned g_readbacks = 0;
unsigned g_injectReadback = 0u;   // test-only seam: force the NEXT read-back to disagree
unsigned volatile g_lastGi = 0u;  // what the stub handed the handler (the executed test reads it)
unsigned g_refused  = 0;      // install-time guard refusals
unsigned g_reverts  = 0;
unsigned g_rows     = 0;      // ROWS completed - a row is counted once, after BOTH its fields are written
unsigned g_slotWrites[16] = { 0 };
// Product mode can span several matches in one process. Keep its per-match cap/cache separately so
// an earlier match neither consumes the next match's allowance nor erases lifetime evidence.
unsigned g_productRows = 0u;
unsigned g_productSlotWrites[16] = { 0u };
unsigned g_productMatchResets = 0u;
bool g_censusLogged = false;    // the read-only vector/element census is printed once
bool g_rowCensusLogged = false; // the read-only per-row census (type, raw fields, name/race)
unsigned g_typeWrites = 0;      // slot+0x00 type dwords written (the vanilla-shape completion)
bool g_shapeLogged = false;     // the shape summary (humans/computers) is printed once
unsigned g_lastSlotCount = 0;   // the table's own count, for the shutdown line
unsigned g_recWrites = 0;       // records[i].+0x14 completions
unsigned g_recSkips = 0;        // elements whose record was already correct, or refused
bool g_recLogged = false;
bool g_computerRaceFallbackUsed = false;
unsigned g_computerRaceRecordIndex = 0xFFFFFFFFu;
unsigned g_gmHandleVa = 0x01335678u;   // the 12-byte race-manager handle; a test seam, never moved
                                       // in the game (the self-test points it at its own fixture)
unsigned g_runtimeRefusals = 0;
unsigned g_inertSkips = 0;
unsigned g_humanSkips = 0;
bool     g_installed = false;
const char* g_refuseReason = "none";
const char* g_runtimeRefuse = "none";

unsigned g_wideTarget   = kWideAssignVa;     // FUN_00419E80 in the game, a synthetic writer in the host
unsigned g_narrowTarget = kNarrowAssignVa;   // FUN_00410078 likewise

// ---- the AI hero-id commit (section 8c): the operator's setting, read once, never owned --------
AiHeroChoice g_aiHero[2];             // [0] = row 1, [1] = row 2, in slot order
bool     g_aiConfigLoaded = false;    // the file was looked at (whether or not it existed)
bool     g_aiConfigPresent = false;   // the file existed and was read
char     g_aiConfigPath[MAX_PATH];    // what was read (or would have been), for the log
unsigned g_aiInstalls = 0u;           // install-time refusals of the NEW setting, by name
const char* g_aiInstallRefuse = "none";
unsigned g_aiHeroSeen[2]  = { 0u };   // rows where the key was present
unsigned g_aiHeroWrites   = 0u;       // slot+0x1C dwords actually written and read back
unsigned g_aiHeroNoneSkips = 0u;      // rows whose resolved value was `none` / absent
unsigned g_aiHeroRefusals = 0u;       // runtime refusals of the commit, by name
const char* g_aiHeroRefuse = "none";
unsigned g_aiRosterRefusals = 0u;     // refusals of the roster READ itself (its own ward + count check)
const char* g_aiRosterRefuse = "none";
unsigned g_aiHeroAutoDraws = 0u;
// ... and the DECLARED ROLL's own counter, beside `auto`'s and never shared with it: "the key said
// `auto`" and "the SLOT declared the roll" are two different facts about a run, and a case log that
// could not tell them apart could not say which mechanism produced an identity.
unsigned g_aiHeroRandomDraws = 0u;
// ... and how many times a row that ALREADY carried an identity re-committed it instead of drawing
// again (the sticky rule above): a second sync must never move a slot's identity, and a case log that
// shows this counter rising beside unchanged ids is the measurement of that.
unsigned g_aiHeroResolvedRepeats = 0u;
bool     g_aiHeroLogged   = false;    // the per-row commit lines are bounded
// ... and THE SLOT'S OWN KIND's records, counters and refusal names, beside them and never shared
// with them: a kind refusal is its own fact (`aikind_slot_not_ai` / `config_kind_key_conflict`) and
// must not be countable as "the value was malformed".
AiKindChoice g_aiKind[2];             // [0] = row 1, [1] = row 2, in slot order
void ApplyProductSnapshot(const LssSessionStateV1* state) {
    g_aiConfigLoaded = true;       // product mode reads only the frozen provider snapshot
    g_aiConfigPresent = true;
    g_aiConfigPath[0] = '\0';
    g_aiInstalls = 0u;
    g_aiInstallRefuse = "none";
    for (unsigned i = 0u; i < 2u; ++i) {
        const LssSessionSlotV1& source = state->slots[i];
        AiHeroChoice& hero = g_aiHero[i];
        AiKindChoice& kind = g_aiKind[i];
        hero.seen = true;
        hero.parsed = true;
        hero.src = "frozen_snapshot";
        kind.seen = true;
        kind.why = "none";
        kind.src = "frozen_snapshot";
        if (source.kind == LSS_SLOT_HUMAN) {
            hero.value = kAiHeroNone;
            kind.value = kAiKindHuman;
        } else if (source.kind == LSS_SLOT_EMPTY || source.kind == LSS_SLOT_OPEN) {
            hero.value = kAiHeroNone;
            kind.value = kAiKindOpen;
        } else if (source.kind == LSS_SLOT_AI_RANDOM) {
            hero.value = kAiHeroNone;       // AiHeroCommitRow resolves once; the spawn cache replays it
            kind.value = kAiKindRandom;
        } else if (source.kind == LSS_SLOT_AI_CUSTOM) {
            hero.value = ProductHeroRosterIndex(source.hero);
            kind.value = kAiKindCustom;
        } else {
            hero.value = kAiHeroNone;
            hero.parsed = false;
            kind.value = kAiKindInert;
            kind.why = kAiKindWhyUnknown;
        }
    }
}
unsigned g_aiKindSeen     = 0u;       // rows where the kind key was present
unsigned g_aiKindSkips    = 0u;       // rows whose declaration forbade a write this run
unsigned g_aiKindRefusals = 0u;       // ... refused by NAME (the two above, plus the INERT states)
const char* g_aiKindRefuse = "none";
// Row-completion hold counters are separate from hero-kind counters and bound
// the per-slot diagnostics for retained identities.
unsigned g_shapeKindSkips = 0u;
// ... and the read-back's own counter: a row the declaration HELD whose engine values the completion
// then MOVED. It must stay 0, and a run that shows it moving names the row and both pointers.
unsigned g_shapeKindMoved = 0u;
const char* g_shapeKindRefuse = "none";
bool     g_shapeKindLogged[16] = { false };

// A test seam: the self-test drives the commit with a synthetic `GameInfo` whose seed and roster it
// controls, exactly as it drives the writers through g_narrowTarget/g_wideTarget.
unsigned g_aiSeedOverride = 0u;
bool     g_aiSeedOverrideOn = false;
unsigned g_aiRosterOverride = 0u;
bool     g_aiRosterOverrideOn = false;
// The roster out-parameter seam substitutes the value checked at the write
// decision; when disabled, the helper uses its production parameter.
unsigned g_aiRosterOutOverride = 0u;
bool     g_aiRosterOutOverrideOn = false;

// ---- the SPAWN-IDENTITY seam (section 8e): its own state, all of it the module's ---------------
// ARMED means the operator's store named a concrete hero for at least one companion. The seam is
// installed ONLY then, so an unarmed run writes not one byte more than the tracked build always
// did (the compiled default stays OFF: an absent file, an absent key and `none` all leave it off).
bool     g_grArmed        = false;
bool     g_grInstalled    = false;   // the site was patched (and is restored on unload)
bool     g_grContDetour   = false;   // the continuation carries a detour `E9`
unsigned g_grCalls        = 0u;      // every call through the stub
unsigned g_grPassed       = 0u;      // shape != the hero pick: the engine's own offset is returned
unsigned g_grHeroDraws    = 0u;      // current match's hero-shaped draws (min 1, range 7)
unsigned g_grHeroDrawsTotal = 0u;    // lifetime evidence; never cleared at a new frozen generation
unsigned g_grSteered      = 0u;      // lifetime count of replaced offsets
unsigned g_productMatchSteered = 0u; // current generation's replaced offsets
unsigned g_grSlots        = 0u;      // the step the draw was attributed to, per steered draw
unsigned g_grSteerSlot[2] = { 0u, 0u };
unsigned g_grSteerId[2]   = { 0u, 0u };
unsigned g_grSteerOrd[2]  = { 0u, 0u };
unsigned g_grRefusals     = 0u;      // every refusing direction, counted
const char* g_grRefuse    = "none";
unsigned g_grRefuseCount[7] = { 0u };// one counter per guard name, in kGrGuardOrder
const char* g_grLastGuard = "none";  // the last guard that refused: a repeat is not a new line
unsigned g_grLinesWritten = 0u;      // the seam's own bounded log
bool     g_grSteerLogged  = false;
bool     g_grPassLogged   = false;
// The self-test's seam: the handler is driven against a synthetic `slot+0x1C` word so the steer
// and every refusal direction run through the REAL code (the fixture still has to be mapped and
// readable - only the value's SOURCE is forced, exactly like g_aiSeedOverride).
bool     g_grRowOverrideOn = false;
unsigned g_grRowOverride   = 0u;

// The engine-call thunks: they set the register the writer's convention wants and push the dest.
extern "C" void scn_call_wide(const wchar_t* src, void* dest, unsigned target);
extern "C" void scn_call_narrow(const char* src, void* dest, unsigned target);

// The per-player name resolver (section 8d) - forward-declared for the self-test, which drives it
// directly through the two seams below.
const wchar_t* NameResolveForPlayer(unsigned player);
bool NameResolveArmed();

void SetRefuse(const char* why) { g_refuseReason = why ? why : "unknown"; }

void* HandlerAddress();
void  Complete(unsigned gi);
void  Uninstall();

// ===========================================================================
// 5. rel32, the stub page
// ===========================================================================
bool Rel32Fits(unsigned from, unsigned to, int* out) {
    const long long d = (long long)(unsigned long long)to - ((long long)(unsigned long long)from + 5LL);
    if (d < -2147483648LL || d > 2147483647LL) return false;
    if (out) *out = (int)d;
    return true;
}

void PutU32(unsigned char* p, unsigned v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

unsigned char* g_page = 0;
unsigned g_pageVa = 0u;
unsigned g_stubVa = 0u;

bool PageReachOk(unsigned pageVa, char* detail, unsigned cap) {
    int d = 0;
    if (!Rel32Fits(kSiteVa, pageVa, &d)) { wsprintfA(detail, "site->stub"); return false; }
    if (!Rel32Fits(pageVa + kStubJmpOff, kContVa, &d)) { wsprintfA(detail, "stub->cont"); return false; }
    (void)cap;
    return true;
}

bool PageOwnedAndExecutable(unsigned pageVa, char* detail, unsigned cap) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)pageVa, &mbi, sizeof(mbi)) == 0) {
        wsprintfA(detail, "VirtualQuery failed at 0x%08X", pageVa); return false;
    }
    if ((unsigned)(ULONG_PTR)mbi.BaseAddress != pageVa) {
        wsprintfA(detail, "base 0x%08X is not our 0x%08X",
                  (unsigned)(ULONG_PTR)mbi.BaseAddress, pageVa); return false;
    }
    if (mbi.State != MEM_COMMIT) { wsprintfA(detail, "not committed"); return false; }
    const DWORD p = mbi.Protect & 0xFFu;
    if (p != PAGE_EXECUTE_READWRITE && p != PAGE_EXECUTE_READ && p != PAGE_EXECUTE_WRITECOPY) {
        wsprintfA(detail, "not executable (protect=0x%X)", (unsigned)p); return false;
    }
    if (pageVa >= kImageBase && pageVa < kImageBase + kSizeOfImage) {
        wsprintfA(detail, "inside the engine image"); return false;
    }
    (void)cap;
    return true;
}

unsigned g_pageRegions = 0u, g_pageFree = 0u, g_pageCandidates = 0u, g_pageRejects = 0u;
char     g_lastRejects[3][72] = { { 0 }, { 0 }, { 0 } };
unsigned g_lastRejectCount = 0u;
unsigned g_testRejectAll = 0u;                 // test-only seam; can only cause a refusal
const unsigned kWindowSpan = 0x7F000000u;
const unsigned kMaxRegions = 8192u;
const unsigned kMaxCandidates = 256u;
const unsigned kMaxAttempts = 4096u;

void NoteReject(const char* why, unsigned va) {
    ++g_pageRejects;
    char line[72];
    wsprintfA(line, "%s@0x%08X", why, va);
    if (g_lastRejectCount < 3u) { lstrcpynA(g_lastRejects[g_lastRejectCount], line, 72); ++g_lastRejectCount; }
    else { lstrcpynA(g_lastRejects[0], g_lastRejects[1], 72);
           lstrcpynA(g_lastRejects[1], g_lastRejects[2], 72);
           lstrcpynA(g_lastRejects[2], line, 72); }
}

void RejectSummary(char* out, unsigned cap) {
    unsigned n = 0;
    out[0] = '\0';
    for (unsigned i = 0; i < g_lastRejectCount; ++i) {
        for (unsigned j = 0; g_lastRejects[i][j] && n + 2u < cap; ++j) out[n++] = g_lastRejects[i][j];
        if (i + 1u < g_lastRejectCount && n + 2u < cap) out[n++] = ' ';
        out[n] = '\0';
    }
}

bool AcceptCandidate(unsigned c, char* detail, unsigned cap) {
    (void)detail; (void)cap;
    char why[64];
    why[0] = '\0';
    if (g_testRejectAll != 0u) { NoteReject("test_reject", c); return false; }
    if (c >= kImageBase && c < kImageBase + kSizeOfImage) { NoteReject("in_image", c); return false; }
    if (!PageReachOk(c, why, sizeof(why))) { NoteReject("rel32", c); return false; }
    ++g_pageCandidates;
    void* p = VirtualAlloc((void*)c, kStubPageBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!p) { NoteReject("occupied", c); return false; }
    if ((unsigned)(ULONG_PTR)p != c) { VirtualFree(p, 0, MEM_RELEASE); NoteReject("rounded", c); return false; }
    if (!PageOwnedAndExecutable(c, why, sizeof(why))) {
        VirtualFree(p, 0, MEM_RELEASE); NoteReject("not_ours", c); return false;
    }
    g_page = (unsigned char*)p;
    g_pageVa = c;
    g_stubVa = c;
    return true;
}

unsigned char* AllocStubPage(char* detail, unsigned cap) {
    (void)cap;
    const unsigned lo = (kSiteVa > kWindowSpan) ? (kSiteVa - kWindowSpan) : 0x10000u;
    const unsigned hi = (kSiteVa + kWindowSpan < 0xFFFF0000u) ? (kSiteVa + kWindowSpan) : 0xFFFF0000u;
    g_pageRegions = 0u; g_pageFree = 0u; g_pageCandidates = 0u; g_pageRejects = 0u; g_lastRejectCount = 0u;
    const unsigned imageEnd = kImageBase + kSizeOfImage;
    const unsigned upStart = (imageEnd + 0xFFFFu) & ~0xFFFFu;

    for (unsigned pass = 0; pass < 2u; ++pass) {
        unsigned addr = (pass == 0u) ? upStart : (kImageBase & ~0xFFFFu);
        while (g_pageRegions < kMaxRegions && g_pageCandidates < kMaxCandidates) {
            if (pass == 0u) { if (addr < lo || addr >= hi) break; }
            else if (addr < lo) break;
            MEMORY_BASIC_INFORMATION mbi;
            if (VirtualQuery((const void*)addr, &mbi, sizeof(mbi)) == 0) break;
            const unsigned base = (unsigned)(ULONG_PTR)mbi.BaseAddress;
            const unsigned size = (unsigned)mbi.RegionSize;
            if (size == 0u) break;
            ++g_pageRegions;
            const unsigned next = base + size;
            if (mbi.State == MEM_FREE && size >= 0x1000u) {
                ++g_pageFree;
                unsigned c = (base < lo) ? lo : base;
                c = (c + 0xFFFFu) & ~0xFFFFu;
                const unsigned end = (next < hi) ? next : hi;
                while (c + 0x1000u <= end && g_pageCandidates < kMaxCandidates &&
                       g_pageRejects < kMaxAttempts) {
                    if (AcceptCandidate(c, detail, cap)) return g_page;
                    c += 0x10000u;
                }
            }
            if (pass == 0u) { if (next <= addr) break; addr = next; }
            else { if (base <= 0x10000u) break; addr = base - 1u; }
        }
    }
    char last[3 * 72 + 8];
    RejectSummary(last, sizeof(last));
    char text[256];
    wsprintfA(text, "no page within rel32 reach: regions=%u free=%u candidates=%u rejects=%u last=[%s]",
              g_pageRegions, g_pageFree, g_pageCandidates, g_pageRejects, last);
    if (detail && cap != 0u) { unsigned n = 0; for (; text[n] && n + 1u < cap; ++n) detail[n] = text[n]; detail[n] = '\0'; }
    return 0;
}

#if defined(LSS_UNIFIED_RUNTIME)
bool g_runtimeSiteAttempted = false;
#endif
void FreeStubPage() {
#if defined(LSS_UNIFIED_RUNTIME)
    // An engine thread may already be executing the page after a patch attempt.
    if (g_runtimeSiteAttempted) return;
#endif
    if (g_page) { VirtualFree(g_page, 0, MEM_RELEASE); g_page = 0; g_pageVa = 0u; g_stubVa = 0u; }
}

// A live partial install has no proven thread drain. Keep the game sites and
// their reachable page intact; synthetic/legacy verification keeps its rollback.
bool RestoreFailedInstallBytes(const Image& im, unsigned va,
                               const unsigned char* bytes, unsigned len) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!im.synthetic) return false;
#endif
    return WriteBytesRaw(im, va, bytes, len);
}
void RecordFailedInstallRollback(const Image& im) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!im.synthetic) return;
#else
    (void)im;
#endif
    ++g_reverts;
}

// ===========================================================================
// 6. the emitters - they write bytes and RETURN the derived fields
// ===========================================================================
// Emits the 27 stub bytes ONLY. The dword the `call dword [abs32]` reads is deliberately NOT part
// of them: it lives in the page at stubVa + kStubHandlerSlot and is written by the caller (the page
// is 0x1000 bytes; the stub is 27), which keeps this buffer exactly kStubLen long.
void EmitStub(unsigned char* p, unsigned stubVa, unsigned contVa, int* jmpRel) {
    p[kStubPushadOff] = 0x60;                                  // pushad
    p[kStubPushfdOff] = 0x9C;                                  // pushfd
    p[kStubPushGiOff + 0] = 0xFF;                              // push dword [esp+0x28]
    p[kStubPushGiOff + 1] = 0x74;
    p[kStubPushGiOff + 2] = 0x24;
    p[kStubPushGiOff + 3] = 0x28;
    p[kStubCallOff + 0] = 0xFF;                                // call dword [stubVa+0x20]
    p[kStubCallOff + 1] = 0x15;
    PutU32(p + kStubCallOff + 2, stubVa + kStubHandlerSlot);
    p[kStubAddOff + 0] = 0x83;                                 // add esp,4
    p[kStubAddOff + 1] = 0xC4;
    p[kStubAddOff + 2] = 0x04;
    p[kStubPopfdOff] = 0x9D;                                   // popfd
    p[kStubPopadOff] = 0x61;                                   // popad
    p[kStubMovOff + 0] = kSiteBytes[0];                        // the displaced instruction, verbatim
    p[kStubMovOff + 1] = kSiteBytes[1];
    p[kStubMovOff + 2] = kSiteBytes[2];
    p[kStubMovOff + 3] = kSiteBytes[3];
    p[kStubMovOff + 4] = kSiteBytes[4];
    p[kStubJmpOff] = kHookOpcode;                              // jmp continuation
    int rel = 0;
    Rel32Fits(stubVa + kStubJmpOff, contVa, &rel);
    PutU32(p + kStubJmpOff + 1, (unsigned)rel);
    if (jmpRel) *jmpRel = rel;
}

// Writes the page's handler slot (the dword the stub's call reads). Kept separate from the emitter
// on purpose: the two live in different buffers.
void EmitPageHandlerSlot(unsigned char* page, unsigned handlerVa) {
    PutU32(page + kStubHandlerSlot, handlerVa);
}

void EmitHook(unsigned char* p, unsigned siteVa, unsigned stubVa, int* relOut) {
    p[0] = kHookOpcode;
    int rel = 0;
    Rel32Fits(siteVa, stubVa, &rel);
    PutU32(p + 1u, (unsigned)rel);
    if (relOut) *relOut = rel;
}

// Emits the seven bytes that replace `mov eax,edi ; call 0x0079FF20`: `mov eax,<name>` (5 bytes) then
// `jmp +0` (2 bytes), which lands exactly on kNameResumeVa. Seven bytes in, seven bytes out, so no
// displaced instruction has to be relocated anywhere - the whole pair is replaced.
void EmitNamePatch(unsigned char* p, unsigned nameVa) {
    p[0] = 0xB8u;                                  // mov eax, imm32
    PutU32(p + 1u, nameVa);
    p[5] = 0xEBu;                                  // jmp rel8
    p[6] = 0x00u;                                  // +0 -> the instruction after the patch
}

// The address the patch loads: this module's own wide string, alive for the process lifetime. The
// setter (`0x007E4EC0`) converts and copies it into the Player's own storage, so the module keeps
// ownership and nothing engine-side may free it.
unsigned NameStringVa() { return (unsigned)(ULONG_PTR)kPlayerWideName; }

// THE PER-PLAYER ANSWER (section 8d): the same seven bytes, but a jump into the module's own stub
// page instead of a constant load. `E9 rel32 90 90` displaces the whole `mov eax,edi ; call
// 0x0079FF20` pair; the two NOPs keep the length exact, so the resume point and the read-back
// arithmetic are the ones the (a0) patch already proved.
void EmitNameJump(unsigned char* p, unsigned siteVa, unsigned stubVa) {
    p[0] = kHookOpcode;                       // E9 rel32
    int rel = 0;
    Rel32Fits(siteVa, stubVa, &rel);
    PutU32(p + 1u, (unsigned)rel);
    p[5] = kNameJumpTail[0];                  // 90
    p[6] = kNameJumpTail[1];                  // 90
}

// The name stub: register-preserving like the other three, pushing the live Player (`53` = `push ebx`;
// EBX IS the Player - `mov ebx,ecx` at `0x007E73F1`, and the engine's own `mov ecx,ebx` at
// `0x007E746C` / `0x007E7497`) and jumping to the (a0) resume point with the handler's answer in EAX.
//
// The handler return must enter pushad's saved EAX at [esp+0x20] before
// popad; the continuation consumes it. call [abs32] uses the page base for
// the handler slot, not the stub base, to avoid an invalid indirect call.
void EmitNameStub(unsigned char* p, unsigned pageVa, unsigned stubVa, unsigned contVa, int* jmpRel) {
    p[0] = 0x60;                                       // pushad
    p[1] = 0x9C;                                       // pushfd
    p[kNameStubPushOff] = 0x53;                        // push ebx   <- the LIVE Player itself
    p[kNameStubCallOff + 0] = 0xFF;                    // call dword [pageVa + kNameHandlerSlot]
    p[kNameStubCallOff + 1] = 0x15;
    PutU32(p + kNameStubCallOff + 2, pageVa + kNameHandlerSlot);
    p[kNameStubAddOff + 0] = 0x83;                     // add esp,4  (cdecl: the stub drops the arg)
    p[kNameStubAddOff + 1] = 0xC4;
    p[kNameStubAddOff + 2] = 0x04;
    p[kNameStubStoreOff + 0] = 0x89;                   // mov [esp+0x20],eax
    p[kNameStubStoreOff + 1] = 0x44;                   //   /0, [ESP+disp8]
    p[kNameStubStoreOff + 2] = 0x24;                   //   SIB: no index, base = ESP
    p[kNameStubStoreOff + 3] = (unsigned char)kNameStubStoreDisp;   // pushad's saved EAX slot
    p[kNameStubPopfdOff] = 0x9D;                       // popfd
    p[kNameStubPopadOff] = 0x61;                       // popad -> EAX = the handler's answer
    p[kNameStubJmpOff] = kHookOpcode;                  // jmp 0x007E7479 (the (a0) resume point)
    int rel = 0;
    Rel32Fits(stubVa + kNameStubJmpOff, contVa, &rel);
    PutU32(p + kNameStubJmpOff + 1, (unsigned)rel);
    if (jmpRel) *jmpRel = rel;
}

// The same handler-slot arithmetic check the record stub has: the emitted `call [abs32]` must read
// the very page dword the install writes the handler into.
bool NameStubHandlerSlotMatches(unsigned pageVa) {
    unsigned char probe[kNameStubLen];
    EmitNameStub(probe, pageVa, pageVa + kNameStubOff, kNameResumeVa, 0);
    unsigned got = 0;
    for (unsigned i = 0; i < 4u; ++i) got |= ((unsigned)probe[kNameStubCallOff + 2u + i]) << (8u * i);
    return got == pageVa + kNameHandlerSlot;
}

void EmitProductNameStub(unsigned char* p, unsigned pageVa, unsigned stubVa, unsigned contVa,
                         unsigned nativeResolverVa) {
    memset(p, 0x90, kProductNameStubLen);
    p[0] = 0x60; p[1] = 0x9C; p[2] = 0x53;
    p[3] = 0xFF; p[4] = 0x15;
    PutU32(p + 5u, pageVa + kProductNameHandlerSlot);
    p[9] = 0x83; p[10] = 0xC4; p[11] = 0x04;
    p[kProductNameCmpOff] = 0x83; p[13] = 0xF8; p[14] = (unsigned char)kProductNameFallbackSentinel;
    p[kProductNameJneOff] = 0x75; p[kProductNameJneOff + 1u] = 7u;
    p[kProductNameNativeMovOff] = 0x8B; p[kProductNameNativeMovOff + 1u] = 0xC7;
    p[kProductNameNativeCallOff] = 0xE8;
    PutU32(p + kProductNameNativeCallOff + 1u,
           nativeResolverVa - (stubVa + kProductNameNativeCallOff + 5u));
    p[kProductNameStoreOff] = 0x89; p[kProductNameStoreOff + 1u] = 0x44;
    p[kProductNameStoreOff + 2u] = 0x24; p[kProductNameStoreOff + 3u] = 0x20;
    p[kProductNamePopfdOff] = 0x9D; p[kProductNamePopadOff] = 0x61;
    p[kProductNameResumeJmpOff] = 0xE9;
    PutU32(p + kProductNameResumeJmpOff + 1u,
           contVa - (stubVa + kProductNameResumeJmpOff + 5u));
}

bool ProductNameStubHandlerSlotMatches(unsigned pageVa) {
    unsigned char probe[kProductNameStubLen];
    EmitProductNameStub(probe, pageVa, pageVa + kProductNameStubOff, kNameResumeVa,
                        kNativeNameResolverVa);
    unsigned handler = 0u;
    for (unsigned i = 0u; i < 4u; ++i)
        handler |= ((unsigned)probe[5u + i]) << (8u * i);
    unsigned nativeRel = 0u, resumeRel = 0u;
    for (unsigned i = 0u; i < 4u; ++i) {
        nativeRel |= ((unsigned)probe[kProductNameNativeCallOff + 1u + i]) << (8u * i);
        resumeRel |= ((unsigned)probe[kProductNameResumeJmpOff + 1u + i]) << (8u * i);
    }
    const unsigned stubVa = pageVa + kProductNameStubOff;
    const unsigned nativeTarget = stubVa + kProductNameNativeCallOff + 5u + nativeRel;
    const unsigned resumeTarget = stubVa + kProductNameResumeJmpOff + 5u + resumeRel;
    return probe[0] == 0x60 && probe[1] == 0x9C && probe[2] == 0x53 &&
           probe[3] == 0xFF && probe[4] == 0x15 && handler == pageVa + kProductNameHandlerSlot &&
           probe[12] == 0x83 && probe[13] == 0xF8 &&
           probe[14] == kProductNameFallbackSentinel && probe[15] == 0x75 && probe[16] == 7u &&
           probe[17] == 0x8B && probe[18] == 0xC7 && probe[19] == 0xE8 &&
           probe[24] == 0x89 && probe[25] == 0x44 && probe[26] == 0x24 && probe[27] == 0x20 &&
           probe[28] == 0x9D && probe[29] == 0x61 && probe[30] == 0xE9 &&
           nativeTarget == kNativeNameResolverVa && resumeTarget == kNameResumeVa;
}

// THE SPAWN-IDENTITY SEAM'S STUB (section 8e). `World_GetRand`'s tail, and it is the FIRST stub of
// this module that returns an answer to the ENGINE rather than to a continuation the module owns:
// its final `jmp` lands on the engine's own `add eax,edi`, so the EAX the stub leaves is the
// engine's drawn OFFSET, replaced by the handler's answer. Everything the engine needs after that
// (EDI = MIN for the `add`, the EDI/ESI pops, the `ret 8`) is the engine's own code.
//
//   off  bytes              meaning
//    0   60                 pushad
//    1   9C                 pushfd
//    2   F3 0F 5C CB        subss xmm1,xmm3        the FIRST stolen instruction, verbatim
//    6   F3 0F 2C C1        cvttss2si eax,xmm1     the SECOND, verbatim -> EAX = the engine's offset
//   10   50                 push eax               arg3 = the engine's own OFFSET
//   11   56                 push esi               arg2 = RANGE (ESI = MAX-MIN)
//   12   57                 push edi               arg1 = MIN
//   13   FF 15 <abs32>      call dword [page + kGetRandHandlerSlot]   (the PAGE base, as always)
//   19   83 C4 0C           add esp,12             cdecl: the stub drops its three arguments
//   22   89 44 24 20        mov [esp+0x20],eax     the answer -> pushad's saved-EAX slot
//   26   9D                 popfd
//   27   61                 popad                  -> EAX = the answer, every other register restored
//   28   E9 <rel32>          jmp 0x008D1CBC        the engine's own epilogue (or the game-state telemetry's hook)
//
// THE REPLAY ORDER IS THE POINT: the two stolen instructions run BEFORE the handler is called, so
// (a) the engine's own draw/conversion has already happened and the RNG has advanced exactly as
// vanilla - the twelve wargear draws that follow the hero pick are unchanged - and (b) whatever the
// handler does to the xmm registers cannot matter, because no FP work is left to do.
void EmitGetRandStub(unsigned char* p, unsigned pageVa, unsigned stubVa, unsigned contVa, int* jmpRel) {
    p[0] = 0x60;                                       // pushad
    p[1] = 0x9C;                                       // pushfd
    for (unsigned i = 0; i < kGetRandSiteLen; ++i) p[kGetRandStubRepOff + i] = kGetRandSiteBytes[i];
    p[kGetRandStubPushOff]  = 0x50;                    // push eax  (the engine's own OFFSET)
    p[kGetRandStubPush2Off] = 0x56;                    // push esi  (RANGE)
    p[kGetRandStubPush3Off] = 0x57;                    // push edi  (MIN)  <- arg1
    p[kGetRandStubCallOff + 0] = 0xFF;                 // call dword [pageVa + kGetRandHandlerSlot]
    p[kGetRandStubCallOff + 1] = 0x15;
    PutU32(p + kGetRandStubCallOff + 2, pageVa + kGetRandHandlerSlot);
    p[kGetRandStubAddOff + 0] = 0x83;                  // add esp,0xC
    p[kGetRandStubAddOff + 1] = 0xC4;
    p[kGetRandStubAddOff + 2] = 0x0C;
    p[kGetRandStubStoreOff + 0] = 0x89;                // mov [esp+0x20],eax
    p[kGetRandStubStoreOff + 1] = 0x44;
    p[kGetRandStubStoreOff + 2] = 0x24;
    p[kGetRandStubStoreOff + 3] = (unsigned char)(4u + 7u * 4u);   // pushad's saved EAX slot
    p[kGetRandStubPopfdOff] = 0x9D;                    // popfd
    p[kGetRandStubPopadOff] = 0x61;                    // popad -> EAX = the handler's answer
    p[kGetRandStubJmpOff] = kHookOpcode;               // jmp 0x008D1CBC
    int rel = 0;
    Rel32Fits(stubVa + kGetRandStubJmpOff, contVa, &rel);
    PutU32(p + kGetRandStubJmpOff + 1, (unsigned)rel);
    if (jmpRel) *jmpRel = rel;
}

bool GetRandStubHandlerSlotMatches(unsigned pageVa) {
    unsigned char probe[kGetRandStubLen];
    EmitGetRandStub(probe, pageVa, pageVa + kGetRandStubOff, kGetRandContVa, 0);
    unsigned got = 0;
    for (unsigned i = 0; i < 4u; ++i) got |= ((unsigned)probe[kGetRandStubCallOff + 2u + i]) << (8u * i);
    return got == pageVa + kGetRandHandlerSlot;
}

// The eight bytes that displace the site: `E9 rel32` into the module's stub plus three NOPs, so the
// window's LENGTH (and therefore the continuation arithmetic) is the stolen window's own.
void EmitGetRandHook(unsigned char* p, unsigned siteVa, unsigned stubVa) {
    EmitHook(p, siteVa, stubVa, 0);
    for (unsigned i = 0; i < 3u; ++i) p[kHookLen + i] = kGetRandSiteTail[i];
}

// Call-through wrapper for FUN_0079E880. Its exact nonstandard entry ABI is preserved: EAX is the
// descriptor vector, ECX is the records vector, five stack arguments are copied in their original
// order, the native callee's `ret 0x14` cleans the copied arguments, and the wrapper's own `ret
// 0x14` gives the original callsite the same post-call ESP. The only optional change is arg1 (the
// builder flags): 0x02 selects its already-existing active-record-count route.
void EmitDescriptorBuilderWrapper(unsigned char* p, unsigned pageVa, unsigned wrapperVa,
                                  unsigned builderVa, int* nativeRel) {
    const unsigned char prefix[] = {
        0x55,                         // push ebp
        0x8B, 0xEC,                   // mov ebp,esp
        0x50,                         // save incoming EAX (descriptor vector)
        0x51,                         // save incoming ECX (records vector)
        0x83, 0xEC, 0x04,             // reserve helper-result local at [ebp-0x0C]
        0x8B, 0x45, 0xF8,             // mov eax,[ebp-8] (records vector)
        0x83, 0xE8, 0x0C,             // sub eax,0x0C (manager base)
        0x50,                         // push eax (helper arg1)
        0xFF, 0x15, 0, 0, 0, 0,       // call dword [page + handler slot]
        0x83, 0xC4, 0x04,             // add esp,4 (cdecl helper)
        0x89, 0x45, 0xF4,             // mov [ebp-0x0C],eax
        0xFF, 0x75, 0x18,             // push [ebp+0x18] arg5
        0xFF, 0x75, 0x14,             // push [ebp+0x14] arg4
        0xFF, 0x75, 0x10,             // push [ebp+0x10] arg3
        0x8B, 0x45, 0x0C,             // mov eax,[ebp+0x0C] original arg2/flags
        0x83, 0x7D, 0xF4, 0x00,       // cmp dword [ebp-0x0C],0
        0x74, 0x05,                   // jz keep_flags
        0xB8, 0x02, 0x00, 0x00, 0x00,// mov eax,0x02 (count-bounded builder mode)
        0x50,                         // push eax (possibly narrowed flags)
        0xFF, 0x75, 0x08,             // push [ebp+8] arg1/records vector
        0x8B, 0x45, 0xFC,             // restore eax (descriptor vector)
        0x8B, 0x4D, 0xF8,             // restore ecx (records vector)
        0xE8, 0, 0, 0, 0,             // call native builder
        0xC9,                         // leave
        0xC2, 0x14, 0x00              // ret 0x14: match native callee cleanup at callsite
    };
    memcpy(p, prefix, sizeof(prefix));
    PutU32(p + 17u, pageVa + kDescriptorHandlerSlot);
    int rel = 0;
    Rel32Fits(wrapperVa + 60u, builderVa, &rel);
    PutU32(p + 61u, (unsigned)rel);
    if (nativeRel) *nativeRel = rel;
}

void EmitDescriptorBuilderCallHook(unsigned char* p, unsigned siteVa, unsigned wrapperVa,
                                   int* relOut) {
    p[0] = 0xE8;
    int rel = 0;
    Rel32Fits(siteVa, wrapperVa, &rel);
    PutU32(p + 1u, (unsigned)rel);
    if (relOut) *relOut = rel;
}

bool DescriptorBuilderWrapperMatches(unsigned pageVa, unsigned wrapperVa, unsigned builderVa) {
    unsigned char probe[kDescriptorWrapperLen];
    int rel = 0;
    EmitDescriptorBuilderWrapper(probe, pageVa, wrapperVa, builderVa, &rel);
    unsigned slot = 0u, targetRel = 0u;
    for (unsigned i = 0u; i < 4u; ++i) {
        slot |= ((unsigned)probe[17u + i]) << (8u * i);
        targetRel |= ((unsigned)probe[61u + i]) << (8u * i);
    }
    const unsigned target = wrapperVa + 65u + targetRel;
    return sizeof(probe) == kDescriptorWrapperLen && probe[0] == 0x55u &&
           probe[1] == 0x8Bu && probe[2] == 0xECu && probe[3] == 0x50u && probe[4] == 0x51u &&
           probe[8] == 0x8Bu && probe[9] == 0x45u && probe[10] == 0xF8u &&
           probe[15] == 0xFFu && probe[16] == 0x15u &&
           slot == pageVa + kDescriptorHandlerSlot &&
           probe[27] == 0xFFu && probe[30] == 0xFFu && probe[33] == 0xFFu &&
           probe[45] == 0xB8u && probe[46] == kDescriptorForceFlags &&
           probe[54] == 0x8Bu && probe[57] == 0x8Bu && probe[60] == 0xE8u &&
           target == builderVa && probe[65] == 0xC9u &&
           probe[66] == 0xC2u && probe[67] == 0x14u && probe[68] == 0x00u &&
           Rel32Fits(kDescriptorBuildSiteVa, wrapperVa, 0) && rel != 0;
}

bool InstallDescriptorBuilderHook(const Image& im) {
    if (g_productSessionRequired == 0u) {
        Log("SCN descriptor_builder_hook inert=product_session_disabled (site remains native)");
        return true;
    }
    if (!g_page || !g_stubVa) {
        SetRefuse(kRejectDescriptorWrapper); ++g_refused;
        Log("SCN refuse guard=%s reason=stub_page_missing", kRejectDescriptorWrapper);
        return false;
    }

    const unsigned wrapperVa = g_stubVa + kDescriptorWrapperOff;
    if (!DescriptorBuilderWrapperMatches(g_stubVa, wrapperVa, kDescriptorBuilderVa) ||
        !Rel32Fits(wrapperVa + kDescriptorNativeCallOff, kDescriptorBuilderVa, 0)) {
        SetRefuse(kRejectDescriptorWrapper); ++g_refused;
        Log("SCN refuse guard=%s wrapper=0x%08X native=0x%08X", kRejectDescriptorWrapper,
            wrapperVa, kDescriptorBuilderVa);
        return false;
    }

    unsigned char wrapper[kDescriptorWrapperLen];
    int nativeRel = 0;
    EmitDescriptorBuilderWrapper(wrapper, g_stubVa, wrapperVa, kDescriptorBuilderVa, &nativeRel);
    memcpy(g_page + kDescriptorWrapperOff, wrapper, sizeof(wrapper));
    PutU32(g_page + kDescriptorHandlerSlot, (unsigned)(ULONG_PTR)&SoloDescriptorCountMode);
    FlushInstructionCache(GetCurrentProcess(), g_page + kDescriptorWrapperOff, sizeof(wrapper));
    unsigned handlerBack = 0u;
    if (memcmp(g_page + kDescriptorWrapperOff, wrapper, sizeof(wrapper)) != 0 ||
        !SafeReadU32(g_stubVa + kDescriptorHandlerSlot, &handlerBack) ||
        handlerBack != (unsigned)(ULONG_PTR)&SoloDescriptorCountMode) {
        SetRefuse(kRejectDescriptorWrapper); ++g_refused;
        Log("SCN refuse guard=%s wrapper_readback=0 handler_slot_readback=0x%08X",
            kRejectDescriptorWrapper, handlerBack);
        return false;
    }
    ++g_stubs;

    unsigned char hook[5];
    int siteRel = 0;
    EmitDescriptorBuilderCallHook(hook, kDescriptorBuildSiteVa, wrapperVa, &siteRel);
    if (!Rel32Fits(kDescriptorBuildSiteVa, wrapperVa, 0) ||
        !WriteBytesRaw(im, kDescriptorBuildSiteVa, hook, sizeof(hook))) {
        SetRefuse(kRejectProtect); ++g_refused;
        Log("SCN refuse guard=%s va=0x%08X (descriptor builder call)", kRejectProtect,
            kDescriptorBuildSiteVa);
        return false;
    }

    unsigned char back[5];
    bool same = ReadBytes(im, kDescriptorBuildSiteVa, back, sizeof(back));
    for (unsigned i = 0u; same && i < sizeof(back); ++i) same = back[i] == hook[i];
    ++g_readbacks;
    if (!same) {
        RestoreFailedInstallBytes(im, kDescriptorBuildSiteVa, kDescriptorBuildSiteBytes,
                      sizeof(kDescriptorBuildSiteBytes));
        RecordFailedInstallRollback(im);
        SetRefuse(kRejectDescriptorReadback); ++g_refused;
        Log("SCN refuse guard=%s va=0x%08X rollback_requested=1", kRejectDescriptorReadback,
            kDescriptorBuildSiteVa);
        return false;
    }

    g_descriptorHookInstalled = true;
    ++g_hooks;
    char got[3 * 8], code[3 * 72];
    OptionalInstallHex(im, kDescriptorBuildSiteVa, sizeof(hook), got, sizeof(got));
    OptionalInstallHexOf(im, wrapper, sizeof(wrapper), code, sizeof(code));
    Log("SCN descriptor_builder_hook site=0x%08X hook=[%s] stub=0x%08X len=%u code=[%s] "
        "handler=0x%08X native=0x%08X native_rel=0x%X site_rel=0x%X (only frozen local SOLO "
        "may pass argument flags 0x02; native manager flags stay unchanged)",
        kDescriptorBuildSiteVa, got, wrapperVa, (unsigned)sizeof(wrapper), code,
        (unsigned)(ULONG_PTR)&SoloDescriptorCountMode, kDescriptorBuilderVa,
        (unsigned)nativeRel, (unsigned)siteRel);
    return true;
}

// The record stub preserves registers, calls its no-argument handler via the
// page-based slot, and replays the six displaced prologue bytes.
void EmitRecStub(unsigned char* p, unsigned pageVa, unsigned stubVa, unsigned contVa, int* jmpRel) {
    p[0] = 0x60;                                       // pushad
    p[1] = 0x9C;                                       // pushfd
    p[kRecCallOff + 0] = 0xFF;                         // call dword [pageVa + kRecHandlerSlot]
    p[kRecCallOff + 1] = 0x15;
    PutU32(p + kRecCallOff + 2, pageVa + kRecHandlerSlot);
    p[kRecPopfdOff] = 0x9D;                            // popfd
    p[kRecPopadOff] = 0x61;                            // popad
    for (unsigned i = 0; i < kRecSiteLen; ++i) p[kRecMovOff + i] = kRecSiteBytes[i];
    p[kRecJmpOff] = kHookOpcode;                       // jmp continuation
    int rel = 0;
    Rel32Fits(stubVa + kRecJmpOff, contVa, &rel);
    PutU32(p + kRecJmpOff + 1, (unsigned)rel);
    if (jmpRel) *jmpRel = rel;
}

// Check that call [abs32] reads the handler slot written at install.
bool RecStubHandlerSlotMatches(unsigned pageVa) {
    unsigned char probe[kRecStubLen];
    EmitRecStub(probe, pageVa, pageVa + kRecStubOff, kRecContVa, 0);
    unsigned got = 0;
    for (unsigned i = 0; i < 4u; ++i) got |= ((unsigned)probe[kRecCallOff + 2u + i]) << (8u * i);
    return got == pageVa + kRecHandlerSlot;
}

// The member-count latch stub (site 4): register-preserving like the other two, but it pushes the
// getter's OWN second argument - the out vector - read from the stack it was called with, and it
// ends by replaying the five stolen bytes, the last of which is `ret 8`: the stub IS the getter's
// tail and needs no continuation jump. `push dword [esp+0x34]` is `ESP0 + 0x10` because pushad (32)
// and pushfd (4) moved ESP down by 36 first; at the site the getter's stack is
// [esp]=saved EDI, [esp+4]=saved ESI, [esp+8]=return address, [esp+0xC]=this, [esp+0x10]=out.
unsigned Rd32(unsigned addr);   // the handler block's own guarded read primitive (defined below)
void EmitMemStub(unsigned char* p, unsigned pageVa, unsigned stubVa) {
    p[0] = 0x60;                                       // pushad
    p[1] = 0x9C;                                       // pushfd
    p[kMemStubPushOff + 0] = 0xFF;                     // push dword [esp+0x34]
    p[kMemStubPushOff + 1] = 0x74;
    p[kMemStubPushOff + 2] = 0x24;
    p[kMemStubPushOff + 3] = (unsigned char)kMemStubPushDisp;
    p[kMemStubCallOff + 0] = 0xFF;                     // call dword [pageVa + kMemHandlerSlot]
    p[kMemStubCallOff + 1] = 0x15;
    PutU32(p + kMemStubCallOff + 2, pageVa + kMemHandlerSlot);
    p[kMemStubAddOff + 0] = 0x83;                      // add esp,4
    p[kMemStubAddOff + 1] = 0xC4;
    p[kMemStubAddOff + 2] = 0x04;
    p[kMemStubPopfdOff] = 0x9D;                        // popfd
    p[kMemStubPopadOff] = 0x61;                        // popad
    for (unsigned i = 0; i < kMemSiteLen; ++i) p[kMemStubMovOff + i] = kMemSiteBytes[i];
    (void)stubVa;
}

bool MemStubHandlerSlotMatches(unsigned pageVa) {
    unsigned char probe[kMemStubLen];
    EmitMemStub(probe, pageVa, pageVa + kMemStubOff);
    unsigned got = 0;
    for (unsigned i = 0; i < 4u; ++i) got |= ((unsigned)probe[kMemStubCallOff + 2u + i]) << (8u * i);
    return got == pageVa + kMemHandlerSlot;
}

// ===========================================================================
// 6b. THE GATE'S MEMBER COUNT, LATCHED READ-ONLY (site 4)
// ===========================================================================
// What is latched, exactly: the COUNT dword of the out vector the gate's own member getter
// (`MatchInternal::vtbl+0x0C`, `0x005F6E60`) filled - the value the gate compares against 1 at
// `0x0044874D`, and the value the game-state telemetry publishes as `gate_member_count_last`. `0` means "never
// read", so an un-read count is `gate_member_unreadable` and never a `0`.
//
// This is READ-ONLY instrumentation: no game value is written, no engine function is called, and the
// only memory touched is this module's own latch. The getter runs a few times per gate call in the
// lobby, so the logging is bounded - the first observation and then every CHANGE of the latched
// value, at most kMaxMemberCountLines lines - and the counters account for every call.
unsigned g_memberCountSeen      = 0u;    // 0 = the getter's count was never read
long     g_memberCountLast      = -1;    // ... its last value (>= 0 whenever seen != 0)
unsigned g_memberCountCalls     = 0u;
unsigned g_memberCountReads     = 0u;
unsigned g_memberCountChanges   = 0u;
unsigned g_memberCountUnreadable = 0u;

extern "C" void __cdecl ScnOnMemberCount(unsigned outVec) {
    ++g_memberCountCalls;
    if (outVec == 0u || !Accessible(outVec + kMemOutCountOff, 4u)) {
        // An unreadable out vector is NOT a zero: the latch keeps its previous value and the
        // refusal direction (`gate_member_unreadable`) covers a latch that was never written.
        ++g_memberCountUnreadable;
        return;
    }
    const unsigned count = Rd32(outVec + kMemOutCountOff);
    const bool changed = (g_memberCountSeen == 0u) || ((unsigned)g_memberCountLast != count);
    if (changed) ++g_memberCountChanges;
    if (changed && g_memberCountChanges <= kMaxMemberCountLines) {
        Log("SCN member_count out=0x%08X count=%u calls=%u reads=%u changes=%u unreadable=%u "
            "(the gate's own member count, read at the getter's tail - the value compared at "
            "0x0044874D)", outVec, count, g_memberCountCalls, g_memberCountReads,
            g_memberCountChanges, g_memberCountUnreadable);
    }
    g_memberCountLast = (long)count;
    g_memberCountSeen = 1u;
    ++g_memberCountReads;
}

// Session-shape guard: human-type checks alone do not cover all remote rows.
// Allow only the local shape using the gate member count and session count.
//
//     proceed  <=>  the gate's own member count == 1          (site 4's latch)
//                   AND the persistent session table's count == 0  ([MI+0x1E0])
//
// `MI` is `[0x01335030] + 0x1908`, the object the gate loads for itself, so no engine call is needed
// to reach it. Every other case - including a field that cannot be read - refuses BY NAME, writes
// NOTHING and calls NO engine function. It is ON by default in any injected module (it is a safety
// guard, not a feature) and it has no config key; the barrier/latch switches stay as they are.
//
// The two readings define the supported local shape; unreadable state refuses.
enum ShapeCode {
    kShapeOk = 0,
    kShapeGateMemberUnreadable,   // the gate's member count was never read (or the frame was)
    kShapeGateMemberNotOne,       // ... it was read and is not exactly 1
    kShapeSessionUnreadable,      // the session object (or its count word) could not be read
    kShapeSessionNotZero          // ... it was read and is not exactly 0
};

const char* ShapeCodeName(int code) {
    switch (code) {
    case kShapeOk:                     return "ok";
    case kShapeGateMemberUnreadable:   return "gate_member_unreadable";
    case kShapeGateMemberNotOne:       return "gate_member_not_one";
    case kShapeSessionUnreadable:      return "session_count_unreadable";
    case kShapeSessionNotZero:         return "session_count_not_zero";
    default:                           return "unknown";
    }
}

struct ShapeReport {
    int code;
    bool memberKnown;
    unsigned memberCount;
    unsigned session;
    bool sessionRead;
    unsigned sessionBase;
    unsigned sessionCount;
};

unsigned g_shapeCalls = 0u, g_shapeHeld = 0u;
unsigned g_shapeGateUnreadable = 0u, g_shapeGateNotOne = 0u;
unsigned g_shapeSessionUnreadable = 0u, g_shapeSessionNotZero = 0u;
unsigned g_shapeSessionZero = 0u;   // calls whose BOTH readings were the measured local ones

// The test seam for the manager global: the self-test points it at its own dword. The game path never
// moves it (the module only READS through it).
unsigned g_sessionGlobalVa = kSessionGlobalVa;

int SessionShape(ShapeReport* out) {
    ShapeReport rep;
    rep.code = kShapeOk;
    rep.memberKnown = false;
    rep.memberCount = 0u;
    rep.session = 0u;
    rep.sessionRead = false;
    rep.sessionBase = 0u;
    rep.sessionCount = 0u;

    int code = kShapeOk;
    // ---- field A: the gate's own member count (latched at the getter's tail) ----
    rep.memberKnown = (g_memberCountSeen != 0u) && (g_memberCountLast >= 0);
    rep.memberCount = rep.memberKnown ? (unsigned)g_memberCountLast : 0u;
    if (!rep.memberKnown) {
        code = kShapeGateMemberUnreadable;
    } else if (rep.memberCount != kShapeMemberCount) {
        code = kShapeGateMemberNotOne;
    } else {
        // ---- field B: the persistent session table's count, [MatchInternal+0x1E0] ----
        unsigned mgr = 0u;
        if (!Accessible(g_sessionGlobalVa, 4u)) {
            code = kShapeSessionUnreadable;
        } else {
            mgr = Rd32(g_sessionGlobalVa);
            if (mgr == 0u) {
                code = kShapeSessionUnreadable;
            } else {
                const unsigned session = mgr + kSessionMatchInternalOff;
                rep.session = session;
                if (!Accessible(session + kSessionTableBaseOffset, 4u) ||
                    !Accessible(session + kSessionTableCountOffset, 4u)) {
                    code = kShapeSessionUnreadable;
                } else {
                    rep.sessionRead = true;
                    rep.sessionBase = Rd32(session + kSessionTableBaseOffset);
                    rep.sessionCount = Rd32(session + kSessionTableCountOffset);
                    if (rep.sessionCount != kShapeSessionCount) code = kShapeSessionNotZero;
                }
            }
        }
    }
    rep.code = code;

    ++g_shapeCalls;
    if (code == kShapeOk && rep.sessionRead) ++g_shapeSessionZero;
    switch (code) {
    case kShapeOk:                     break;
    case kShapeGateMemberUnreadable:   ++g_shapeGateUnreadable; break;
    case kShapeGateMemberNotOne:       ++g_shapeGateNotOne; break;
    case kShapeSessionUnreadable:      ++g_shapeSessionUnreadable; break;
    case kShapeSessionNotZero:         ++g_shapeSessionNotZero; break;
    default: break;
    }
    if (out) *out = rep;
    return code;
}

int SessionShapeForMatch(ShapeReport* out, bool twoHumanOpenAi, unsigned actualHumanRows) {
    if (!twoHumanOpenAi) return SessionShape(out);
    ShapeReport rep;
    rep.code = kShapeOk;
    rep.memberKnown = (g_memberCountSeen != 0u) && (g_memberCountLast >= 0);
    rep.memberCount = rep.memberKnown ? (unsigned)g_memberCountLast : actualHumanRows;
    rep.session = 0u;
    rep.sessionRead = false;
    rep.sessionBase = 0u;
    rep.sessionCount = 0u;

    const unsigned expectedHumans = (g_productSessionRequired != 0u &&
        g_matchRuntime.Captured() &&
        g_matchRuntime.Snapshot().global_mode == LSS_MODE_AI &&
        g_matchRuntime.Snapshot().slots[0].kind == LSS_SLOT_HUMAN &&
        g_matchRuntime.Snapshot().slots[1].kind == LSS_SLOT_HUMAN) ? 3u : 2u;

    int code = kShapeOk;
    if (actualHumanRows != expectedHumans) {
        code = kShapeGateMemberNotOne;
    } else if (rep.memberKnown && rep.memberCount != expectedHumans) {
        code = kShapeGateMemberNotOne;
    } else {
        unsigned mgr = 0u;
        if (!Accessible(g_sessionGlobalVa, 4u)) {
            code = kShapeSessionUnreadable;
        } else {
            mgr = Rd32(g_sessionGlobalVa);
            if (mgr == 0u) {
                code = kShapeSessionUnreadable;
            } else {
                const unsigned session = mgr + kSessionMatchInternalOff;
                rep.session = session;
                if (!Accessible(session + kSessionTableBaseOffset, 4u) ||
                    !Accessible(session + kSessionTableCountOffset, 4u)) {
                    code = kShapeSessionUnreadable;
                } else {
                    rep.sessionRead = true;
                    rep.sessionBase = Rd32(session + kSessionTableBaseOffset);
                    rep.sessionCount = Rd32(session + kSessionTableCountOffset);
                    if (rep.sessionCount != kShapeSessionCount) code = kShapeSessionNotZero;
                }
            }
        }
    }
    rep.code = code;

    ++g_shapeCalls;
    if (code == kShapeOk && rep.sessionRead) ++g_shapeSessionZero;
    switch (code) {
    case kShapeOk:                     break;
    case kShapeGateMemberUnreadable:   ++g_shapeGateUnreadable; break;
    case kShapeGateMemberNotOne:       ++g_shapeGateNotOne; break;
    case kShapeSessionUnreadable:      ++g_shapeSessionUnreadable; break;
    case kShapeSessionNotZero:         ++g_shapeSessionNotZero; break;
    default: break;
    }
    if (out) *out = rep;
    return code;
}

// The register-preserving entry the site-4 stub calls (cdecl; the stub cleans its own argument).
void* MemHandlerAddress() { return (void*)&ScnOnMemberCount; }


// Completes `records[i].+0x14` ... (defined after the helpers it uses, below)
void CompleteRecords();
extern "C" void __cdecl ScnOnRecords() { CompleteRecords(); }
void* RecHandlerAddress() { return (void*)&ScnOnRecords; }

// ===========================================================================
// 7. the identity guard
// ===========================================================================
struct Identity { unsigned base, machine, stamp, sizeOfImage, pe32, peOk, ntOff; };

bool IdentityOk(const Image& im, Identity* id) {
    if (id) { id->base = im.reportedBase; id->machine = 0; id->stamp = 0; id->sizeOfImage = 0;
              id->pe32 = 0; id->peOk = 0; id->ntOff = 0; }
    if (im.reportedBase != kImageBase) return false;
    unsigned char b[4];
    if (!ReadBytes(im, kImageBase + 0x3Cu, b, 4u)) return false;
    const unsigned ntOff = (unsigned)b[0] | ((unsigned)b[1] << 8) | ((unsigned)b[2] << 16) |
                           ((unsigned)b[3] << 24);
    if (id) id->ntOff = ntOff;
    if (ntOff == 0u || ntOff > 0x400u) return false;
    unsigned char sig[4];
    if (!ReadBytes(im, kImageBase + ntOff, sig, 4u)) return false;
    if (!(sig[0] == 'P' && sig[1] == 'E' && sig[2] == 0 && sig[3] == 0)) return false;
    if (id) id->peOk = 1u;
    unsigned char fh[20];
    if (!ReadBytes(im, kImageBase + ntOff + 4u, fh, 20u)) return false;
    const unsigned machine = (unsigned)fh[0] | ((unsigned)fh[1] << 8);
    const unsigned stamp = (unsigned)fh[4] | ((unsigned)fh[5] << 8) | ((unsigned)fh[6] << 16) |
                           ((unsigned)fh[7] << 24);
    unsigned char opt[64];
    if (!ReadBytes(im, kImageBase + ntOff + 24u, opt, 64u)) return false;
    const unsigned optMagic = (unsigned)opt[0] | ((unsigned)opt[1] << 8);   // PE32 = 0x010B
    const unsigned sizeOfImage = (unsigned)opt[56] | ((unsigned)opt[57] << 8) |
                                 ((unsigned)opt[58] << 16) | ((unsigned)opt[59] << 24);
    if (id) { id->machine = machine; id->stamp = stamp; id->sizeOfImage = sizeOfImage;
              id->pe32 = (optMagic == 0x010Bu) ? 1u : 0u; }
    return machine == 0x014Cu && stamp == kTimeStamp && sizeOfImage == kSizeOfImage &&
           optMagic == 0x010Bu;
}

} // namespace scn

// ===========================================================================
// 8. THE HANDLER - the whole behaviour change lives here
// ===========================================================================
namespace scn {

volatile long g_inHandler = 0;
bool g_humanSourceLogged = false;
bool g_inertLogged[16] = { false };
bool g_capLogged = false;

unsigned Rd32(unsigned addr) { return *(volatile unsigned*)addr; }
void* RdPtr(unsigned addr) { return *(void* volatile*)addr; }

void RuntimeRefuse(const char* why, unsigned slot) {
    ++g_runtimeRefusals;
    g_runtimeRefuse = why;
    Log("SCN runtime_refuse guard=%s slot=%u (nothing written)", why, slot);
}

// One slot's identity test. `race`/`wide` are the string objects' data pointers.
//
// THE PREDICATE, exactly: a slot HAS identity when BOTH of these hold -
//   * its race name resolves: non-NULL, readable, not empty and NOT the engine's unknown-race
//     sentinel (`Unknown_Race`, case-insensitive, whole string). This is the correction the live run
//     demanded: the engine's placeholder rows carry `Unknown_Race`, which `FUN_007A0210` MISSES, so
//     `0xFF` reaches the per-player record - a row with it has no race identity and must be completed;
//   * its wide name is non-NULL, readable and non-empty.
// A row that fails either test is completed (both fields) when it is a writer target and its
// playerType is not 0. The name alone never triggers a write (see the README: the placeholder form
// "Easy Computer Player ?#N" has no pinnable literal in the image, so it is not matched on - it is
// replaced when the race says the row needs an identity, which is exactly the live shape).
bool ComputerSlotHasUsableRace(const char* race) {
    if (race == 0 || !Accessible((unsigned)(ULONG_PTR)race, 1u) || IsUnknownRace(race)) {
        return false;
    }
    char txt[kMaxLogText];
    AsciiBounded(race, txt, sizeof(txt));
    return MatchRuntime::ComputerSlotRaceHasAiPersonality(txt);
}

bool SlotHasIdentity(unsigned slotPtr, char** raceOut, wchar_t** wideOut) {
    char* race = (char*)RdPtr(slotPtr + kSlotRaceName);
    wchar_t* wide = (wchar_t*)RdPtr(slotPtr + kSlotWideName);
    if (raceOut) *raceOut = race;
    if (wideOut) *wideOut = wide;
    const bool hasRace = ComputerSlotHasUsableRace(race);
    const bool hasWide = (wide != 0) && Accessible((unsigned)(ULONG_PTR)wide, 2u) && wide[0] != L'\0';
    return hasRace && hasWide;
}

// ===========================================================================
// 8c. THE AI HERO-ID COMMIT - what the loading row draws (opt-in, default OFF)
// ===========================================================================
// The engine's own live roster: the type-7 heroPBG group's entry count, read through the engine's
// own accessor. A hollow or unreadable group is a NAMED refusal - never a guessed id space. The
// accessor's own entry bytes are re-read before it is called, so a differently built engine refuses
// instead of being called blind. (`g_aiRosterOverrideOn` is the self-test's seam: the host is not
// the engine, so it cannot call the engine's accessor at all - exactly like the writers' targets.)
//
// Validate the caller's output dword at entry and at each write decision.
// An invalid pointer refuses as aihero_out without a write.
bool RosterOutUsable(unsigned* out) {
    return out != 0 && Writable((unsigned)(ULONG_PTR)out, 4u);
}
// The value this helper will write through, taken where it is used. With the self-test seam off this
// is exactly `out`; with it on it is the seam's own value, which is how the self-test drives the
// "the out-parameter cannot be honoured" direction through the REAL handler.
unsigned* RosterOutAt(unsigned* out) {
    return g_aiRosterOutOverrideOn ? (unsigned*)(ULONG_PTR)g_aiRosterOutOverride : out;
}
void RosterOutRefuse(const char* where, unsigned* p) {
    ++g_aiRosterRefusals;
    g_aiRosterRefuse = kRejectAiOut;
    Log("SCN aihero_refuse guard=%s at=%s out=0x%08X (the roster count's out-parameter is not a "
        "writable dword: nothing written)", kRejectAiOut, where, (unsigned)(ULONG_PTR)p);
}

// The RAW read: it writes NO caller dword at all - it answers the count in `countOut` (this
// function's own local) or names the step that failed. Keeping it write-free is what lets the two
// wards below be the ONLY writes of this helper, so "nothing written" is a property of the code
// and not of a promise.
const char* RosterReadRaw(unsigned* countOut) {
    *countOut = 0u;
    if (g_aiRosterOverrideOn) {                          // the self-test's synthetic roster
        *countOut = g_aiRosterOverride;
        return (*countOut == 0u || *countOut > 64u) ? "seam_count" : "ok";
    }
    unsigned char body[6];
    for (unsigned i = 0; i < 6u; ++i) {
        if (!Accessible(kHeroGroupVa + i, 1u)) return "group_unreadable";
        body[i] = *(volatile unsigned char*)(ULONG_PTR)(kHeroGroupVa + i);
    }
    for (unsigned i = 0; i < 6u; ++i) if (body[i] != kHeroGroupBytes[i]) return "group_bytes";
    // Re-read the accessor's plain-ret byte before calling through the cdecl ABI;
    // a mismatch refuses without calling the accessor.
    if (!Accessible(kHeroGroupRetVa, 1u) ||
        *(volatile unsigned char*)(ULONG_PTR)kHeroGroupRetVa != kHeroGroupRetBytes[0])
        return "group_ret";
    // The accessor ends in plain ret, so use cdecl: the caller removes its arguments.
    unsigned (*getGroup)(int, int) = (unsigned (*)(int, int))(ULONG_PTR)kHeroGroupVa;
    const unsigned grp = getGroup(7, 0);
    if (grp == 0u || !Accessible(grp + kHeroGroupBeginOff, 8u)) return "group_null";
    const unsigned begin = Rd32(grp + kHeroGroupBeginOff);
    const unsigned end   = Rd32(grp + kHeroGroupEndOff);
    if (begin == 0u || end <= begin || kHeroStride == 0u) return "group_bounds";
    *countOut = (end - begin) / kHeroStride;
    // ONE count check for BOTH paths, so the seam cannot produce a roster the real read could not:
    // a zero or a garbage count is not an id space. Named `aihero_roster`, exactly as before.
    if (*countOut == 0u || *countOut > 64u) return "group_count";
    return "ok";
}

bool AiHeroRosterCount(unsigned* out) {
    // (1) ENTRY: refuse before the engine is called at all.
    if (!RosterOutUsable(out)) { RosterOutRefuse("entry", out); return false; }
    unsigned count = 0u;
    const char* why = RosterReadRaw(&count);
    if (lstrcmpA(why, "ok") != 0) {
        ++g_aiRosterRefusals;
        g_aiRosterRefuse = kRejectAiRoster;
        Log("SCN aihero_refuse guard=%s why=%s count=%u (the engine's hero group could not be read "
            "or its count is not a roster: nothing written - a wrong id space is never guessed)",
            kRejectAiRoster, why, count);
        return false;
    }
    // (2) THE DECISION POINT: the value the store uses, re-tested here.
    unsigned* const target = RosterOutAt(out);
    if (!RosterOutUsable(target)) { RosterOutRefuse("store", target); return false; }
    *target = count;
    return true;
}

// The engine's own match seed (GameInfo+0xD78), which its dispatcher stored right after `srand`.
unsigned AiHeroSeed(unsigned gi) {
    if (g_aiSeedOverrideOn) return g_aiSeedOverride;
    if (gi != 0u && Accessible(gi + kGiSeedOff, 4u)) return Rd32(gi + kGiSeedOff);
    return 0u;
}

// ONE ROW. Called from the slot loop for the two companion rows, AFTER the session-shape guard, so
// a refused session never reaches it. Writes exactly one dword and reads it back; every refusal
// writes nothing at all.
//
// THE SLOT'S OWN KIND IS CHECKED FIRST, BEFORE ANY WRITE IS DECIDED. A row that
// declares `OPEN` or `HUMAN` is not an AI companion this module may steer, a row whose declaration
// is unreadable is INERT, and a row that declares the ENGINE'S OWN ROLL may not also carry a pinned
// id: each refuses BY NAME and writes nothing, so "the slot behaves as its declaration says" is a
// property of this function rather than of the operator's discipline. A row with NO declaration is
// the legacy path byte for byte.
const char* AiKindBlocksId(unsigned k, const AiHeroChoice& c) {
    if (k > 1u) return "no_such_row";
    const AiKindChoice& kd = g_aiKind[k];
    if (!kd.seen) return 0;                       // ... no declaration: today's behaviour, untouched
    if (kd.value == kAiKindOpen || kd.value == kAiKindHuman) return kRejectAiKindSlot;
    if (kd.value == kAiKindInert) return kd.why ? kd.why : kAiKindWhyMalformed;
    // AI_RANDOM declares the engine's own roll: `none` / an absent key / `auto` are its own values,
    // and an EXPLICIT id is the contradiction. (The comparison is on the PARSED value's own space:
    // `none` and `auto` are the two sentinels above the roster's ids.)
    if (kd.value == kAiKindRandom && c.parsed && c.value <= kAiHeroMaxExplicit)
        return kRejectAiKindConflict;
    return 0;
}

// Declared OPEN or HUMAN rows keep their names and do not receive a steered
// hero id. Counted types are still needed to size records for the elements
// that the engine's race and name accessors may read.
const char* AiKindHoldsShape(unsigned idx) {
    const unsigned k = (idx >= 1u && idx <= kTargetCount) ? (idx - 1u) : 0xFFFFFFFFu;
    if (k == 0xFFFFFFFFu) return 0;               // no `ai<N>.kind` belongs to this row at all
    const AiKindChoice& kd = g_aiKind[k];
    if (!kd.seen) return 0;                       // ... undeclared: the row is NOT held, it is written
    if (kd.value == kAiKindOpen || kd.value == kAiKindHuman) return kRejectShapeKind;
    return 0;
}

// For a declared OPEN row, retain its name and fill a missing race from the
// host's actual race so the engine can resolve it. A HUMAN row retains both
// its own name and race. An unclassifiable row retains its race fail-closed.
bool AiKindHoldsRace(unsigned idx) {
    const unsigned k = (idx >= 1u && idx <= kTargetCount) ? (idx - 1u) : 0xFFFFFFFFu;
    if (k == 0xFFFFFFFFu) return true;            // no `ai<N>.kind` belongs to this row: keep its race
    const AiKindChoice& kd = g_aiKind[k];
    if (!kd.seen) return true;                    // ... undeclared: never consulted (the shape hold is
                                                  //     0 for such a row) and fail-closed if it were
    return kd.value != kAiKindOpen;               // <- THE ONE CONDITION: a declared `OPEN` row's race
}                                                 //    is completed; every other held row's is kept

// AI_RANDOM resolves one identity per slot before the loading row is built.
// The loading art and mission draw consume the same result; the lobby remains
// neutral for random selection.
bool AiKindDeclaresRoll(unsigned k) {
    return k <= 1u && g_aiKind[k].seen && g_aiKind[k].value == kAiKindRandom;
}
// Does THIS MODULE resolve slot `k`'s identity this run? ONE predicate for both ends - the commit
// and the arming of the seam - so "the row was resolved" and "the spawn is steered to it" cannot
// disagree about which rows are ours:
//   * a declaration that FORBIDS an id resolves nothing (and must not arm the seam either);
//   * a DECLARED ROLL resolves one identity of its own, and the operator's `ai<N>.hero` key is not
//     the question for it (`none`, an absent key and `auto` are all the same thing there; an
//     EXPLICIT id never gets this far - `AiKindBlocksId` refuses it as the contradiction it is);
//   * otherwise the operator's hero key decides.
bool AiRowResolves(unsigned k) {
    if (k > 1u) return false;
    const AiHeroChoice& c = g_aiHero[k];
    if (AiKindBlocksId(k, c) != 0) return false;
    if (AiKindDeclaresRoll(k)) return true;
    return c.parsed && c.value != kAiHeroNone && c.value != kAiHeroUnset;
}
// THE OTHER COMPANION'S IDENTITY, as far as it is KNOWN BEFORE the draw: what it already committed
// this run, or - if its own commit has not run yet - the id its store names explicitly. Knowing the
// CONFIGURED id before its commit is what keeps a declared roll from taking the hero an `AI_CUSTOM`
// slot is going to carry: the configured row must win, whatever the slot order.
unsigned AiHeroTakenByOther(unsigned k) {
    const unsigned o = (k == 0u) ? 1u : 0u;
    const AiHeroChoice& c = g_aiHero[o];
    const unsigned configured = (c.parsed && c.value <= kAiHeroMaxExplicit) ? c.value : kAiHeroUnset;
    return g_matchRuntime.TakenByOther(k, configured);
}
// The declaration's own name, for the commit's line: the four tokens the store spells, plus the two
// states a declaration can be in without naming a mode (`absent`, and an unreadable value's own
// refusal name). It renames nothing and decides nothing - it exists so a case log names the mode.
const char* AiKindName(unsigned k) {
    if (k > 1u) return "no_such_row";
    if (!g_aiKind[k].seen) return "absent";
    switch (g_aiKind[k].value) {
        case kAiKindOpen:   return "OPEN";
        case kAiKindHuman:  return "HUMAN";
        case kAiKindCustom: return "AI_CUSTOM";
        case kAiKindRandom: return "AI_RANDOM";
        default:            break;
    }
    return g_aiKind[k].why ? g_aiKind[k].why : "inert";
}

// Distinct companion slots/names may choose the same CUSTOM hero. Only the
// complete captured product tuple authorizes that choice; legacy rolls keep
// their default exclusion and duplicate-pair guards.
bool ProductCustomHeroPairMayRepeat(unsigned hero) {
    const char* why = 0;
    if (g_productSessionRequired != 1u || !g_matchRuntime.Captured() ||
        g_matchRuntime.Snapshot().phase != LSS_SESSION_FROZEN ||
        g_matchRuntime.Snapshot().start_kind != LSS_START_LOCAL ||
        g_matchRuntime.Snapshot().global_mode != LSS_MODE_AI ||
        g_matchRuntime.Snapshot().generation != g_matchRuntime.Generation() ||
        !ProductSnapshotValid(&g_matchRuntime.Snapshot(), &why)) return false;
    for (unsigned k = 0u; k < 2u; ++k) {
        if (g_matchRuntime.Snapshot().slots[k].kind != LSS_SLOT_AI_CUSTOM ||
            ProductHeroRosterIndex(g_matchRuntime.Snapshot().slots[k].hero) != hero ||
            !g_aiHero[k].parsed || g_aiHero[k].value != hero ||
            !g_aiKind[k].seen || g_aiKind[k].value != kAiKindCustom) return false;
    }
    return true;
}

void AiHeroCommitRow(unsigned idx, unsigned slot, unsigned gi) {
    const unsigned k = (idx >= 1u && idx <= kTargetCount) ? (idx - 1u) : 0xFFFFFFFFu;
    if (k == 0xFFFFFFFFu) return;
    if (!g_aiConfigLoaded) return;
    if (g_aiInstalls != 0u) return;                     // the setting refused at install time
    const AiHeroChoice& c = g_aiHero[k];
    // THE SLOT'S OWN DECLARATION, read BEFORE the `none` skip: a slot that DECLARED the roll
    // resolves an identity even when its `ai<N>.hero` key says nothing (`none`, or absent - which is
    // the compiled default and the shape the arming tool writes for such a slot). For every other
    // row the skip below is the compatibility contract, byte for byte.
    const bool declaresRoll = AiKindDeclaresRoll(k);
    if (c.seen) ++g_aiHeroSeen[k];
    if (g_aiKind[k].seen) ++g_aiKindSeen;
    if (!c.parsed) {
        // ... and a MALFORMED `ai<N>.hero` stays a refusal for a declared-roll slot too: a store line
        // this build cannot read is never silently ignored, whatever the row's mode.
        ++g_aiHeroRefusals;
        g_aiHeroRefuse = kRejectAiValue;
        Log("SCN aihero_refuse guard=%s slot=%u key=%s (the value is neither `none`, `auto` nor "
            "0..7; nothing written)", kRejectAiValue, idx, k == 0u ? kAiHeroKey1 : kAiHeroKey2);
        return;
    }
    if (c.value == kAiHeroNone && !declaresRoll) {
        ++g_aiHeroNoneSkips;
        return;                                          // the compiled default: no write at all
    }
    // ... and THE SLOT'S OWN DECLARATION, before a write is even considered: it is the one rule that
    // can forbid a committable id outright, and it is reported with its OWN counter and its OWN name
    // so a case log can tell it apart from every value-level refusal above.
    {
        const char* kindWhy = AiKindBlocksId(k, c);
        if (kindWhy) {
            ++g_aiKindRefusals;
            ++g_aiKindSkips;
            g_aiKindRefuse = kindWhy;
            Log("SCN aihero_refuse guard=%s slot=%u kind=%s kind_src=%s key=%s (the slot's own "
                "`ai<N>.kind` declaration carries no concrete hero id this module may write; "
                "nothing written)", kindWhy, idx,
                g_aiKind[k].seen ? "declared" : "absent", g_aiKind[k].src,
                k == 0u ? kAiHeroKey1 : kAiHeroKey2);
            return;
        }
    }
    // A legacy duplicate pair refuses before either write. A coherent product
    // CUSTOM tuple may explicitly select the same hero for two distinct slots.
    // Otherwise this row refuses BEFORE writing anything - so a pair that cannot be honoured
    // leaves BOTH rows exactly as they were instead of committing one and refusing the second. (A
    // misconfigured pair whose FIRST row cannot even be resolved is refused as that other reason: this
    // check only decides the case where both ids would otherwise be committable.)
    const unsigned otherK = (k == 0u) ? 1u : 0u;
    if (c.value <= kAiHeroMaxExplicit && g_aiHero[otherK].parsed &&
        g_aiHero[otherK].value == c.value && !ProductCustomHeroPairMayRepeat(c.value)) {
        ++g_aiHeroRefusals;
        g_aiHeroRefuse = kRejectAiDup;
        Log("SCN aihero_refuse guard=%s slot=%u id=%u (both companions are configured with the "
            "same hero id; nothing written)", kRejectAiDup, idx, c.value);
        return;
    }
    // The engine's own live roster, read once, BEFORE anything is decided: it is the id space, and
    // the log's own record of it is what names the id the run commits.
    unsigned count = 0u;
    if (!g_matchRuntime.RosterRead()) {
        g_matchRuntime.MarkRosterRead();
        if (AiHeroRosterCount(&count)) {
            g_matchRuntime.SetRoster(count);
            Log("SCN aihero_roster group=0x%08X stride=0x%X count=%u (the engine's own live type-7 "
                "heroPBG group; an explicit id outside it is refused)", kHeroGroupVa, kHeroStride,
                count);
        } else {
            g_matchRuntime.SetRoster(0u);
            Log("SCN aihero_roster group=0x%08X UNREADABLE (nothing can be committed against an "
                "unverified roster)", kHeroGroupVa);
        }
    }
    count = g_matchRuntime.Roster();
    if (count == 0u) {
        ++g_aiHeroRefusals;
        // Preserve the roster read's specific refusal; use aihero_roster only when
        // no more specific reason is available.
        g_aiHeroRefuse = (lstrcmpA(g_aiRosterRefuse, "none") != 0) ? g_aiRosterRefuse : kRejectAiRoster;
        Log("SCN aihero_refuse guard=%s slot=%u (the engine's hero group could not be read; nothing "
            "written - a wrong id space is never guessed)", g_aiHeroRefuse, idx);
        return;
    }
    if (!Accessible(slot + kSlotHeroId, 4u)) {
        ++g_aiHeroRefusals;
        g_aiHeroRefuse = kRejectAiRoster;
        Log("SCN aihero_refuse guard=%s slot=%u (the hero-id field is not readable; nothing written)",
            kRejectAiRoster, idx);
        return;
    }
    if (!g_matchRuntime.SeedRead()) {
        g_matchRuntime.MarkSeedRead();
        g_matchRuntime.SetSeed(AiHeroSeed(gi));
        Log("SCN aihero_seed gi=0x%08X seed=0x%08X source=%s (the engine's own match seed, for the "
            "`auto` draw)", gi, g_matchRuntime.Seed(), g_aiSeedOverrideOn ? "test" : "gi+d78");
    }
    const bool twoHumanOpenAi = g_productSessionRequired != 0u &&
        g_matchRuntime.Captured() &&
        g_matchRuntime.Snapshot().global_mode == LSS_MODE_AI &&
        g_matchRuntime.Snapshot().slots[0].kind == LSS_SLOT_HUMAN;
    const unsigned drawKey = twoHumanOpenAi ? idx : slot;
    const MatchRuntime::Selection selection = g_matchRuntime.Select(
        k, c.value, declaresRoll, c.value == kAiHeroAuto, drawKey, AiHeroTakenByOther(k));
    const unsigned hero = selection.hero;
    const char* valueSrc = "explicit";
    if (selection.source == MatchRuntime::Reused) {
        valueSrc = "resolved";
        ++g_aiHeroResolvedRepeats;
    } else if (selection.source == MatchRuntime::Random) {
        valueSrc = "random";
        ++g_aiHeroRandomDraws;
        if (hero >= count) {
            ++g_aiHeroRefusals;
            g_aiHeroRefuse = kRejectAiRange;
            Log("SCN aihero_refuse guard=%s slot=%u id=%u roster=%u (the declared roll left the live "
                "roster; nothing written)", kRejectAiRange, idx, hero, count);
            return;
        }
    } else if (selection.source == MatchRuntime::Auto) {
        valueSrc = "auto";
        ++g_aiHeroAutoDraws;
    } else if (hero >= count) {
        ++g_aiHeroRefusals;
        g_aiHeroRefuse = kRejectAiRange;
        Log("SCN aihero_refuse guard=%s slot=%u id=%u roster=%u (the live engine roster has no such "
            "index; nothing written)", kRejectAiRange, idx, hero, count);
        return;
    }
    // The live counterpart of the configured-pair rule above. The declared roll
    // excludes that id by construction (`AiHeroDrawExcluding`), so this guard can only fire for a
    // configured pair or a re-run - and it refuses by name rather than showing one hero twice.
    const unsigned frozenValidity = g_matchRuntime.Captured() ? g_matchRuntime.Snapshot().validity : 0u;
    const unsigned allowed = LssRandomHeroAccessMaskV1(&g_matchRuntime.Snapshot());
    const bool onlyPlayableRoll = (frozenValidity & LSS_SNAPSHOT_RANDOM_HERO_ACCESS_KNOWN) &&
        (declaresRoll || AiKindDeclaresRoll(otherK)) && hero < kHeroTableCount && allowed == (1u << hero);
    if (g_matchRuntime.Resolved(otherK) == hero && !ProductCustomHeroPairMayRepeat(hero) && !onlyPlayableRoll) {
        ++g_aiHeroRefusals;
        g_aiHeroRefuse = kRejectAiDup;
        Log("SCN aihero_refuse guard=%s slot=%u id=%u (the other companion already carries it; "
            "nothing written)", kRejectAiDup, idx, hero);
        return;
    }
    const unsigned before = Rd32(slot + kSlotHeroId);
    *(volatile unsigned*)(ULONG_PTR)(slot + kSlotHeroId) = hero;
    const unsigned after = Rd32(slot + kSlotHeroId);
    if (after != hero) {
        ++g_aiHeroRefusals;
        g_aiHeroRefuse = kRejectAiBack;
        Log("SCN aihero_refuse guard=%s slot=%u want=%u got=%u (the commit did not read back; the "
            "previous value was 0x%08X)", kRejectAiBack, idx, hero, after, before);
        return;
    }
    g_matchRuntime.Commit(k, hero);
    ++g_aiHeroWrites;
    if (!g_aiHeroLogged) {
        g_aiHeroLogged = true;
        // ONE line, and the fields a case reads: the SLOT, its declared mode, the value's source
        // (`random` = the declared roll, `auto` = the key's own draw, `explicit` = a pinned id), the
        // dword before and after, and the id space it was resolved inside. `slot+0x1C` is the
        // LOADING row's own field AND the id the spawn seam answers this slot's draw with, so this
        // line is the loading half of the pair the live case reads.
        Log("SCN aihero slot=%u kind=%s key=%s value=%s before=0x%08X id=%u roster=%u seed=0x%08X "
            "readback=%u (slot+0x1C: the loading row's hero id, and the id the spawn answers)",
            idx, AiKindName(k), k == 0u ? kAiHeroKey1 : kAiHeroKey2, valueSrc, before, hero, count,
            g_matchRuntime.Seed(), after);
    }
}

const wchar_t* CompanionNameForRow(unsigned idx, bool twoHumanOpenAi) {
    if (twoHumanOpenAi && idx == 2u) {
        unsigned origAiSlot = 1u;
#if defined(LSS_UNIFIED_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease openLease;
        unsigned queriedSlot = 0xFFFFFFFFu;
        if (openLease.available() && openLease.providers().query_open_orig_ai_slot &&
            openLease.providers().query_open_orig_ai_slot(&queriedSlot) == 1 &&
            queriedSlot <= 1u) {
            origAiSlot = queriedSlot;
        }
#endif
        return kCompanion[origAiSlot];
    }
    return CompanionName(idx);
}

// The hook body. It runs on the engine thread, inside the sync's entry, before its slot loop.
void Complete(unsigned gi) {
    LssSessionStateV1 productState;
    if (g_productSessionRequired != 0u) {
        const char* productReason = 0;
        if (!ProductSnapshotForSimulation(&productState, &productReason)) {
            ++g_productSessionHeld;
            if (g_productSessionHeld <= 8u || (g_productSessionHeld % 2000u) == 0u)
                Log("SCN product_hold reason=%s (no simulation writes; native route remains available)",
                    productReason ? productReason : "unknown");
            return;
        }
        // SOLO's two OPEN declarations govern the hero party. They do not remove the mission's
        // seven computer roles from the eight-row GameInfo; the row loop below completes those
        // roles while each declared OPEN row keeps its own identity fields.
    }
    if (g_inHandler != 0) { RuntimeRefuse("reentry", 0xFFFFFFFFu); return; }
    g_inHandler = 1;

    if (gi == 0u) { RuntimeRefuse("gi_null", 0xFFFFFFFFu); g_inHandler = 0; return; }
    if (!Accessible(gi + kGiSlotsPtr, 8u)) {
        RuntimeRefuse("gi_unreadable", 0xFFFFFFFFu); g_inHandler = 0; return;
    }
    const unsigned base = Rd32(gi + kGiSlotsPtr);
    const unsigned count = Rd32(gi + kGiSlotCount);
    if (base == 0u) { RuntimeRefuse("slot_base_null", 0xFFFFFFFFu); g_inHandler = 0; return; }
    if (count < kMinSlots || count > kMaxSlots) {
        Log("SCN runtime_refuse guard=slot_count count=%u (nothing written)", count);
        ++g_runtimeRefusals; g_runtimeRefuse = "slot_count"; g_inHandler = 0; return;
    }
    if (!Accessible(base, count * kSlotStride)) {
        RuntimeRefuse("slot_table_unreadable", 0xFFFFFFFFu); g_inHandler = 0; return;
    }

    const bool twoHumanOpenAi = g_productSessionRequired != 0u &&
        g_matchRuntime.Captured() &&
        g_matchRuntime.Snapshot().global_mode == LSS_MODE_AI &&
        g_matchRuntime.Snapshot().slots[0].kind == LSS_SLOT_HUMAN;

    // The SOURCE of the race name: slot 0 (local human type 0, or remote host type 3 on Guest).
    const unsigned human = base + 0u * kSlotStride;
    const unsigned humanType = Rd32(human + kSlotType);
    if (humanType != kTypeHumanLocal && !(twoHumanOpenAi && humanType == kTypeHumanRemote)) {
        Log("SCN runtime_refuse guard=human_not_slot0 type=%u (nothing written)", humanType);
        ++g_runtimeRefusals; g_runtimeRefuse = "human_not_slot0"; g_inHandler = 0; return;
    }
    char* race0 = (char*)RdPtr(human + kSlotRaceName);
    if (race0 == 0 || !Accessible((unsigned)(ULONG_PTR)race0, 1u) || race0[0] == '\0') {
        RuntimeRefuse("human_race_empty", 0u); g_inHandler = 0; return;
    }
    // The human source race must resolve; refuse the engine's sentinel rather
    // than copying an unresolvable race to companion rows.
    if (IsUnknownRace(race0)) {
        RuntimeRefuse("human_race_unknown", 0u); g_inHandler = 0; return;
    }
    unsigned raceLen = 0;
    while (raceLen < kMaxRaceNameLen && Accessible((unsigned)(ULONG_PTR)race0 + raceLen, 1u) &&
           race0[raceLen] != '\0') ++raceLen;
    if (raceLen == 0u || raceLen >= kMaxRaceNameLen) {
        RuntimeRefuse("human_race_unreadable", 0u); g_inHandler = 0; return;
    }
    if (!g_humanSourceLogged) {
        char txt[kMaxLogText];
        AsciiBounded(race0, txt, sizeof(txt));
        Log("SCN source slot=0 type=0 race=\"%s\" len=%u ptr=0x%08X", txt, raceLen,
            (unsigned)(ULONG_PTR)race0);
        g_humanSourceLogged = true;
    }
    char race0Txt[kMaxLogText];
    AsciiBounded(race0, race0Txt, sizeof(race0Txt));
    // Preserve the human race0 pointer when it already has AI personality scripts
    // (existing self-tests assert pointer/text consistency), falling back for tau.
    const char* const computerRace = MatchRuntime::ComputerSlotRaceHasAiPersonality(race0Txt)
        ? race0
        : MatchRuntime::kComputerSlotFallbackRace;
    if (computerRace != race0) {
        g_computerRaceFallbackUsed = true;
    }

    // ---- the census: what the engine can actually ask about, read-only, once per session ---------
    // The two accessors (`FUN_0079FF60` race id, `FUN_0079FF20` wide name) answer by player id ->
    // element -> RECORD INDEX, while the engine's sync loop assigns one record per ROW. These numbers
    // decide whether completing rows is enough or whether a per-record completion is required, so they
    // are measured rather than assumed. Nothing is written here.
    if (!g_censusLogged) {
        g_censusLogged = true;
        g_lastSlotCount = count;
        const unsigned handle = Accessible(g_gmHandleVa, 4u) ? Rd32(g_gmHandleVa) : 0u;
        const unsigned gm = (handle != 0u && Accessible(handle + kGmPtrOff, 4u))
                                ? Rd32(handle + kGmPtrOff) : 0u;
        unsigned recFirst = 0u, recCount = 0u, recCap = 0u;
        unsigned elFirst = 0u, elCount = 0u, elCap = 0u;
        if (gm != 0u && Accessible(gm, 0x340u)) {
            recFirst = Rd32(gm + kRecordsFirstOff);
            recCount = Rd32(gm + kRecordsCountOff);
            recCap   = Rd32(gm + kRecordsCapOff);
            elFirst  = Rd32(gm + kElementsFirstOff);
            elCount  = Rd32(gm + kElementsCountOff);
            elCap    = Rd32(gm + kElementsCapOff);
        }
        Log("SCN census slots=%u handle=0x%08X gm=0x%08X records_first=0x%08X records_count=%u "
            "records_cap=%u elements_first=0x%08X elements_count=%u elements_cap=%u",
            count, handle, gm, recFirst, recCount, recCap, elFirst, elCount, elCap);
        if (elFirst != 0u && elCount != 0u && elCount <= kCensusMax &&
            Accessible(elFirst, elCount * kElementStride)) {
            for (unsigned e = 0; e < elCount; ++e) {
                const unsigned el = elFirst + e * kElementStride;
                Log("SCN census element=%u record_index=%u player_id=0x%08X third=0x%08X", e,
                    Rd32(el), Rd32(el + 4u), Rd32(el + 8u));
            }
        }
    }

    // Walk the validated table count and skip type-0 human rows. The per-row
    // census is read-only and records raw fields without assuming team ownership.
    if (!g_rowCensusLogged) {
        g_rowCensusLogged = true;
        const unsigned humanType0 = Rd32(base + kSlotType);
        for (unsigned r = 0; r < count; ++r) {
            const unsigned slot = base + r * kSlotStride;
            const unsigned type = Rd32(slot + kSlotType);
            char* race = (char*)RdPtr(slot + kSlotRaceName);
            wchar_t* wide = (wchar_t*)RdPtr(slot + kSlotWideName);
            char rtxt[kMaxLogText], wtxt[kMaxLogText];
            rtxt[0] = '\0'; wtxt[0] = '\0';
            if (race != 0 && Accessible((unsigned)(ULONG_PTR)race, 1u)) AsciiBounded(race, rtxt, sizeof(rtxt));
            if (wide != 0 && Accessible((unsigned)(ULONG_PTR)wide, 2u)) WideToAscii(wide, wtxt, sizeof(wtxt));
            Log("SCN row slot=%u type=%u human_type=%u d1c=0x%08X d28=0x%08X d60=0x%08X d64=0x%08X "
                "race=\"%s\" name=\"%s\"%s", r, type, humanType0, Rd32(slot + 0x1Cu),
                Rd32(slot + 0x28u), Rd32(slot + 0x60u), Rd32(slot + 0x64u), rtxt, wtxt,
                (r < kPartyRowBound && type != 0u) ? " (in the completed range)" : "");
        }
    }

    // ---- THE VANILLA SHAPE: rows 1..min(count,8)-1 become COUNTED computers ----------------------
    // Every row that is not a human row (type 0/3) becomes a HOST computer (type 1 - the builder's own
    // host value at `0x004466D1`) with a resolvable race name and a non-empty wide name. A row that
    // already carries a usable type AND both names is left byte-for-byte alone (the inertness case), and
    // row 0 plus any other human row is never written. The bound is the table's own count; a table with
    // fewer than eight rows is refused by name rather than overrun.
    if (count < kVanillaRows) {
        Log("SCN runtime_refuse guard=row_count count=%u want=%u (nothing written)", count,
            kVanillaRows);
        ++g_runtimeRefusals; g_runtimeRefuse = "row_count"; g_inHandler = 0; return;
    }

    // ---- THE SESSION-SHAPE GUARD (section 8b; safety, ON by default) ----------------------------
    // ONE allow-list, evaluated immediately before the first row write: unless the gate's own member
    // count is exactly 1 AND the persistent session table's count is exactly 0 - the two measured
    // values of the local single-human shape - the loop below does not run at all. A refusal writes
    // nothing, calls no engine function and leaves every counter of the module's own work alone
    // (`g_rows` stays 0, so the record completion is inert too). It is NOT a feature switch: there is
    // no config key and it cannot be turned off, because it is what keeps a matchmade session
    // (`type == 4` rows) out of this loop.
    {
        unsigned actualHumanRows = 0u;
        for (unsigned r = 0u; r < count && r < kVanillaRows; ++r) {
            const unsigned t = Rd32(base + r * kSlotStride + kSlotType);
            if (t == kTypeHumanLocal || t == kTypeHumanRemote) ++actualHumanRows;
        }
        ShapeReport shape;
        const int shapeCode = SessionShapeForMatch(&shape, twoHumanOpenAi, actualHumanRows);
        if (shapeCode != kShapeOk) {
            ++g_shapeHeld;
            g_runtimeRefuse = ShapeCodeName(shapeCode);
            ++g_runtimeRefusals;
            if (g_shapeHeld <= 20u) {
                Log("SCN runtime_refuse guard=%s member_known=%u members=%u session=0x%08X "
                    "session_read=%u session_count=%u session_base=0x%08X (nothing written: the "
                    "session is not the measured local shape)",
                    ShapeCodeName(shapeCode), shape.memberKnown ? 1u : 0u, shape.memberCount,
                    shape.session, shape.sessionRead ? 1u : 0u, shape.sessionCount, shape.sessionBase);
            }
            g_inHandler = 0;
            return;
        }
    }
    for (unsigned idx = 1u; idx < count && idx < kVanillaRows; ++idx) {
        const unsigned slot = base + idx * kSlotStride;
        const unsigned typeWas = Rd32(slot + kSlotType);
        if (typeWas == kTypeHumanLocal || typeWas == kTypeHumanRemote) {
            ++g_humanSkips;
            if (!g_inertLogged[idx]) {
                g_inertLogged[idx] = true;
                Log("SCN shape skip_human_row slot=%u type=%u (never written)", idx, typeWas);
            }
            continue;
        }
        char* race = 0;
        wchar_t* wide = 0;
        const bool hadIdentity = SlotHasIdentity(slot, &race, &wide);
        const bool hadUsableType = (typeWas == kTypeComputerHost || typeWas == kTypeComputerClient);
        const bool needType = !hadUsableType;
        const bool needNames = !hadIdentity;
        // THE SLOT'S OWN DECLARATION DECIDES THE ROW'S IDENTITY. A row whose `ai<N>.kind`
        // says `OPEN` or `HUMAN` is not a row this module may NAME: the engine's own wide name is
        // KEPT (nothing written there) and the hold is reported under its own name. The TYPE is a
        // different matter and is completed exactly as below - see `AiKindHoldsShape`.
        // ... AND THE RACE IS A THIRD, SEPARATE HALF FOR EXACTLY ONE DECLARATION. A declared
        // `OPEN` row's race IS completed - from the host's own source, the value this module already
        // writes on every undeclared row - because a held race is not an empty seat but the engine's
        // race-less participant and the fault that follows it; a declared `HUMAN` row keeps its race,
        // because that race is its real occupant's own selection. See `AiKindHoldsRace`.
        const char* shapeHold = AiKindHoldsShape(idx);
        const bool raceHeld = (shapeHold != 0) && AiKindHoldsRace(idx);
        const bool needNameWrite = needNames && (shapeHold == 0);
        // The row's OWN race, re-tested like `SlotHasIdentity`: missing, unknown, or lacking AI
        // personality (e.g. "tau") is completed on non-HUMAN rows so AIPlayer creation never faults.
        const bool hadRace = ComputerSlotHasUsableRace(race);
        // THE RACE HALF: byte for byte what it always was on every row this module writes (it follows
        // `needNameWrite`), and on a HELD row it is the one declaration `AiKindHoldsRace` opens - and
        // even there only when the row really has no race to keep.
        const bool needRaceWrite = needNameWrite || (!raceHeld && !hadRace);
        if (raceHeld && !g_shapeKindLogged[idx]) {
            g_shapeKindLogged[idx] = true;
            const unsigned kk = idx - 1u;
            char heldW[kMaxLogText], heldR[kMaxLogText];
            heldW[0] = '\0'; heldR[0] = '\0';
            if (wide != 0 && Accessible((unsigned)(ULONG_PTR)wide, 2u)) WideToAscii(wide, heldW, sizeof(heldW));
            if (race != 0 && Accessible((unsigned)(ULONG_PTR)race, 1u)) AsciiBounded(race, heldR, sizeof(heldR));
            Log("SCN shape_refuse guard=%s slot=%u type_was=%u need_type=%u need_names=%u kind=%s "
                "key=%s kept_race=\"%s\" kept_name=\"%s\" (the slot declares a REAL PLAYER's place: "
                "NO race and NO name are written, the engine's own values stay - its occupant's race "
                "is that player's own selection, so completing it from this module's source would "
                "invent an identity; the type dword is completed as before)",
                shapeHold, idx, typeWas, needType ? 1u : 0u, needNames ? 1u : 0u,
                (kk <= 1u) ? AiKindName(kk) : "none",
                (kk == 0u) ? kAiKindKey1 : ((kk == 1u) ? kAiKindKey2 : "(no kind key)"),
                heldR, heldW);
        }
        if (shapeHold != 0) {
            ++g_shapeKindSkips;
            g_shapeKindRefuse = shapeHold;
        }
        if (!needType && !needNames) {
            if (!g_inertLogged[idx]) {
                g_inertLogged[idx] = true;
                char wtxt[kMaxLogText], rtxt[kMaxLogText];
                WideToAscii(wide, wtxt, sizeof(wtxt));
                AsciiBounded(race, rtxt, sizeof(rtxt));
                Log("SCN shape inert slot=%u type=%u race=\"%s\" name=\"%s\" (nothing written)", idx,
                    typeWas, rtxt, wtxt);
            }
            ++g_inertSkips;
            if (idx < kPartyRowBound && !raceHeld && g_computerRaceRecordIndex == 0xFFFFFFFFu) {
                g_computerRaceRecordIndex = idx;
            }
            AiHeroCommitRow(idx, slot, gi);      // section 8c: independent of the row completion
            continue;
        }
        const bool productMatch = g_productSessionRequired != 0u && g_matchRuntime.Captured();
        const unsigned slotWrites = productMatch ? g_productSlotWrites[idx] : g_slotWrites[idx];
        const unsigned rows = productMatch ? g_productRows : g_rows;
        if (slotWrites >= kMaxRowsPerSlot || rows >= kMaxRowsTotal) {
            if (!g_capLogged) {
                Log("SCN runtime_refuse guard=write_cap slot=%u writes=%u total=%u", idx,
                    slotWrites, rows);
                g_capLogged = true;
            }
            ++g_runtimeRefusals; g_runtimeRefuse = "write_cap";
            continue;
        }

        // Write only missing type or identity fields; preserve an already usable row.
        const unsigned typeNow = needType ? kTypeComputerHost : typeWas;
        if (needType) {
            *(volatile unsigned*)(ULONG_PTR)(slot + kSlotType) = typeNow;
            ++g_typeWrites;
        }
        // `wrote_race` is printed BESIDE `write_names` because the two are no longer the same question
        //: a declared `OPEN` row writes the first and holds the second, and a case log that
        // could not tell them apart could not say which one happened.
        const wchar_t* const companionWideName = CompanionNameForRow(idx, twoHumanOpenAi);
        Log("SCN shape write_begin slot=%u type_was=%u type_now=%u need_type=%u need_names=%u "
            "wrote_race=%u write_names=%u held_by=%s race_ptr=0x%08X wide_ptr=0x%08X", idx, typeWas,
            typeNow, needType ? 1u : 0u, needNames ? 1u : 0u, needRaceWrite ? 1u : 0u,
            needNameWrite ? 1u : 0u, (shapeHold != 0) ? shapeHold : "none",
            (unsigned)(ULONG_PTR)race, (unsigned)(ULONG_PTR)wide);
        if (needRaceWrite) {
            scn_call_narrow(computerRace, (void*)(slot + kSlotRaceName), g_narrowTarget);
        }
        if (needNameWrite) {
            scn_call_wide(companionWideName, (void*)(slot + kSlotWideName), g_wideTarget);
        }
        // Count a held-name row as completed only if another field was written.
        if (needType || needRaceWrite || needNameWrite) {
            ++g_slotWrites[idx];
            ++g_rows;
            if (productMatch) {
                ++g_productSlotWrites[idx];
                ++g_productRows;
            }
        }

        // READ-BACK: the type dword, and whichever of the two identity fields were written.
        const unsigned typeBack = Rd32(slot + kSlotType);
        char* rbRace = (char*)RdPtr(slot + kSlotRaceName);
        wchar_t* rbWide = (wchar_t*)RdPtr(slot + kSlotWideName);
        const bool raceOk = !needRaceWrite || ((rbRace != 0) &&
                            Accessible((unsigned)(ULONG_PTR)rbRace, 1u) &&
                            lstrcmpA(rbRace, computerRace) == 0);
        char wtxt[kMaxLogText], gotwtxt[kMaxLogText];
        WideToAscii(companionWideName, wtxt, sizeof(wtxt));
        WideToAscii(rbWide, gotwtxt, sizeof(gotwtxt));
        const bool nameOk = !needNameWrite || ((rbWide != 0) &&
                            Accessible((unsigned)(ULONG_PTR)rbWide, 2u) &&
                            lstrcmpW(rbWide, companionWideName) == 0);
        const bool typeOk = (typeBack == typeNow);
        // ... AND THE HELD ROW IS READ BACK TOO. What it holds is its NAME - and, for a
        // declared `HUMAN` row, its race as well. Each half is verified by the claim it actually made
        //: the half that was WRITTEN is read back against the source, the half that was HELD
        // against the pointers `SlotHasIdentity` read BEFORE the write decision, and a disagreement
        // refuses under its OWN name - so what this row promises is a measurement of the slot table
        // rather than a statement about which branch ran. A row with no declaration
        // (`shapeHold == 0`) never reaches the comparison: it is the writing branch's own, and
        // `raceOk`/`nameOk` above are its read-back.
        const bool held = (shapeHold != 0) && !needNameWrite;
        const bool heldOk = !held || (rbWide == wide && (needRaceWrite ? raceOk : (rbRace == race)));
        Log("SCN shape row=%u type_was=%u type_now=%u rb_type=%u race=\"%s\" rb_race=%u name=\"%s\" "
            "rb_name=%u kept_ok=%u", idx, typeWas, typeNow, typeOk ? 1u : 0u,
            needRaceWrite ? (raceOk ? "<-source" : "MISMATCH")
                          : ((shapeHold != 0) ? "<-held-by-kind" : "<-kept"),
            needRaceWrite ? (raceOk ? 1u : 0u) : 0u,
            gotwtxt, needNameWrite ? (nameOk ? 1u : 0u) : 0u, heldOk ? 1u : 0u);
        if (!heldOk) {
            Log("SCN runtime_refuse guard=%s slot=%u rb_race_ptr=0x%08X was=0x%08X rb_wide_ptr=0x%08X "
                "was=0x%08X (the row's own declaration held it and the completion MOVED it)",
                kRejectShapeKept, idx, (unsigned)(ULONG_PTR)rbRace, (unsigned)(ULONG_PTR)race,
                (unsigned)(ULONG_PTR)rbWide, (unsigned)(ULONG_PTR)wide);
            ++g_shapeKindMoved;
            ++g_runtimeRefusals; g_runtimeRefuse = kRejectShapeKept;
        }
        if (!typeOk || !raceOk || !nameOk) {
            Log("SCN runtime_refuse guard=slot_readback slot=%u type_ok=%u race_ok=%u name_ok=%u", idx,
                typeOk ? 1u : 0u, raceOk ? 1u : 0u, nameOk ? 1u : 0u);
            ++g_runtimeRefusals; g_runtimeRefuse = "slot_readback";
        } else if (idx < kPartyRowBound && !raceHeld && g_computerRaceRecordIndex == 0xFFFFFFFFu) {
            g_computerRaceRecordIndex = idx;
        }
        // THE AI HERO-ID COMMIT (section 8c). It runs AFTER the session-shape guard (which returned
        // already if the session is not the measured local shape) and after this row's own completion,
        // writes exactly one dword, and is independent of whether the row needed completing.
        AiHeroCommitRow(idx, slot, gi);
    }
    // The shape summary, computed with the ENGINE'S OWN arithmetic (`0x00420194`:
    // Humans = hist[0]+hist[3], Computers = hist[1]+hist[4]) over the rows just read back.
    if (!g_shapeLogged) {
        g_shapeLogged = true;
        unsigned humans = 0, computers = 0, other = 0;
        for (unsigned r = 0; r < count && r < kVanillaRows; ++r) {
            const unsigned t = Rd32(base + r * kSlotStride + kSlotType);
            if (t == kTypeHumanLocal || t == kTypeHumanRemote) ++humans;
            else if (t == kTypeComputerHost || t == kTypeComputerClient) ++computers;
            else ++other;
        }
        Log("SCN shape summary rows=%u humans=%u computers=%u other=%u (engine arithmetic: "
            "Humans=hist[0]+hist[3], Computers=hist[1]+hist[4])", count, humans, computers, other);
    }
    g_inHandler = 0;
}

// The per-player name handler supplies the matching slot name when the native
// Player name is empty. The engine's setter applies the returned name.
// Read Player::GetID at +0x08, resolve GameInfo as *(0x01335A78)+0x118,
// and scan its bounded slot array for the matching id at slot+0x9C.
// Each read is guarded. Return the engine-owned slot+0x04 string, or the
// module's constant on refusal; the native setter copies the returned string.
// THE GUARD NAMES (each one is `src=const guard=<name> reason="..."` in the log line, each has its
// own counter, and the summary prints all of them):
//   player_null, player_unreadable, player_vtable, player_id_unreadable,
//   gi_unreadable, slot_table_unreadable, slot_table_bounds, slot_not_found, name_unreadable
const char* kGuardPlayerNull   = "player_null";        // no Player pointer arrived
const char* kGuardPlayerUnread = "player_unreadable";  // the Player prefix or the GI global is not readable
const char* kGuardPlayerVtbl   = "player_vtable";      // [Player] is not the analysed kPlayerVtblVa
const char* kGuardPlayerId     = "player_id_unreadable";// the id slot inside the Player
const char* kGuardGi           = "gi_unreadable";      // the GameInfo container / GameInfo is not readable
const char* kGuardSlotTable    = "slot_table_unreadable"; // the slot table (or a slot inside it) is not readable
const char* kGuardSlotBounds   = "slot_table_bounds";  // a count/slot that cannot be walked safely
const char* kGuardSlotMissing  = "slot_not_found";     // no slot carries this player's id
const char* kGuardNameUnread   = "name_unreadable";    // the slot's own wide name is NULL/empty/unreadable
const char* kNameSrcSlot       = "slot";               // a guard's own safe id for "no guard fired"
const char* kNameSrcConst      = "const";              // ... and for "the constant answered"

struct NameResolve {
    const wchar_t* ptr;          // what the site must put in EAX
    unsigned player, id, slot;   // what was asked and found
    const char* src;             // kNameSrcSlot | kNameSrcConst
    const char* guard;           // the guard name when src == const, else kNameSrcSlot
    const char* reason;          // a short human reason for the log line
};

unsigned g_nameSrcSlot      = 0u;    // answers that came from the player's own slot
unsigned g_nameSrcConst     = 0u;    // answers that fell back to the module's constant
unsigned g_nameFallbacks    = 0u;    // ... of which at least one guard refused
unsigned g_nameAttempts     = 0u;
// What the name stub handed the handler (the executed-stub self-test reads it back, exactly as
// `g_lastGi` does for site 1). A stub that pushes the wrong operand - `[ebx+0x24]` instead of EBX -
// shows up here as 0 before the handler is even asked anything.
unsigned volatile g_lastNamePlayer = 0u;
// The GameInfo container global the handler reads. In the game this is `kGiGlobalVa = 0x01335A78`;
// the SELF-TEST maps a block at that same address when the host leaves it free, and at a fallback
// address when it does not Р Р†Р вЂљРІР‚Сњ and `g_nameGiAddr` is then the address the resolver reads, so the
// fixture and the handler can never disagree about which address the engine's global is.
// It was briefly a movable test seam with a stand-in block behind it, and that was measured to be
// worse than useless in this host: the self-test read the block correctly while the handler read
// zeros from the same address in the same call, and a read right after the call returned the written
// value again. The address is a CONSTANT the fixture maps, not a variable anything moves.
unsigned g_nameGiAddr = kGiGlobalVa;
unsigned NameGiGlobalAddr() { return g_nameGiAddr; }
unsigned g_nameCounts[9]    = { 0u };  // one counter per guard name above, in that order
unsigned g_nameIdSeen[16]   = { 0u };  // the distinct ids a caller had already logged them all
unsigned g_nameIdCount      = 0u;
bool     g_nameSrcLogged    = false;   // the first slot answer is always logged
bool     g_nameFailLogged   = false;   // ... and so is the first refusal
char     g_nameLastGuard[32] = { '\0' };// the last guard that refused, so a repeat is one line
unsigned g_nameLineCap      = 24u;     // a hard bound on how many name lines this module may write
unsigned g_nameLinesWritten = 0u;

unsigned NameGuardIndex(const char* guard) {
    if (lstrcmpA(guard, kGuardPlayerNull) == 0) return 0u;
    if (lstrcmpA(guard, kGuardPlayerUnread) == 0) return 1u;
    if (lstrcmpA(guard, kGuardPlayerVtbl) == 0) return 2u;
    if (lstrcmpA(guard, kGuardPlayerId) == 0) return 3u;
    if (lstrcmpA(guard, kGuardGi) == 0) return 4u;
    if (lstrcmpA(guard, kGuardSlotTable) == 0) return 5u;
    if (lstrcmpA(guard, kGuardSlotBounds) == 0) return 6u;
    if (lstrcmpA(guard, kGuardSlotMissing) == 0) return 7u;
    if (lstrcmpA(guard, kGuardNameUnread) == 0) return 8u;
    return 0u;
}

// The resolver's own read primitive (defined with the handler, further down).
unsigned NameRd32(unsigned addr);

void NameRefuse(NameResolve* r, const char* guard, const char* reason) {
    r->src = kNameSrcConst;
    r->guard = guard;
    r->reason = reason;
    ++g_nameCounts[NameGuardIndex(guard)];
}

// Read the guarded dword as four assembled byte loads. This avoids relying
// on a word-load form whose result is not reliable in the resolver's host.
unsigned NameRd32(unsigned addr) {
    const unsigned char* p = (const unsigned char*)addr;
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

const wchar_t* NameResolveForPlayer(unsigned player) {
    NameResolve r;
    r.ptr = kPlayerWideName;             // the fallback is the constant: today's behaviour
    r.player = player;
    r.id = 0u;
    r.slot = 0xFFFFFFFFu;
    r.src = kNameSrcConst;
    r.guard = kNameSrcSlot;              // "no guard fired" - the string the log prints either way
    r.reason = "off";
    ++g_nameAttempts;

    if (player == 0u) {
        NameRefuse(&r, kGuardPlayerNull, "no player pointer arrived");
    } else if (!Accessible(player, kSlotWideName + 4u)) {
        NameRefuse(&r, kGuardPlayerUnread, "the Player object is not readable");
    } else if (Rd32(player) != kPlayerVtblVa) {
        // THE VTABLE IS READ AND COMPARED, not assumed: this is a `Player` in the analysed build or
        // the site keeps its constant. The vtable is also the anchor for `GetID`'s own offset.
        NameRefuse(&r, kGuardPlayerVtbl, "the object is not the analysed Player vtable");
    } else if (!Accessible(player + kPlayerIdOff, 4u)) {
        NameRefuse(&r, kGuardPlayerId, "the Player id slot is not readable");
    } else {
        const unsigned id = NameRd32(player + kPlayerIdOff);
        r.id = id;
        // GI = *(0x01335A78) + 0x118 - the container global the engine itself reads. Both the
        // container pointer and the GI it holds are validated before anything is walked.
        unsigned gi = 0u;
        if (!Accessible(NameGiGlobalAddr(), 4u)) {
            NameRefuse(&r, kGuardGi, "the GameInfo container global is not readable");
        } else if ((gi = NameRd32(NameGiGlobalAddr()) + kGiInContainer) == kGiInContainer) {
            NameRefuse(&r, kGuardGi, "the GameInfo container is NULL");
        } else {
            const unsigned base = NameRd32(gi + kGiSlotsPtr);
            const unsigned count = NameRd32(gi + kGiSlotCount);
            if (base == 0u) {
                NameRefuse(&r, kGuardSlotBounds, "the slot table base is NULL");
            } else if (count == 0u || count > kCensusMax) {
                NameRefuse(&r, kGuardSlotBounds, "the slot count is outside 1..8");
            } else if (!Accessible(base, count * kSlotStride)) {
                NameRefuse(&r, kGuardSlotTable, "the slot table is not readable");
            } else {
                unsigned found = 0xFFFFFFFFu;
                for (unsigned i = 0u; i < count; ++i) {
                    const unsigned slot = base + i * kSlotStride;
                    if (!Accessible(slot + kSlotPlayerId, 4u)) {
                        found = 0xFFFFFFFFu;
                        NameRefuse(&r, kGuardSlotTable, "a slot is not readable");
                        break;
                    }
                    if (NameRd32(slot + kSlotPlayerId) == id) { found = i; break; }
                }
                if (found == 0xFFFFFFFFu) {
                    if (lstrcmpA(r.guard, kNameSrcSlot) == 0)
                        NameRefuse(&r, kGuardSlotMissing, "no slot carries this player's id");
                } else {
                    r.slot = found;
                    const unsigned slot = base + found * kSlotStride;
                    const wchar_t* name = (const wchar_t*)NameRd32(slot + kSlotWideName);
                    if (name == 0) {
                        NameRefuse(&r, kGuardNameUnread, "the slot's name pointer is NULL");
                    } else if (!Accessible((unsigned)(ULONG_PTR)name, 2u)) {
                        NameRefuse(&r, kGuardNameUnread, "the slot's name is not readable");
                    } else if (name[0] == L'\0') {
                        // An EMPTY slot name is not a name: the engine's own `0x007E748F` refuses it
                        // too, and answering with it would blank the row.
                        NameRefuse(&r, kGuardNameUnread, "the slot's name is empty");
                    } else {
                        r.ptr = name;
                        r.src = kNameSrcSlot;
                        r.guard = kNameSrcSlot;
                        r.reason = "slot name";
                    }
                }
            }
        }
    }

    if (r.src == kNameSrcSlot) ++g_nameSrcSlot; else ++g_nameSrcConst;
    if (r.src != kNameSrcSlot) ++g_nameFallbacks;

    // The distinct ids the resolution was asked about, so a live log says by itself WHICH players
    // took this path - one bounded, read-only line, capped at the array's own size.
    if (r.id != 0u && g_nameIdCount < (sizeof(g_nameIdSeen) / sizeof(g_nameIdSeen[0]))) {
        bool known = false;
        for (unsigned i = 0u; i < g_nameIdCount; ++i) if (g_nameIdSeen[i] == r.id) { known = true; break; }
        if (!known) g_nameIdSeen[g_nameIdCount++] = r.id;
    }

    // BOUNDED LOGGING. The resolution runs once per player that reaches the engine's fallback, so a
    // line per call is affordable - but this is the engine's identity-apply path and the module does
    // not spam it: the FIRST successful answer, the FIRST refusal and then every CHANGE of guard are
    // what gets written, under a hard cap. The counters above are not bounded, so a case can always
    // see how many answers each direction gave.
    bool want = false;
    if (r.src == kNameSrcSlot) {
        if (!g_nameSrcLogged) { g_nameSrcLogged = true; want = true; }
    } else {
        if (!g_nameFailLogged) { g_nameFailLogged = true; want = true; }
        else if (lstrcmpA(g_nameLastGuard, r.guard) != 0) want = true;
    }
    if (want && g_nameLinesWritten < g_nameLineCap) {
        char txt[kMaxLogText];
        WideToAscii(r.ptr, txt, sizeof(txt));
        Log("SCN name_resolve player=0x%08X id=0x%X slot=%d src=%s guard=%s reason=\"%s\" "
            "name=\"%s\" attempts=%u slot_answers=%u const_answers=%u (returns a POINTER to the "
            "engine's own slot name or to the module's constant; writes nothing)",
            r.player, r.id, (int)r.slot, r.src, r.guard, r.reason, txt, g_nameAttempts,
            g_nameSrcSlot, g_nameSrcConst);
        ++g_nameLinesWritten;
    }
    if (r.src != kNameSrcSlot) {
        lstrcpynA(g_nameLastGuard, r.guard, sizeof(g_nameLastGuard));
    }
    return r.ptr;
}

// The register-preserving entry the name stub calls (cdecl; the stub `add esp,4`s its own argument,
// stores the EAX it returns into pushad's saved-EAX slot and restores every register and flag before
// the resume point runs). Its ONE argument is the `Player` - the stub pushes EBX, which IS the
// `Player` at the site (`mov ebx,ecx` at `0x007E73F1`) - and its return value is the pointer the
// engine's fallback is about to hand to `Player::vtbl+0x10` via `mov ecx,eax` at `0x007E7479`.
extern "C" const wchar_t* __cdecl ScnOnNameResolve(unsigned player) {
    g_lastNamePlayer = player;          // the executed-stub self-test reads this back
    if (g_productSessionRequired != 0u) {
        const char* reason = 0;
        if (!ProductSnapshotStillCurrent(&reason)) {
            ++g_productSessionHeld;
            return (const wchar_t*)(ULONG_PTR)kProductNameFallbackSentinel;
        }
    }
    // The handler's own answer is NOT logged here: every refusal and every answered direction already
    // logs one `SCN name_resolve ... src=const|slot guard=... reason=...` line from
    // `NameResolveForPlayer`, and the executed-stub check reads the ANSWER through the register
    // contract. A second line per call would only be noise in a live log.
    return NameResolveForPlayer(player);
}
void* NameHandlerAddress() { return (void*)&ScnOnNameResolve; }

// ===========================================================================
// 8e. THE SPAWN-IDENTITY SEAM - the handler (the section-8e constants are the argument)
// ===========================================================================
// WHAT IT ANSWERS: the OFFSET the engine's own `add eax,edi` will turn into the draw's result.
// Returning `offset` unchanged is the whole "not ours" direction - the engine's own drawn number.
//
// THE CONTRACT (asserted by the emitted bytes, by `EmitGetRandStub`'s static_asserts and by the
// executed-stub self-test, because a swapped argument pair would steer the WRONG hero while every
// byte check still passed):  arg1 (EDI) = MIN, arg2 (ESI) = RANGE, arg3 (EAX) = the engine's own
// drawn OFFSET.
//
// IT NEVER CALLS THE ENGINE and never writes a game value: the committed identity is read from the
// LIVE `GameInfo` slot the LOADING row itself drew (`slot+0x1C`), through the same guarded reads
// the per-player name resolver uses. Nothing on this path allocates, and the only state it touches
// is this module's own.
const char* const kGrGuardOrder[7] = {
    kRejectGrShape, kRejectGrExtra, kRejectGrNokey, kRejectGrAbsent,
    kRejectGrRange, kRejectGrSlot,  "getrand_roster"
};
// One counter per RUNTIME guard name above; an unknown name lands on index 7 and is not counted
// (there is no eighth runtime direction, and a bucket that can only ever hold zero is noise).
unsigned GrGuardIndex(const char* guard) {
    for (unsigned i = 0u; i < 7u; ++i) if (lstrcmpA(guard, kGrGuardOrder[i]) == 0) return i;
    return 7u;
}
// ONE bounded line per refusal, and then only when the GUARD CHANGES - the name resolver's own rule,
// so a live log that refuses ten thousand times still carries one line per direction.
void GrRefuse(const char* guard, unsigned min, unsigned range, unsigned slot, const char* why) {
    ++g_grRefusals;
    g_grRefuse = guard;
    const unsigned gi = GrGuardIndex(guard);
    if (gi < 7u) ++g_grRefuseCount[gi];
    const bool first = (lstrcmpA(g_grLastGuard, guard) != 0);
    g_grLastGuard = guard;
    if (first && g_grLinesWritten < kGetRandMaxLines) {
        ++g_grLinesWritten;
        Log("SCN getrand_refuse guard=%s why=%s slot=%u min=%u range=%u key=%s "
            "(the SPAWN identity seam wrote nothing and did NOT steer: the engine's own draw "
            "stands)", guard, why, slot, min, range,
            slot < kTargetCount ? (slot == 1u ? kAiHeroKey1 : kAiHeroKey2) : "-");
    }
}

// The committed identity of companion `slot` (1-based), read from the LIVE slot table. Every step
// is guarded and every failure has its own name, so an unreadable table is never read as a zero.
// `outId` receives the row's own dword; the return value is 0 on success or the refusal's name.
const char* GrCommittedId(unsigned slot, unsigned* outId) {
    if (slot < 1u || slot > kTargetCount) return kRejectGrExtra;
    const unsigned giGlobal = NameGiGlobalAddr();
    if (!Accessible(giGlobal, 4u)) return kRejectGrSlot;
    const unsigned cont = Rd32(giGlobal);
    if (cont == 0u || !Accessible(cont + kGiInContainer, 8u)) return kRejectGrSlot;
    const unsigned gi = cont + kGiInContainer;
    const unsigned base  = Rd32(gi + kGiSlotsPtr);
    const unsigned count = Rd32(gi + kGiSlotCount);
    if (base == 0u || count < kMinSlots || count > kMaxSlots) return kRejectGrSlot;
    const unsigned slotAddr = base + slot * kSlotStride;
    if (!Accessible(slotAddr + kSlotHeroId, 4u)) return kRejectGrSlot;
    *outId = (g_grRowOverrideOn && slot == 1u) ? g_grRowOverride : Rd32(slotAddr + kSlotHeroId);
    return 0;
}

extern "C" unsigned __cdecl ScnOnGetRand(unsigned min, unsigned range, unsigned offset) {
    if (g_productSessionRequired != 0u) {
        const char* reason = 0;
        if (!ProductSnapshotStillCurrent(&reason)) {
            ++g_productSessionHeld;
            return offset;
        }
    }
    if (!g_grArmed) return offset;                     // not installed unless armed; belt and braces
    if (g_grCalls < kGetRandMaxCalls) ++g_grCalls;
    // (1) THE SHAPE FILTER. The hero pick is `World_GetRand(1, #heroData)` = (1, 7). Anything else
    //     is somebody else's draw and gets the engine's own number back untouched.
    if (min != kHeroOrdinalMin || range != kHeroOrdinalRange) {
        ++g_grPassed;
        if (!g_grPassLogged && g_grLinesWritten < kGetRandMaxLines) {
            g_grPassLogged = true; ++g_grLinesWritten;
            Log("SCN getrand pass min=%u range=%u offset=%u (not the hero pick's shape: the "
                "engine's own draw is returned unchanged)", min, range, offset);
        }
        return offset;
    }
    // (2) A HERO-SHAPED DRAW. The k-th one belongs to the k-th companion, in party order - the
    //     measured case drew one per companion (n=1 then n=26, the ONLY two (1,7) draws there).
    ++g_grHeroDraws;
    ++g_grHeroDrawsTotal;
    unsigned drawIdx = g_grHeroDraws;
    if (drawIdx > kTargetCount) {
        GrRefuse(kRejectGrExtra, min, range, drawIdx, "draw_beyond_party");
        return offset;
    }
    // A frozen 2-human AI match (Host slot 0, Guest slot 1/world slot 2, AI/OPEN slot 2/world slot 3)
    // has humans in both leading slots; SCAR Survive.SetupPlayers makes no hero pick draw for either
    // human, so the first (1,7) draw belongs to slot 2 (key=ai2.hero) and later (1,7) draws are outside
    // hero setup and must never be steered.
    const bool threeHumanMatch = g_productSessionRequired != 0u &&
        g_matchRuntime.Captured() &&
        g_matchRuntime.Snapshot().global_mode == LSS_MODE_AI &&
        g_matchRuntime.Snapshot().slots[0].kind == LSS_SLOT_HUMAN &&
        g_matchRuntime.Snapshot().slots[1].kind == LSS_SLOT_HUMAN;
    const bool twoHumanMatch = g_productSessionRequired != 0u &&
        g_matchRuntime.Captured() &&
        g_matchRuntime.Snapshot().global_mode == LSS_MODE_AI &&
        g_matchRuntime.Snapshot().slots[0].kind == LSS_SLOT_HUMAN;
    if (threeHumanMatch || (twoHumanMatch && drawIdx > 1u)) {
        GrRefuse(kRejectGrExtra, min, range, drawIdx, "draw_beyond_party");
        return offset;
    }
    if (twoHumanMatch) {
        drawIdx = 2u;
    }
    const unsigned k = drawIdx - 1u;                   // the companion this draw belongs to
    const AiHeroChoice& c = g_aiHero[k];
    // (3) THE STORE'S KEY. A companion the operator never armed keeps the vanilla random hero, so
    //     the seam must not steer it - and it says so by name rather than silently attributing the
    //     draw to somebody else's identity. THE ONE EXCEPTION IS THE DECLARED ROLL: for a slot whose
    //     own `ai<N>.kind` says `AI_RANDOM`, the identity is THIS MODULE's resolution (the commit
    //     above wrote it to `slot+0x1C`, which is the loading row), so the key is not the question -
    //     the committed id is, and it is re-read from the ROW at step (6) below. The legacy
    //     direction keeps its own `why` string, so a case log still tells the two apart.
    if (!c.parsed || c.value == kAiHeroNone || c.value == kAiHeroUnset) {
        if (!AiKindDeclaresRoll(k)) {
            GrRefuse(kRejectGrNokey, min, range, drawIdx, "store_key_unset");
            return offset;
        }
    }
    // ... and THE SLOT'S OWN DECLARATION, re-read at the moment of the DRAW and not only at the
    // commit: a row whose `ai<N>.kind` forbids a concrete id must never be steered, whatever state
    // the commit left behind. The guard is this seam's own "no id for this row" name and the `why`
    // field says which declaration refused it, so no eighth guard bucket is invented for a direction
    // that must stay empty.
    {
        const char* kindWhy = AiKindBlocksId(k, c);
        if (kindWhy) {
            GrRefuse(kRejectGrNokey, min, range, drawIdx, kindWhy);
            return offset;
        }
    }
    // (4) A DRAW ORDINAL IS A ROW INDEX, NOT THE NUMBER OF COMMITTED AI ROWS. OPEN/HUMAN rows can
    //     still make their own hero-shaped draw (e.g., multi-human match with slot 1 OPEN,
    //     then slot 2 AI_RANDOM). Comparing drawIdx with the cardinality of committed ids therefore
    //     refuses a valid later AI row. The two-row bound above rejects a third draw; the row-specific
    //     committed-id and live-row checks below refuse an uncommitted or mismatched row by name.
    // (5) THE ID SPACE. `g_matchRuntime.Roster()` is the LIVE type-7 group's entry count, read once by the
    //     commit; a roster that was never read is not an id space, and the ordinal relation below is
    //     pinned to the eight shipped heroes - so a roster this build cannot map is a refusal, not a
    //     guess.
    if (g_matchRuntime.Roster() == 0u || g_matchRuntime.Roster() > kHeroTableCount) {
        GrRefuse("getrand_roster", min, range, drawIdx, "roster_unread_or_unpinned");
        return offset;
    }
    const unsigned committed = g_matchRuntime.Resolved(k);
    if (committed == kAiHeroUnset) {
        GrRefuse(kRejectGrAbsent, min, range, drawIdx, "commit_never_ran");
        return offset;
    }
    if (committed >= g_matchRuntime.Roster() || committed >= kHeroTableCount) {
        GrRefuse(kRejectGrRange, min, range, drawIdx, "id_outside_pinned_roster");
        return offset;
    }
    // (6) THE ROW ITSELF, re-read at the moment of the draw: the spawn must follow the SAME dword
    //     the LOADING row drew. A row that no longer carries it is a refusal, never a steer.
    unsigned rowId = 0u;
    const char* why = GrCommittedId(drawIdx, &rowId);
    if (why) { GrRefuse(why, min, range, drawIdx, "slot_table_unreadable"); return offset; }
    if (rowId != committed) {
        GrRefuse(kRejectGrAbsent, min, range, drawIdx, "row_disagrees_with_commit");
        return offset;
    }
    // (7) STEER. The offset that makes the engine's own `add eax,edi` produce the ORDINAL: the
    //     subtraction wraps deliberately, so index 0 (ordinal 2, min 1) needs no special case.
    const unsigned ordinal = kHeroOrdinalOfRosterIndex[committed];
    const unsigned steered = ordinal - min;
    ++g_grSteered;
    const bool productMatch = g_productSessionRequired != 0u && g_matchRuntime.Captured();
    if (productMatch) ++g_productMatchSteered;
    const unsigned matchSteered = productMatch ? g_productMatchSteered : g_grSteered;
    if (matchSteered <= 2u) {
        g_grSteerSlot[matchSteered - 1u] = drawIdx;
        g_grSteerId[matchSteered - 1u]   = committed;
        g_grSteerOrd[matchSteered - 1u]  = ordinal;
    }
    if (!g_grSteerLogged && g_grLinesWritten < kGetRandMaxLines) {
        g_grSteerLogged = true; ++g_grLinesWritten;
        Log("SCN getrand steer slot=%u key=%s index=%u ordinal=%u min=%u range=%u drawn_offset=%u "
            "answer=%u result=%u (the spawn now follows the row the LOADING screen drew; the "
            "engine's own draw still happened, so the RNG advanced as vanilla)",
            drawIdx, k == 0u ? kAiHeroKey1 : kAiHeroKey2, committed, ordinal, min, range, offset,
            steered, steered + min);
    }
    return steered;
}
void* GetRandHandlerAddress() { return (void*)&ScnOnGetRand; }

// THE EXECUTED-STUB TEST'S HANDLERS. The stub's `call` reaches a cdecl entry whose FIRST argument is
// the Player, and two handlers are needed because a cdecl handler written in C++ is free to clobber
// EBX (EBX is callee-saved for the CALLER, and the driver's canary lives in the caller's register):
//
//   * `scn_name_exec_argprobe` (scenario_thunks.S, pure assembly) for the frame/register run: it
//     touches nothing, reads the handle the stub PUSHED (the cdecl argument at `[esp+4]`, not a
//     register - ECX holds the Player at the site but nothing consumes it at the resume) and returns
//     a marker the test primes into the "Player", so BOTH the argument and the EAX contract are
//     asserted exactly;
//   * `ScnOnNameResolve` - the REAL handler - for the second run, where the assertion is the resolved
//     name and the Player the handler observed.
//
// The stub and its test use the same saved-EAX displacement: 0x20. A store
// at 0x24 would overwrite a native frame word instead.
const unsigned kNameExecSavedEaxOff = 0x20u;
static_assert(kNameExecSavedEaxOff == kNameStubStoreDisp,
              "the test's view of the stub's EAX slot is the stub's own displacement");

// The register-preserving entry the name stub calls. It exists so the stub's `call dword [slot]` has a
// plain cdecl target: the stub pushes the Player and cleans it up itself.
extern "C" void __cdecl ScnOnSync(unsigned gi) {
    g_lastGi = gi;                       // the executed self-test reads this back
    Complete(gi);
}

void* HandlerAddress() { return (void*)&ScnOnSync; }

// Completes `records[i].+0x14` for every index the element array can resolve, using the id the engine
// itself already accepted for record 0 - never an invented value, and only the dword, never the
// `basic_string` at `+0x04` (unconstructed for exactly those indices). Gated on `g_rows != 0`: this
// module only ever fixes a session whose SLOTS lacked identity, so in a session that needed no row
// completion - every real session, any game mode - the record handler writes nothing at all.
void CompleteRecords() {
    if (g_productSessionRequired != 0u) {
        const char* reason = 0;
        if (!ProductSnapshotStillCurrent(&reason)) {
            ++g_productSessionHeld;
            if (g_productSessionHeld <= 8u || (g_productSessionHeld % 2000u) == 0u)
                Log("SCN records_product_hold reason=%s (no record writes)", reason ? reason : "unknown");
            return;
        }
        if (g_matchRuntime.Snapshot().global_mode == LSS_MODE_SOLO) return;
    }
    const unsigned rows = (g_productSessionRequired != 0u) ? g_productRows : g_rows;
    if (rows == 0u) return;                        // nothing was invented here: leave the engine alone
    const unsigned handle = Accessible(g_gmHandleVa, 4u) ? Rd32(g_gmHandleVa) : 0u;
    const unsigned gm = (handle != 0u && Accessible(handle + kGmPtrOff, 4u))
                            ? Rd32(handle + kGmPtrOff) : 0u;
    if (gm == 0u || !Accessible(gm, 0x340u)) { RuntimeRefuse("rec_gm_null", 0u); return; }
    const unsigned recFirst = Rd32(gm + kRecordsFirstOff);
    const unsigned recCap   = Rd32(gm + kRecordsCapOff);
    const unsigned elFirst  = Rd32(gm + kElementsFirstOff);
    const unsigned elCount  = Rd32(gm + kElementsCountOff);
    if (recFirst == 0u || recCap == 0u || recCap > kCensusMax ||
        !Accessible(recFirst, recCap * kRecordStride)) {
        RuntimeRefuse("rec_unreadable", 0u); return;
    }
    if (elFirst == 0u || elCount == 0u || elCount > kCensusMax ||
        !Accessible(elFirst, elCount * kElementStride)) {
        RuntimeRefuse("rec_elements_missing", 0u); return;
    }
    unsigned srcRecordIndex = 0u;
    if (g_computerRaceFallbackUsed && g_computerRaceRecordIndex >= 1u &&
        g_computerRaceRecordIndex < kPartyRowBound && g_computerRaceRecordIndex < recCap) {
        srcRecordIndex = g_computerRaceRecordIndex;
    }
    unsigned src = Rd32(recFirst + srcRecordIndex * kRecordStride + kRecordRaceIdOff);
    if (g_computerRaceFallbackUsed && srcRecordIndex == 0u) {
        // Defense-in-depth if no party slot in 1..kPartyRowBound-1 recorded the fallback race:
        // resolve the fallback race ID directly via pinned FUN_007A0210 ("eldar" -> 0x1).
        constexpr unsigned kFindRaceVa = 0x007A0210u;
        constexpr unsigned char kFindRaceBodyHead[9] = {
            0x55u, 0x8Bu, 0x6Cu, 0x24u, 0x0Cu, 0x56u, 0x57u, 0x6Au, 0x04u
        };
        if (Accessible(kFindRaceVa + 7u, sizeof(kFindRaceBodyHead)) &&
            memcmp((const void*)(ULONG_PTR)(kFindRaceVa + 7u),
                   kFindRaceBodyHead, sizeof(kFindRaceBodyHead)) == 0) {
            using FindRaceFn = unsigned char (__stdcall *)(const char*);
            src = ((FindRaceFn)(ULONG_PTR)kFindRaceVa)(MatchRuntime::kComputerSlotFallbackRace);
        } else {
            RuntimeRefuse("rec_fallback_unavailable", src);
            return;
        }
    }
    if (src == 0u || src >= 0x40u) { RuntimeRefuse("rec_source_invalid", src); return; }
    if (!g_recLogged) {
        g_recLogged = true;
        Log("SCN records census gm=0x%08X records_first=0x%08X cap=%u elements_first=0x%08X "
            "elements=%u src_rec=%u source_id=0x%X", gm, recFirst, recCap, elFirst, elCount,
            srcRecordIndex, src);
    }
    for (unsigned e = 0; e < elCount; ++e) {
        const unsigned el = elFirst + e * kElementStride;
        const unsigned idx = Rd32(el);
        const unsigned pid = Rd32(el + 4u);
        // The party's own records are the engine's business; only indices beyond them are completed.
        if (idx < kPartyRowBound) { ++g_recSkips; continue; }
        if (idx >= recCap) {
            ++g_recSkips;
            Log("SCN records refuse guard=rec_index element=%u index=%u cap=%u (nothing written)",
                e, idx, recCap);
            continue;
        }
        const unsigned at = recFirst + idx * kRecordStride + kRecordRaceIdOff;
        if (!Accessible(at, 4u)) {
            ++g_recSkips;
            Log("SCN records refuse guard=rec_unreadable index=%u", idx);
            continue;
        }
        const unsigned cur = Rd32(at);
        if (cur == src) { ++g_recSkips; continue; }
        *(volatile unsigned*)at = src;
        ++g_recWrites;
        Log("SCN records write index=%u element=%u player_id=0x%08X was=0x%08X now=0x%08X "
            "readback=0x%08X", idx, e, pid, cur, src, Rd32(at));
    }
}

int ProductDeniedSyncStubExecSelfTest();

int ProductSoloRowsSelfTest();

unsigned ProductSessionGateSelfTest() {
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedHeld = g_productSessionHeld;
    const bool savedCaptured = g_matchRuntime.CapturedForTest();
    const unsigned savedGeneration = g_matchRuntime.GenerationForTest();
    const LssSessionStateV1 savedSnapshot = g_matchRuntime.SnapshotForTest();
    const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
    const int savedQueryAnswers = g_lssProductSessionTestQueryAnswersV1;
    AiHeroChoice savedHero[2]; memcpy(savedHero, g_aiHero, sizeof(savedHero));
    AiKindChoice savedKind[2]; memcpy(savedKind, g_aiKind, sizeof(savedKind));
    const bool savedConfigLoaded = g_aiConfigLoaded, savedConfigPresent = g_aiConfigPresent;
    const unsigned savedInstalls = g_aiInstalls, savedRows = g_rows;
    const unsigned savedDescriptorCalls = g_descriptorBuilderCalls;
    const unsigned savedDescriptorCountRoutes = g_descriptorCountRouteCalls;
    const unsigned savedDescriptorRefusals = g_descriptorPolicyRefusals;
    const unsigned savedRuntimeRefusals = g_runtimeRefusals;
    const char* savedRuntimeRefuse = g_runtimeRefuse;
    const unsigned savedLastGi = g_lastGi;
    const long savedInHandler = g_inHandler;
    const unsigned savedGrCalls = g_grCalls;
    const unsigned savedProductRows = g_productRows, savedProductMatchResets = g_productMatchResets;
    unsigned savedProductSlotWrites[16]; memcpy(savedProductSlotWrites, g_productSlotWrites,
                                                sizeof(savedProductSlotWrites));
    const unsigned savedHeroIds[2] = { g_matchRuntime.ResolvedForTest(0), g_matchRuntime.ResolvedForTest(1) };
    const unsigned savedHeroSeed = g_matchRuntime.SeedForTest(), savedHeroRoster = g_matchRuntime.RosterForTest();
    const bool savedHeroSeedRead = g_matchRuntime.SeedReadForTest(), savedHeroRosterRead = g_matchRuntime.RosterReadForTest();
    const unsigned savedGrDraws = g_grHeroDraws, savedGrDrawsTotal = g_grHeroDrawsTotal;
    const unsigned savedGrSteered = g_grSteered, savedMatchSteered = g_productMatchSteered;
    unsigned savedSteerSlot[2], savedSteerId[2], savedSteerOrd[2];
    memcpy(savedSteerSlot, g_grSteerSlot, sizeof(savedSteerSlot));
    memcpy(savedSteerId, g_grSteerId, sizeof(savedSteerId));
    memcpy(savedSteerOrd, g_grSteerOrd, sizeof(savedSteerOrd));
    unsigned fail = 0u;
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    g_lssProductSessionTestQueryAnswersV1 = 1;
    g_matchRuntime.CapturedForTest() = false;
    g_matchRuntime.GenerationForTest() = 0u;
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = sizeof(*s);
    s->phase = LSS_SESSION_FROZEN;
    s->start_kind = LSS_START_VANILLA_SEARCH;
    s->global_mode = LSS_MODE_VANILLA;
    s->generation = 4u; s->freeze_generation = 4u;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    const unsigned rowsBefore = g_rows, heldBefore = g_productSessionHeld;
    ScnOnSync(0u);
    if (g_rows != rowsBefore || g_productSessionHeld != heldBefore + 1u || g_matchRuntime.CapturedForTest())
        fail = 1u;
    if (ScnOnGetRand(1u, 7u, 3u) != 3u || g_grCalls != savedGrCalls)
        fail = fail ? fail : 2u;
    if ((unsigned)(ULONG_PTR)ScnOnNameResolve(0u) != kProductNameFallbackSentinel)
        fail = fail ? fail : 3u;

    memset(s, 0, sizeof(*s));
    s->abi_version = LSS_SESSION_STATE_ABI_V1; s->struct_size = sizeof(*s);
    s->phase = LSS_SESSION_FROZEN; s->start_kind = LSS_START_LOCAL; s->global_mode = LSS_MODE_SOLO;
    s->generation = s->freeze_generation = 5u;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    for (unsigned i = 0u; i < 2u; ++i) {
        s->slots[i].kind = LSS_SLOT_EMPTY;
        s->slots[i].fields = LSS_SLOT_HAS_KIND;
    }
    unsigned descriptorManagerWords[0x100];
    memset(descriptorManagerWords, 0, sizeof(descriptorManagerWords));
    const unsigned descriptorManager = (unsigned)(ULONG_PTR)descriptorManagerWords;
    descriptorManagerWords[0] = 0x20u;
    descriptorManagerWords[kDescriptorRecordsFirstOff / 4u] =
        descriptorManager + kDescriptorRecordsInlineOff;
    descriptorManagerWords[kDescriptorRecordsCountOff / 4u] = 1u;
    descriptorManagerWords[kDescriptorRecordsCapacityOff / 4u] = kDescriptorCapacity;
    if (SoloDescriptorCountMode(descriptorManager) != 0u)
        fail = fail ? fail : 10u; // provider SOLO is not actionable until its frozen tuple is captured
    const unsigned soloHeld = g_productSessionHeld;
    const int soloRowsOk = ProductSoloRowsSelfTest();
    if (!g_matchRuntime.CapturedForTest() || g_matchRuntime.GenerationForTest() != 5u ||
        g_productSessionHeld != soloHeld || !soloRowsOk ||
        g_aiKind[0].value != kAiKindOpen || g_aiKind[1].value != kAiKindOpen)
        fail = fail ? fail : 4u; // frozen SOLO completes internal roles while OPEN names and host identity stay fixed
    if (SoloDescriptorCountMode(descriptorManager) != 1u)
        fail = fail ? fail : 11u; // the exact captured SOLO tuple selects the native count route
    descriptorManagerWords[kDescriptorRecordsCountOff / 4u] = kDescriptorCapacity + 1u;
    if (SoloDescriptorCountMode(descriptorManager) != 0u)
        fail = fail ? fail : 12u; // impossible active extent stays on the engine's fixed route
    descriptorManagerWords[kDescriptorRecordsCountOff / 4u] = 1u;
    descriptorManagerWords[0] = 0x00u;
    if (SoloDescriptorCountMode(descriptorManager) != 0u)
        fail = fail ? fail : 13u; // a manager outside the measured fixed-eight setup is untouched
    descriptorManagerWords[0] = 0x20u;

    memset(s, 0, sizeof(*s));
    s->abi_version = LSS_SESSION_STATE_ABI_V1; s->struct_size = sizeof(*s);
    s->phase = LSS_SESSION_FROZEN; s->start_kind = LSS_START_LOCAL; s->global_mode = LSS_MODE_AI;
    s->generation = s->freeze_generation = 6u;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
                  LSS_SNAPSHOT_CUSTOM_COMPLETE;
    g_matchRuntime.CapturedForTest() = false; // keep this callback test from resetting unrelated session counters
    s->slots[0].kind = LSS_SLOT_AI_CUSTOM;
    s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    s->slots[0].level = 12u; s->slots[0].gear_count = 1u;
    lstrcpyA(s->slots[0].hero, "farseer");
    s->slots[1].kind = LSS_SLOT_EMPTY; s->slots[1].fields = LSS_SLOT_HAS_KIND;
    const unsigned aiHeld = g_productSessionHeld;
    ScnOnSync(0u);
    if (!g_matchRuntime.CapturedForTest() || g_matchRuntime.GenerationForTest() != 6u ||
        g_productSessionHeld != aiHeld || g_aiKind[0].value != kAiKindCustom ||
        g_aiHero[0].value != 0u || g_aiKind[1].value != kAiKindOpen ||
        g_matchRuntime.SnapshotForTest().slots[0].level != 12u || g_matchRuntime.SnapshotForTest().slots[0].gear_count != 1u)
        fail = fail ? fail : 5u; // custom and OPEN rows follow the same frozen tuple generation
    {
        const LssSessionStateV1 prior = g_matchRuntime.SnapshotForTest();
        g_matchRuntime.SnapshotForTest().slots[1] = g_matchRuntime.SnapshotForTest().slots[0];
        ApplyProductSnapshot(&g_matchRuntime.SnapshotForTest());
        if (!ProductCustomHeroPairMayRepeat(0u) || ProductCustomHeroPairMayRepeat(1u))
            fail = fail ? fail : 15u;
        g_productSessionRequired = 0u;
        if (ProductCustomHeroPairMayRepeat(0u)) fail = fail ? fail : 16u;
        g_productSessionRequired = 1u;
        g_matchRuntime.SnapshotForTest().validity &= ~LSS_SNAPSHOT_CUSTOM_COMPLETE;
        if (ProductCustomHeroPairMayRepeat(0u)) fail = fail ? fail : 17u;
        g_matchRuntime.SnapshotForTest().validity = prior.validity;
        g_matchRuntime.CapturedForTest() = false;
        if (ProductCustomHeroPairMayRepeat(0u)) fail = fail ? fail : 18u;
        g_matchRuntime.CapturedForTest() = true;
        g_matchRuntime.SnapshotForTest().phase = LSS_SESSION_EDITABLE;
        if (ProductCustomHeroPairMayRepeat(0u)) fail = fail ? fail : 19u;
        g_matchRuntime.SnapshotForTest() = prior;
        g_matchRuntime.SnapshotForTest().slots[1].kind = LSS_SLOT_AI_RANDOM;
        g_matchRuntime.SnapshotForTest().slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        g_matchRuntime.SnapshotForTest().slots[1].level = 20u;
        ApplyProductSnapshot(&g_matchRuntime.SnapshotForTest());
        if (ProductCustomHeroPairMayRepeat(0u)) fail = fail ? fail : 20u;
        g_matchRuntime.SnapshotForTest() = prior;
        ApplyProductSnapshot(&g_matchRuntime.SnapshotForTest());
    }
    if (SoloDescriptorCountMode(descriptorManager) != 0u)
        fail = fail ? fail : 14u; // count routing is SOLO-only; AI retains its native choice
    lstrcpyA(s->slots[0].hero, "mekboy");
    const unsigned changedHeld = g_productSessionHeld, unchangedHero = g_aiHero[0].value;
    ScnOnSync(0u);
    if (g_productSessionHeld != changedHeld + 1u || g_aiHero[0].value != unchangedHero)
        fail = fail ? fail : 6u; // same-generation provider drift cannot replace a frozen declaration

    memset(s->slots, 0, sizeof(s->slots));
    s->generation = s->freeze_generation = 7u;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    g_matchRuntime.CapturedForTest() = false; // generation replacement is covered without invoking ResetSession
    s->slots[0].kind = LSS_SLOT_AI_RANDOM;
    s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL; s->slots[0].level = 11u;
    s->slots[1].kind = LSS_SLOT_OPEN; s->slots[1].fields = LSS_SLOT_HAS_KIND;
    const char* nativeWhy = 0;
    if (!ProductSnapshotValid(s, &nativeWhy)) fail = fail ? fail : 21u;
    LssSessionStateV1 nativePolluted = *s;
    nativePolluted.slots[1].gear[0] = 1u;
    if (ProductSnapshotValid(&nativePolluted, &nativeWhy)) fail = fail ? fail : 22u;
    const unsigned randomHeld = g_productSessionHeld;
    ScnOnSync(0u);
    if (g_productSessionHeld != randomHeld || g_matchRuntime.GenerationForTest() != 7u ||
        g_aiKind[0].value != kAiKindRandom || g_aiHero[0].value != kAiHeroNone ||
        g_aiKind[1].value != kAiKindOpen || g_matchRuntime.SnapshotForTest().slots[0].level != 11u)
        fail = fail ? fail : 7u; // RANDOM is handed to existing sticky load/spawn resolution

    // A fresh frozen generation is the runtime match boundary. It clears only caches/caps whose
    // meaning is per match; process-lifetime row/draw/steer totals remain untouched.
    g_matchRuntime.CapturedForTest() = true;
    g_matchRuntime.GenerationForTest() = 7u;
    g_productRows = 9u; g_productSlotWrites[1] = 3u;
    g_matchRuntime.ResolvedForTest(0) = 2u; g_matchRuntime.ResolvedForTest(1) = 5u;
    g_matchRuntime.SeedForTest() = 0x12345678u; g_matchRuntime.SeedReadForTest() = true;
    g_matchRuntime.RosterForTest() = 8u; g_matchRuntime.RosterReadForTest() = true;
    g_grHeroDraws = 2u; g_grHeroDrawsTotal = 23u;
    g_grSteered = 17u; g_productMatchSteered = 2u;
    g_grSteerSlot[0] = 1u; g_grSteerSlot[1] = 2u;
    g_grSteerId[0] = 2u; g_grSteerId[1] = 5u;
    g_grSteerOrd[0] = 4u; g_grSteerOrd[1] = 6u;
    const unsigned rowsBeforeNewMatch = g_rows;
    const unsigned matchResetsBefore = g_productMatchResets;
    memset(s, 0, sizeof(*s));
    s->abi_version = LSS_SESSION_STATE_ABI_V1; s->struct_size = sizeof(*s);
    s->phase = LSS_SESSION_FROZEN; s->start_kind = LSS_START_LOCAL; s->global_mode = LSS_MODE_SOLO;
    s->generation = s->freeze_generation = 8u;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    for (unsigned i = 0u; i < 2u; ++i) {
        s->slots[i].kind = LSS_SLOT_EMPTY;
        s->slots[i].fields = LSS_SLOT_HAS_KIND;
    }
    ScnOnSync(0u);
    if (g_matchRuntime.GenerationForTest() != 8u || g_productMatchResets != matchResetsBefore + 1u ||
        g_productRows != 0u || g_productSlotWrites[1] != 0u ||
        g_matchRuntime.ResolvedForTest(0) != kAiHeroUnset || g_matchRuntime.ResolvedForTest(1) != kAiHeroUnset ||
        g_matchRuntime.SeedForTest() != 0u || g_matchRuntime.SeedReadForTest() || g_matchRuntime.RosterForTest() != 0u || g_matchRuntime.RosterReadForTest() ||
        g_grHeroDraws != 0u || g_productMatchSteered != 0u ||
        g_grSteerSlot[0] != 0u || g_grSteerSlot[1] != 0u ||
        g_grSteerId[0] != 0u || g_grSteerId[1] != 0u ||
        g_grSteerOrd[0] != 0u || g_grSteerOrd[1] != 0u ||
        g_rows != rowsBeforeNewMatch || g_grHeroDrawsTotal != 23u || g_grSteered != 17u)
        fail = fail ? fail : 8u; // new-match caches clear; cumulative evidence survives
    if (!ProductDeniedSyncStubExecSelfTest()) fail = fail ? fail : 9u;

    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    g_matchRuntime.CapturedForTest() = savedCaptured;
    g_matchRuntime.GenerationForTest() = savedGeneration;
    g_matchRuntime.SnapshotForTest() = savedSnapshot;
    g_lssProductSessionTestStateV1 = savedProvider;
    g_lssProductSessionTestQueryAnswersV1 = savedQueryAnswers;
    memcpy(g_aiHero, savedHero, sizeof(savedHero)); memcpy(g_aiKind, savedKind, sizeof(savedKind));
    g_aiConfigLoaded = savedConfigLoaded; g_aiConfigPresent = savedConfigPresent;
    g_aiInstalls = savedInstalls; g_rows = savedRows;
    g_descriptorBuilderCalls = savedDescriptorCalls;
    g_descriptorCountRouteCalls = savedDescriptorCountRoutes;
    g_descriptorPolicyRefusals = savedDescriptorRefusals;
    g_productRows = savedProductRows; g_productMatchResets = savedProductMatchResets;
    memcpy(g_productSlotWrites, savedProductSlotWrites, sizeof(savedProductSlotWrites));
    g_matchRuntime.ResolvedForTest(0) = savedHeroIds[0]; g_matchRuntime.ResolvedForTest(1) = savedHeroIds[1];
    g_matchRuntime.SeedForTest() = savedHeroSeed; g_matchRuntime.SeedReadForTest() = savedHeroSeedRead;
    g_matchRuntime.RosterForTest() = savedHeroRoster; g_matchRuntime.RosterReadForTest() = savedHeroRosterRead;
    g_grHeroDraws = savedGrDraws; g_grHeroDrawsTotal = savedGrDrawsTotal;
    g_grSteered = savedGrSteered; g_productMatchSteered = savedMatchSteered;
    memcpy(g_grSteerSlot, savedSteerSlot, sizeof(savedSteerSlot));
    memcpy(g_grSteerId, savedSteerId, sizeof(savedSteerId));
    memcpy(g_grSteerOrd, savedSteerOrd, sizeof(savedSteerOrd));
    g_runtimeRefusals = savedRuntimeRefusals; g_runtimeRefuse = savedRuntimeRefuse;
    g_lastGi = savedLastGi; g_inHandler = savedInHandler; g_grCalls = savedGrCalls;
    return fail;
}

// ===========================================================================
// 9. install / uninstall
// ===========================================================================
bool SitesOverlapGameState() {
    // Refuse a foreign hook at this entry through the site_bytes check before writing.
    return (kSiteVa >= 0x007E554Eu && kSiteVa < 0x007E5554u);
}

// ---------------------------------------------------------------------------
// 9b. THE SPAWN-IDENTITY SEAM'S INSTALL (section 8e)
// ---------------------------------------------------------------------------
// The session provider determines the mode and slots after installation.
//
// IT IS THIS MODULE'S OWN SITE AND THE GAME-STATE TELEMETRY'S IS A DIFFERENT ONE. `kGetRandSiteVa + 8 ==
// kGetRandContVa`, the address the game-state telemetry's `p1_getrand_tail` probe hooks: the two windows are
// adjacent and disjoint, so both modules install whatever the injection order - which is why the
// CONTINUATION is allowed to be a foreign `E9` (a refusal would make the feature depend on which
// module was injected first). The game-state telemetry's stub replays the seven stolen bytes verbatim, so the
// EAX this module leaves is honoured on that path too; `g_grContDetour` records which shape was
// found, and anything that is neither the engine's `03` nor a detour refuses by name.
//
// Refusal of the spawn seam leaves the independent row and name paths installed;
// the refused seam does not steer a draw.
bool InstallGetRandSeam(const Image& im, bool live, char* detail, unsigned cap) {
    if (detail && cap) detail[0] = '\0';
    g_grArmed = false;
    g_grInstalled = false;
    unsigned armed = 0u;
    if (g_productSessionRequired != 0u) armed = 1u; // mode/slot choice is made later, at Start
    for (unsigned i = 0u; i < kTargetCount; ++i) {
        // A row is armed when THIS MODULE resolves an identity for it, and that is ONE predicate for
        // both ends (`AiRowResolves`): the operator's key, or - new with the declared roll - the
        // slot's own `ai<N>.kind=AI_RANDOM` declaration. A declaration that forbids an id arms
        // nothing, so a store that names a slot this module may not steer still costs not one byte
        // of the engine's own code.
        if (!AiRowResolves(i)) continue;
        ++armed;
    }
    if (armed == 0u || g_aiInstalls != 0u) {
        Log("SCN getrand inert armed=0 install_refuse=%s (the identity store names no hero: the "
            "site keeps the engine's own `subss`/`cvttss2si` and NOT ONE BYTE is written)",
            g_aiInstalls != 0u ? g_aiInstallRefuse : "none");
        return true;                                    // the OFF direction is a success, not a refusal
    }
    // The seam's OWN window, checked byte for byte before anything is written.
    if (!WindowMatches(im, kGetRandSiteVa, kGetRandSiteBytes, kGetRandSiteLen)) {
        char got[3 * 16];
        OptionalInstallHex(im, kGetRandSiteVa, kGetRandSiteLen, got, sizeof(got));
        SetRefuse(kRejectGrSite); ++g_refused;
        Log("SCN getrand_refuse guard=%s va=0x%08X read=[%s] (the site is not the analysed "
            "`subss xmm1,xmm3 ; cvttss2si eax,xmm1`: the seam is NOT in force and nothing is "
            "written - the rows and the loading identity are unaffected)", kRejectGrSite,
            kGetRandSiteVa, got);
        return false;
    }
    Log("SCN window getrand_site va=0x%08X read=[F3 0F 5C CB F3 0F 2C C1]", kGetRandSiteVa);
    // The continuation: the engine's own epilogue, or somebody else's hook (whose stub must replay
    // it - the game-state telemetry's does). Anything else refuses, so the module never steps into an
    // instruction it has not read.
    unsigned char cont0 = 0u;
    if (!ReadByteRaw(im, kGetRandContVa, &cont0)) {
        SetRefuse(kRejectGrCont); ++g_refused;
        Log("SCN getrand_refuse guard=%s va=0x%08X (the continuation is not readable; nothing "
            "written)", kRejectGrCont, kGetRandContVa);
        return false;
    }
    const bool engineEpilogue = (cont0 == kGetRandContBytes[0]);
    const bool foreignDetour  = (cont0 == kGetRandDetourOpcode);
    if (!engineEpilogue && !foreignDetour) {
        SetRefuse(kRejectGrCont); ++g_refused;
        Log("SCN getrand_refuse guard=%s va=0x%08X read=%02X (neither the engine's own `03 C7` "
            "epilogue nor a detour; nothing written)", kRejectGrCont, kGetRandContVa, (unsigned)cont0);
        return false;
    }
    g_grContDetour = foreignDetour;
    if (!WindowMatches(im, kGetRandContVa, kGetRandContBytes, 7u)) {
        Log("SCN window getrand_cont va=0x%08X read=<FOREIGN E9> (a detour of another module owns "
            "the engine's epilogue; it replays the seven bytes, so the answer this seam leaves in "
            "EAX is honoured)", kGetRandContVa);
    } else {
        Log("SCN window getrand_cont va=0x%08X read=[03 C7 5F 5E C2 08 00]", kGetRandContVa);
    }
    const unsigned stubVa = g_stubVa + kGetRandStubOff;
    if (!Rel32Fits(kGetRandSiteVa, stubVa, 0) ||
        !Rel32Fits(stubVa + kGetRandStubJmpOff, kGetRandContVa, 0) ||
        !GetRandStubHandlerSlotMatches(g_stubVa)) {
        SetRefuse(kRejectGrSite); ++g_refused;
        Log("SCN getrand_refuse guard=%s site=0x%08X stub=0x%08X cont=0x%08X (the stub does not "
            "reach the site, the continuation or its own handler slot; nothing written)",
            kRejectGrSite, kGetRandSiteVa, stubVa, kGetRandContVa);
        return false;
    }
    unsigned char stub[kGetRandStubLen];
    EmitGetRandStub(stub, g_stubVa, stubVa, kGetRandContVa, 0);
    if (live) {
        memcpy(g_page + kGetRandStubOff, stub, kGetRandStubLen);
        PutU32(g_page + kGetRandHandlerSlot, (unsigned)(ULONG_PTR)GetRandHandlerAddress());
        FlushInstructionCache(GetCurrentProcess(), g_page + kGetRandStubOff, kGetRandStubLen);
    } else {
        memcpy(g_page + kGetRandStubOff, stub, kGetRandStubLen);
        PutU32(g_page + kGetRandHandlerSlot, (unsigned)(ULONG_PTR)GetRandHandlerAddress());
    }
    ++g_stubs;
    unsigned char hook[kGetRandSiteLen];
    EmitGetRandHook(hook, kGetRandSiteVa, stubVa);
    if (!WriteBytesRaw(im, kGetRandSiteVa, hook, kGetRandSiteLen)) {
        SetRefuse(kRejectProtect); ++g_refused;
        Log("SCN getrand_refuse guard=%s va=0x%08X (the site could not be written; nothing is in "
            "force)", kRejectProtect, kGetRandSiteVa);
        return false;
    }
    unsigned char back[kGetRandSiteLen];
    bool same = ReadBytes(im, kGetRandSiteVa, back, kGetRandSiteLen);
    for (unsigned i = 0; same && i < kGetRandSiteLen; ++i) same = (back[i] == hook[i]);
    ++g_readbacks;
    if (!same) {
        RestoreFailedInstallBytes(im, kGetRandSiteVa, kGetRandSiteBytes, kGetRandSiteLen);
        RecordFailedInstallRollback(im);
        SetRefuse(kRejectGrBack); ++g_refused;
        Log("SCN getrand_refuse guard=%s va=0x%08X rollback_requested=1 (the seam patch did not read back; "
            "live rollback is not presumed safe)", kRejectGrBack, kGetRandSiteVa);
        return false;
    }
    char gotHook[3 * 16], gotStub[3 * 48];
    OptionalInstallHex(im, kGetRandSiteVa, kGetRandSiteLen, gotHook, sizeof(gotHook));
    OptionalInstallHexOf(im, stub, kGetRandStubLen, gotStub, sizeof(gotStub));
    g_grArmed = true;
    g_grInstalled = true;
    ++g_hooks;
#if defined(LSS_UNIFIED_RUNTIME)
    if (im.synthetic || lss::runtime::LastStandDiagnostics().ShouldLog())
#endif
        wsprintfA(detail, "site=[%s] stub=[%s]", gotHook, gotStub);
    Log("SCN getrand_written site=0x%08X hook=[%s] stub_va=0x%08X stub=[%s] handler=0x%08X "
        "game_state_cont=%s (ARMED: the two companions' hero draws are answered with the committed "
        "ordinal; the engine's own draw still happens, so the RNG advances as vanilla)", kGetRandSiteVa,
        gotHook, stubVa, gotStub, (unsigned)(ULONG_PTR)GetRandHandlerAddress(),
        g_grContDetour ? "detour" : "engine");
    return true;
}

bool InstallOn(const Image& im, const char* what) {
    const bool live = !im.synthetic;
    LoadProductSessionConfig();
    Log("SCN product_session required=%u src=%s (product writes wait for a frozen local snapshot)",
        g_productSessionRequired, g_productSessionSource ? g_productSessionSource : "unknown");
    Identity id;
    if (!IdentityOk(im, &id)) {
        { SetRefuse(kRejectIdentity); ++g_refused; }   // counted in every mode: a refusal is a refusal
        Log("SCN refuse guard=%s what=%s base=0x%08X machine=0x%04X stamp=0x%08X "
            "size=0x%08X", kRejectIdentity, what, id.base, id.machine, id.stamp, id.sizeOfImage);
        return false;
    }
    if (live) {
        Identity id2;
        IdentityOk(im, &id2);
        Log("SCN identity base=0x%08X machine=0x%04X stamp=0x%08X size=0x%08X nt=0x%X pe32=%u ok=1",
            id2.base, id2.machine, id2.stamp, id2.sizeOfImage, id2.ntOff, id2.pe32);
    }

    struct Window { const char* name; unsigned va; const unsigned char* bytes; unsigned len; };
    const Window wins[] = {
        { "site",          kSiteVa,        kSiteBytes,        5u  },
        { "prolog",        kContVa,        kPrologBytes,      5u  },
        { "count_read",    kCountReadVa,   kCountReadBytes,   6u  },
        { "name_read",     kNameReadVa,    kNameReadBytes,    4u  },
        { "race_read",     kRaceReadVa,    kRaceReadBytes,    3u  },
        { "accessor",      kAccessorVa,    kAccessorBytes,    10u },
        { "wide_assign",   kWideAssignVa,  kWideAssignBytes,  6u  },
        { "narrow_assign", kNarrowAssignVa,kNarrowAssignBytes,6u  },
        { "local_human",   kLocalHumanVa,  kLocalHumanBytes,  24u },
        { "ai_literal",    kAiLiteralVa,   kAiLiteralBytes,   6u  },
        { "unknown_race",  kUnknownRaceVa, kUnknownRaceBytes, 13u },
        { "descriptor_build_site", kDescriptorBuildSiteVa, kDescriptorBuildSiteBytes, 5u },
        { "descriptor_count_route", kDescriptorCountRouteVa, kDescriptorCountRouteBytes, 3u },
        { "descriptor_count_bound", kDescriptorCountBoundVa, kDescriptorCountBoundBytes, 3u },
        { "descriptor_fixed_route", kDescriptorFixedRouteVa, kDescriptorFixedRouteBytes, 3u },
        { "descriptor_fixed_bound", kDescriptorFixedBoundVa, kDescriptorFixedBoundBytes, 3u },
        { "descriptor_builder_return", kDescriptorBuilderReturnVa, kDescriptorBuilderReturnBytes, 3u },
        // The SPAWN-IDENTITY seam's window (section 8e). Like the per-player answer's four windows
        // it is checked in EVERY install, not only when the store arms the seam: a differently built
        // engine refuses before anything is written, and the OFF direction simply does not use it.
        { "getrand_site",  kGetRandSiteVa, kGetRandSiteBytes, kGetRandSiteLen },
    };
    for (unsigned i = 0; i < sizeof(wins) / sizeof(wins[0]); ++i) {
        const Window& w = wins[i];
        char got[3 * 32];
        OptionalInstallHex(im, w.va, w.len, got, sizeof(got));
        if (!WindowMatches(im, w.va, w.bytes, w.len)) {
            const char* guard = kRejectSite;
            if (lstrcmpA(w.name, "prolog") == 0) guard = kRejectProlog;
            else if (lstrcmpA(w.name, "count_read") == 0) guard = kRejectCount;
            else if (lstrcmpA(w.name, "name_read") == 0) guard = kRejectNameRead;
            else if (lstrcmpA(w.name, "race_read") == 0) guard = kRejectRaceRead;
            else if (lstrcmpA(w.name, "accessor") == 0) guard = kRejectAccessor;
            else if (lstrcmpA(w.name, "wide_assign") == 0) guard = kRejectWideW;
            else if (lstrcmpA(w.name, "narrow_assign") == 0) guard = kRejectNarrowW;
            else if (lstrcmpA(w.name, "local_human") == 0 ||
                     lstrcmpA(w.name, "ai_literal") == 0) guard = kRejectLiterals;
            else if (lstrcmpA(w.name, "unknown_race") == 0) guard = kRejectUnknown;
            else if (lstrcmpA(w.name, "descriptor_build_site") == 0) guard = kRejectDescriptorSite;
            else if (lstrcmpA(w.name, "descriptor_count_route") == 0 ||
                     lstrcmpA(w.name, "descriptor_count_bound") == 0 ||
                     lstrcmpA(w.name, "descriptor_fixed_route") == 0 ||
                     lstrcmpA(w.name, "descriptor_fixed_bound") == 0 ||
                     lstrcmpA(w.name, "descriptor_builder_return") == 0)
                guard = kRejectDescriptorRoute;
            else if (lstrcmpA(w.name, "getrand_site") == 0) guard = kRejectGrSite;
            { SetRefuse(guard); ++g_refused; }
            Log("SCN refuse guard=%s what=%s va=0x%08X read=[%s]", guard, w.name, w.va, got);
            return false;
        }
        Log("SCN window %s va=0x%08X read=[%s]", w.name, w.va, got);
    }

    if (SitesOverlapGameState()) {
        { SetRefuse("obs_overlap"); ++g_refused; }
        Log("SCN refuse guard=obs_overlap va=0x%08X", kSiteVa);
        return false;
    }

    unsigned char* page = 0;
    if (live) {
        char detail[256];
        detail[0] = '\0';
        page = AllocStubPage(detail, sizeof(detail));
        if (!page) {
            SetRefuse(kRejectPage); ++g_refused;
            Log("SCN refuse guard=%s what=AllocStubPage: %s", kRejectPage, detail);
            return false;
        }
    } else {
        page = g_page;                                   // the self-test's own page
    }

    unsigned char stub[kStubLen];
    int jmpRel = 0;
    EmitStub(stub, g_stubVa, kContVa, &jmpRel);
    if (!Rel32Fits(g_stubVa + kStubJmpOff, kContVa, &jmpRel)) {
        { SetRefuse(kRejectRel32); ++g_refused; FreeStubPage(); }
        Log("SCN refuse guard=%s what=stub->cont", kRejectRel32);
        return false;
    }
    memcpy(page, stub, kStubLen);
    EmitPageHandlerSlot(page, (unsigned)(ULONG_PTR)HandlerAddress());
    FlushInstructionCache(GetCurrentProcess(), page, kStubLen);
    ++g_stubs;

    unsigned char hook[kHookLen];
    int hookRel = 0;
    EmitHook(hook, kSiteVa, g_stubVa, &hookRel);
    if (live) {
#if defined(LSS_UNIFIED_RUNTIME)
        g_runtimeSiteAttempted = true;
#endif
        if (!WriteBytesRaw(im, kSiteVa, hook, kHookLen)) {
            SetRefuse(kRejectProtect); ++g_refused; FreeStubPage();
            Log("SCN refuse guard=%s va=0x%08X", kRejectProtect, kSiteVa);
            return false;
        }
    } else {
        if (!WriteBytesRaw(im, kSiteVa, hook, kHookLen)) {
            Log("SCN refuse guard=%s va=0x%08X (synthetic)", kRejectProtect, kSiteVa);
            return false;
        }
    }
    ++g_hooks;

    // READ-BACK: the hooked window and the emitted stub, byte for byte. This runs in BOTH modes, so
    // the self-test drives the very refusal-and-restore branch the live install would take instead
    // of a re-implementation of it.
    char gotHook[3 * 8], gotStub[3 * 40];
    OptionalInstallHex(im, kSiteVa, kHookLen, gotHook, sizeof(gotHook));
    OptionalInstallHexOf(im, page, kStubLen, gotStub, sizeof(gotStub));
    ++g_readbacks;
    {
        unsigned char back[kHookLen];
        bool same = ReadBytes(im, kSiteVa, back, kHookLen);
        for (unsigned i = 0; same && i < kHookLen; ++i) same = (back[i] == hook[i]);
        bool stubSame = true;
        for (unsigned i = 0; i < kStubLen; ++i) stubSame = stubSame && (page[i] == stub[i]);
        if ((g_injectReadback != 0u && g_injectReadback == g_readbacks) || !same || !stubSame) {
            RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);       // restore the engine's bytes
            RecordFailedInstallRollback(im);
            if (live) FreeStubPage();
            SetRefuse(kRejectReadback); ++g_refused;
            Log("SCN refuse guard=%s hook=[%s] stub=[%s] rollback_requested=1", kRejectReadback, gotHook,
                gotStub);
            return false;
        }
    }
    // ---- (a0)/(a1) the NAME site: guards, patch, read-back. All-or-nothing: any refusal here puts the
    // sync hook of site 1 back too, so the module never leaves the engine half-repaired.
    //
    // Read the name configuration before emission. Missing or invalid input keeps
    // the constant fallback; per_player=1 selects the per-player jump.
    NamesConfigLoad();
    {
        struct NWindow { const char* name; unsigned va; const unsigned char* bytes; unsigned len; };
        const NWindow nw[] = {
            { "name_fetch",  kNameFetchVa,        kNameFetchBytes,       kNameFetchLen },
            { "name_empty",  kNameEmptyVa,        kNameEmptyBytes,       2u },
            { "name_resume", kNameResumeVa,       kNameResumeBytes,      2u },
            { "name_setter", kPlayerNameSetterVa, kPlayerNameSetterBytes,6u },
            // The per-player answer's own four windows (section 8d): the slot lookup the handler
            // re-implements (the engine's scan, its `+0x9C` comparison and its checked accessor) and
            // the GetID call the `+0x08` id offset rests on. They are checked in EVERY install, not
            // only when the carrier arms the per-player shape, so a differently built engine refuses
            // before anything is written - the OFF direction simply does not use them.
            { "slot_scan",   kSlotScanVa,         kSlotScanBytes,        20u },
            { "slot_scan_cmp", kSlotScanCmpVa,    kSlotScanCmpBytes,      6u },
            { "slot_accessor", kSlotAccessorVa,   kSlotAccessorBytes,     6u },
            { "player_getid", kPlayerGetIdCallVa, kPlayerGetIdCallBytes,  15u },
        };
        for (unsigned i = 0; i < sizeof(nw) / sizeof(nw[0]); ++i) {
            const NWindow& w = nw[i];
            char got[3 * 32];
            OptionalInstallHex(im, w.va, w.len, got, sizeof(got));
            if (!WindowMatches(im, w.va, w.bytes, w.len)) {
                RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                RecordFailedInstallRollback(im);
                if (live) FreeStubPage();
                SetRefuse(kRejectNameSite); ++g_refused;
                Log("SCN refuse guard=%s what=%s va=0x%08X read=[%s]", kRejectNameSite, w.name, w.va,
                    got);
                return false;
            }
            Log("SCN window %s va=0x%08X read=[%s]", w.name, w.va, got);
        }
        unsigned char slotBytes[4];
        unsigned slot = 0u;
        if (!ReadBytes(im, kPlayerVtblVa + kPlayerNameSetterOff, slotBytes, 4u)) {
            slot = 0u;
        } else {
            slot = (unsigned)slotBytes[0] | ((unsigned)slotBytes[1] << 8) |
                   ((unsigned)slotBytes[2] << 16) | ((unsigned)slotBytes[3] << 24);
        }
        if (slot != kPlayerNameSetterVa) {
            RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
            RecordFailedInstallRollback(im);
            if (live) FreeStubPage();
            SetRefuse(kRejectNameVtbl); ++g_refused;
            Log("SCN refuse guard=%s va=0x%08X read=0x%08X want=0x%08X", kRejectNameVtbl,
                kPlayerVtblVa + kPlayerNameSetterOff, slot, kPlayerNameSetterVa);
            return false;
        }
        Log("SCN window name_vtable va=0x%08X read=0x%08X", kPlayerVtblVa + kPlayerNameSetterOff,
            slot);

        unsigned char patch[kNameFetchLen];
        // TWO SHAPES, ONE SITE, SEVEN BYTES EITHER WAY (section 8d):
        //   constant (unarmed, the compiled default)  `B8 <kPlayerWideName> EB 00` - today's bytes,
        //                                             which is also what the OFF direction of the
        //                                             switch must reproduce;
        //   per player (armed)                        `E9 rel32 90 90` -> the module's name stub.
        // The stub is emitted into the SAME page as the other three, at the same time the site is
        // written, so a half-emitted stub can never be reachable: the site is written last and read
        // back, and every refusal from here on restores it.
        const bool perPlayer = NameResolveArmed() || g_productSessionRequired != 0u;
        const bool productName = g_productSessionRequired != 0u;
        const unsigned nameStubVa = g_stubVa + (productName ? kProductNameStubOff : kNameStubOff);
        int nameJmpRel = 0;
        char gotStubN[3 * 40];
        gotStubN[0] = '\0';
        if (perPlayer) {
            unsigned char nameStub[kProductNameStubLen];
            bool nameStubOk = false;
            unsigned nameStubLen = 0u;
            if (productName) {
                EmitProductNameStub(nameStub, g_stubVa, nameStubVa, kNameResumeVa,
                                    kNativeNameResolverVa);
                nameStubLen = kProductNameStubLen;
                nameStubOk = ProductNameStubHandlerSlotMatches(g_stubVa) &&
                    Rel32Fits(nameStubVa + kProductNameResumeJmpOff, kNameResumeVa, &nameJmpRel);
            } else {
                EmitNameStub(nameStub, g_stubVa, nameStubVa, kNameResumeVa, &nameJmpRel);
                nameStubLen = kNameStubLen;
                nameStubOk = NameStubHandlerSlotMatches(g_stubVa) &&
                    Rel32Fits(nameStubVa + kNameStubJmpOff, kNameResumeVa, &nameJmpRel);
            }
            if (!nameStubOk || !Rel32Fits(kNameFetchVa, nameStubVa, &nameJmpRel)) {
                RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                RecordFailedInstallRollback(im);
                if (live) FreeStubPage();
                SetRefuse(kRejectNameStub); ++g_refused;
                Log("SCN refuse guard=%s site=0x%08X stub=0x%08X (the per-player name stub does not "
                    "reach the site or the resume point)", kRejectNameStub, kNameFetchVa, nameStubVa);
                return false;
            }
            const unsigned stubOff = productName ? kProductNameStubOff : kNameStubOff;
            const unsigned handlerOff = productName ? kProductNameHandlerSlot : kNameHandlerSlot;
            memcpy(page + stubOff, nameStub, nameStubLen);
            PutU32(page + handlerOff, (unsigned)(ULONG_PTR)NameHandlerAddress());
            FlushInstructionCache(GetCurrentProcess(), page + stubOff, nameStubLen);
            OptionalInstallHexOf(im, page + stubOff, nameStubLen, gotStubN, sizeof(gotStubN));
            ++g_stubs;
            EmitNameJump(patch, kNameFetchVa, nameStubVa);
        } else {
            EmitNamePatch(patch, NameStringVa());
        }
        if (!WriteBytesRaw(im, kNameFetchVa, patch, kNameFetchLen)) {
            RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
            RecordFailedInstallRollback(im);
            if (live) FreeStubPage();
            SetRefuse(kRejectProtect); ++g_refused;
            Log("SCN refuse guard=%s va=0x%08X (the name patch)", kRejectProtect, kNameFetchVa);
            return false;
        }
        unsigned char back[kNameFetchLen];
        bool same = ReadBytes(im, kNameFetchVa, back, kNameFetchLen);
        for (unsigned i = 0; same && i < kNameFetchLen; ++i) same = (back[i] == patch[i]);
        char gotPatch[3 * 12];
        OptionalInstallHex(im, kNameFetchVa, kNameFetchLen, gotPatch, sizeof(gotPatch));
        if (!same) {
            RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
            RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
            RecordFailedInstallRollback(im);
            if (live) FreeStubPage();
            SetRefuse(kRejectNameBack); ++g_refused;
            Log("SCN refuse guard=%s va=0x%08X read=[%s] rollback_requested=1", kRejectNameBack, kNameFetchVa,
                gotPatch);
            return false;
        }
        ++g_readbacks;
        ++g_namePatches;
        if (perPlayer) {
            ++g_nameHooks;
            ++g_hooks;                 // the per-player shape IS a hook (`E9`), not a patch
            Log("SCN name_written va=0x%08X patch=[%s] stub_va=0x%08X stub=[%s] handler=0x%08X "
                "name_va=0x%08X name=\"AI Companion\" (PER PLAYER: the stub resolves the live "
                "Player's own slot name and falls back to this constant; the engine's own setter "
                "still applies the answer)",
                kNameFetchVa, gotPatch, nameStubVa, gotStubN, (unsigned)(ULONG_PTR)NameHandlerAddress(),
                NameStringVa());
        } else {
            Log("SCN name_written va=0x%08X patch=[%s] name_va=0x%08X name=\"AI Companion\" (the engine's "
                "own setter still applies the name; only the wild record read is gone)",
                kNameFetchVa, gotPatch, NameStringVa());
        }
    }

    // ---- the RECORD completion site: guards, stub, patch, read-back (all-or-nothing too) ---------
    {
        struct RWindow { const char* name; unsigned va; const unsigned char* bytes; unsigned len; };
        const RWindow rw[] = {
            { "rec_site", kRecSiteVa, kRecSiteBytes, kRecSiteLen },
            { "rec_cont", kRecContVa, kRecContBytes, 2u },
        };
        bool ok = true;
        for (unsigned i = 0; ok && i < sizeof(rw) / sizeof(rw[0]); ++i) {
            char got[3 * 32];
            OptionalInstallHex(im, rw[i].va, rw[i].len, got, sizeof(got));
            if (!WindowMatches(im, rw[i].va, rw[i].bytes, rw[i].len)) {
                RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                RecordFailedInstallRollback(im);
                if (live) FreeStubPage();
                SetRefuse(kRejectRecSite); ++g_refused;
                Log("SCN refuse guard=%s what=%s va=0x%08X read=[%s]", kRejectRecSite, rw[i].name,
                    rw[i].va, got);
                ok = false;
                break;
            }
            Log("SCN window %s va=0x%08X read=[%s]", rw[i].name, rw[i].va, got);
        }
        if (ok) {
            const unsigned recStubVa = g_stubVa + kRecStubOff;
            unsigned char recStub[kRecStubLen];
            int recJmp = 0;
            EmitRecStub(recStub, g_stubVa, recStubVa, kRecContVa, &recJmp);
            if (!Rel32Fits(recStubVa + kRecJmpOff, kRecContVa, &recJmp)) {
                RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                RecordFailedInstallRollback(im);
                if (live) FreeStubPage();
                SetRefuse(kRejectRel32); ++g_refused;
                Log("SCN refuse guard=%s what=rec_stub->cont", kRejectRel32);
                ok = false;
            } else {
                memcpy(page + kRecStubOff, recStub, kRecStubLen);
                PutU32(page + kRecHandlerSlot, (unsigned)(ULONG_PTR)RecHandlerAddress());
                FlushInstructionCache(GetCurrentProcess(), page + kRecStubOff, kRecStubLen);
                ++g_stubs;
                unsigned char recHook[kHookLen];
                int recHookRel = 0;
                EmitHook(recHook, kRecSiteVa, recStubVa, &recHookRel);
                if (!WriteBytesRaw(im, kRecSiteVa, recHook, kHookLen)) {
                    RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                    RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                    RecordFailedInstallRollback(im);
                    if (live) FreeStubPage();
                    SetRefuse(kRejectProtect); ++g_refused;
                    Log("SCN refuse guard=%s va=0x%08X (the record site)", kRejectProtect, kRecSiteVa);
                    ok = false;
                } else {
                    ++g_hooks;
                    unsigned char recBack[kHookLen];
                    bool same = ReadBytes(im, kRecSiteVa, recBack, kHookLen);
                    for (unsigned i = 0; same && i < kHookLen; ++i) same = (recBack[i] == recHook[i]);
                    char gotHook2[3 * 8], gotStub2[3 * 40];
                    OptionalInstallHex(im, kRecSiteVa, kHookLen, gotHook2, sizeof(gotHook2));
                    OptionalInstallHexOf(im, page + kRecStubOff, kRecStubLen, gotStub2, sizeof(gotStub2));
                    ++g_readbacks;
                    if (!same) {
                        RestoreFailedInstallBytes(im, kRecSiteVa, kRecSiteBytes, kHookLen);
                        RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                        RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                        RecordFailedInstallRollback(im);
                        if (live) FreeStubPage();
                        SetRefuse(kRejectRecBack); ++g_refused;
                        Log("SCN refuse guard=%s hook=[%s] rollback_requested=1", kRejectRecBack, gotHook2);
                        ok = false;
                    } else {
                        Log("SCN rec_written site=0x%08X hook=[%s] stub_va=0x%08X stub=[%s] "
                            "handler=0x%08X (completes records[i].+0x14 only)", kRecSiteVa, gotHook2,
                            recStubVa, gotStub2, (unsigned)(ULONG_PTR)RecHandlerAddress());
                    }
                }
            }
        }
        if (!ok) return false;
    }

    // ---- the MEMBER-COUNT latch site (site 4): guards, stub, patch, read-back (all-or-nothing) ----
    // A READ-ONLY latch: it writes no game value and calls no engine function. It exists because the
    // session-shape guard's field A (the gate's own member count) is a frame value of a function this
    // module does not hook; the getter's tail is where that same number is still in the out vector.
    {
        struct MWindow { const char* name; unsigned va; const unsigned char* bytes; unsigned len; };
        const MWindow mw[] = {
            { "mem_site", kMemSiteVa, kMemSiteBytes, kMemSiteLen },
        };
        bool ok = true;
        for (unsigned i = 0; ok && i < sizeof(mw) / sizeof(mw[0]); ++i) {
            char got[3 * 32];
            OptionalInstallHex(im, mw[i].va, mw[i].len, got, sizeof(got));
            if (!WindowMatches(im, mw[i].va, mw[i].bytes, mw[i].len)) {
                RestoreFailedInstallBytes(im, kRecSiteVa, kRecSiteBytes, kRecSiteLen);
                RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                RecordFailedInstallRollback(im);
                if (live) FreeStubPage();
                SetRefuse(kRejectMemSite); ++g_refused;
                Log("SCN refuse guard=%s what=%s va=0x%08X read=[%s]", kRejectMemSite, mw[i].name,
                    mw[i].va, got);
                ok = false;
                break;
            }
            Log("SCN window %s va=0x%08X read=[%s]", mw[i].name, mw[i].va, got);
        }
        if (ok && !MemStubHandlerSlotMatches(g_stubVa)) {
            RestoreFailedInstallBytes(im, kRecSiteVa, kRecSiteBytes, kRecSiteLen);
            RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
            RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
            RecordFailedInstallRollback(im);
            if (live) FreeStubPage();
            SetRefuse(kRejectMemSlot); ++g_refused;
            Log("SCN refuse guard=%s page=0x%08X slot=0x%08X (the stub's call would read the wrong "
                "dword)", kRejectMemSlot, g_stubVa, g_stubVa + kMemHandlerSlot);
            ok = false;
        }
        if (ok) {
            const unsigned memStubVa = g_stubVa + kMemStubOff;
            unsigned char memStub[kMemStubLen];
            EmitMemStub(memStub, g_stubVa, memStubVa);
            memcpy(page + kMemStubOff, memStub, kMemStubLen);
            PutU32(page + kMemHandlerSlot, (unsigned)(ULONG_PTR)MemHandlerAddress());
            FlushInstructionCache(GetCurrentProcess(), page + kMemStubOff, kMemStubLen);
            ++g_stubs;
            unsigned char memHook[kHookLen];
            int memHookRel = 0;
            EmitHook(memHook, kMemSiteVa, memStubVa, &memHookRel);
            if (!WriteBytesRaw(im, kMemSiteVa, memHook, kHookLen)) {
                RestoreFailedInstallBytes(im, kRecSiteVa, kRecSiteBytes, kRecSiteLen);
                RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                RecordFailedInstallRollback(im);
                if (live) FreeStubPage();
                SetRefuse(kRejectProtect); ++g_refused;
                Log("SCN refuse guard=%s va=0x%08X (the member-count latch site)", kRejectProtect,
                    kMemSiteVa);
                ok = false;
            } else {
                ++g_hooks;
                unsigned char memBack[kHookLen];
                bool same = ReadBytes(im, kMemSiteVa, memBack, kHookLen);
                for (unsigned i = 0; same && i < kHookLen; ++i) same = (memBack[i] == memHook[i]);
                char gotHook3[3 * 8], gotStub3[3 * 32];
                OptionalInstallHex(im, kMemSiteVa, kHookLen, gotHook3, sizeof(gotHook3));
                OptionalInstallHexOf(im, page + kMemStubOff, kMemStubLen, gotStub3, sizeof(gotStub3));
                ++g_readbacks;
                if (!same) {
                    RestoreFailedInstallBytes(im, kMemSiteVa, kMemSiteBytes, kHookLen);
                    RestoreFailedInstallBytes(im, kRecSiteVa, kRecSiteBytes, kRecSiteLen);
                    RestoreFailedInstallBytes(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen);
                    RestoreFailedInstallBytes(im, kSiteVa, kSiteBytes, kHookLen);
                    RecordFailedInstallRollback(im);
                    if (live) FreeStubPage();
                    SetRefuse(kRejectMemBack); ++g_refused;
                    Log("SCN refuse guard=%s hook=[%s] rollback_requested=1", kRejectMemBack, gotHook3);
                    ok = false;
                } else {
                    Log("SCN mem_written site=0x%08X getter=0x%08X hook=[%s] stub_va=0x%08X "
                        "stub=[%s] handler=0x%08X (READ-ONLY: latches the gate's own member count "
                        "from the out vector's +0x08)", kMemSiteVa, kMemGetterVa, gotHook3, memStubVa,
                        gotStub3, (unsigned)(ULONG_PTR)MemHandlerAddress());
                }
            }
        }
        if (!ok) return false;
    }

    Log("SCN written site=0x%08X hook=[%s] stub_va=0x%08X stub=[%s] handler=0x%08X",
        kSiteVa, gotHook, g_stubVa, gotStub, (unsigned)(ULONG_PTR)HandlerAddress());
    // The frozen provider snapshot supplies hero identities before row commits.
    // ...and LAST, because the operator's store decides whether it exists at all: the SPAWN-identity
    // seam (section 8e) is installed only when the identity feature is armed, and an unarmed run
    // writes not one byte at its site.
    {
        char seamDetail[192];
        const bool getRandInstalled = InstallGetRandSeam(im, live, seamDetail, sizeof(seamDetail));
#if defined(LSS_UNIFIED_RUNTIME)
        // This seam makes spawn consume the same committed hero as loading for
        // both RANDOM and CUSTOM. Product startup must not silently omit it.
        if (g_productSessionRequired != 0u && (!getRandInstalled || !g_grInstalled)) {
            if (getRandInstalled) SetRefuse("getrand_required_not_installed");
            return false;
        }
#else
        (void)getRandInstalled; // Legacy standalone treated this seam as independent.
#endif
    }
    if (g_productSessionRequired != 0u) {
        // If the final product-only site refuses, restore every earlier live hook as one install.
        // The synthetic guard chain owns its temporary image and simply fails the install.
        if (live) g_installed = true;
        if (!InstallDescriptorBuilderHook(im)) {
#if !defined(LSS_UNIFIED_RUNTIME)
            if (live) Uninstall();
#endif
            return false;
        }
    } else {
        InstallDescriptorBuilderHook(im); // records an explicit inert decision; writes no site
    }
    if (live) { ++g_installs; g_installed = true; }
    return true;
}

bool Install() {
    LogInit();
    // own_dir_steam distinguishes an accepted module-directory Steam path from
    // a path outside Steam. Refused paths remain empty and are not logged.
    Log("SCN log_boundary own_dir_steam=%u path=\"%s\" (a path carrying \\steamapps\\ or \\steam\\ "
        "is refused UNLESS it is inside this module's own directory; every other Steam path is refused before any write)",
        g_logOwnDirSteam, g_logPath[0] ? g_logPath : "(none)");
    char exe[MAX_PATH];
    exe[0] = '\0';
#if !defined(LSS_UNIFIED_RUNTIME)
    GetModuleFileNameA(0, exe, sizeof(exe));
#endif
    if (!Accessible(kImageBase, 0x1000u)) {
        SetRefuse(kRejectIdentity); ++g_refused;
        Log("SCN refuse guard=%s what=RifInstall (no image at 0x%08X in %s)", kRejectIdentity,
            kImageBase, exe);
        return false;
    }
    Image im;
    im.map = (unsigned char*)(ULONG_PTR)kImageBase;
    im.size = kSizeOfImage;
    im.reportedBase = (unsigned)(ULONG_PTR)GetModuleHandleA(0);
    im.synthetic = false;
    Log("SCN install_begin pid=%lu exe=%s", (unsigned long)GetCurrentProcessId(), exe);
    return InstallOn(im, "RifInstall");
}

void LogSummary() {
    Log("SCN summary installed=%u installs=%u hooks=%u stubs=%u readbacks=%u writes=%u "
        "inert=%u human_rows=%u runtime_refusals=%u refused=%u reverts=%u name_patches=%u "
        "name_hooks=%u rec_writes=%u rec_skips=%u type_writes=%u reason=%s runtime=%s",
        g_installed ? 1u : 0u, g_installs, g_hooks, g_stubs, g_readbacks, g_rows, g_inertSkips,
        g_humanSkips, g_runtimeRefusals, g_refused, g_reverts, g_namePatches, g_nameHooks, g_recWrites,
        g_recSkips, g_typeWrites, g_refuseReason, g_runtimeRefuse);
    Log("SCN product_session required=%u captured=%u generation=%u match_resets=%u match_rows=%u "
        "lifetime_rows=%u (generation-local caches reset only at a fresh frozen provider generation)",
        g_productSessionRequired, g_matchRuntime.CapturedForTest() ? 1u : 0u, g_matchRuntime.GenerationForTest(),
        g_productMatchResets, g_productRows, g_rows);
    Log("SCN descriptor_builder calls=%u count_route=%u policy_passthrough=%u hook_installed=%u "
        "site=0x%08X (count_route is frozen local SOLO only)", g_descriptorBuilderCalls,
        g_descriptorCountRouteCalls, g_descriptorPolicyRefusals, g_descriptorHookInstalled ? 1u : 0u,
        kDescriptorBuildSiteVa);
    // The session-shape guard (section 8b) and the member-count latch (site 4), on their own line so
    // "the shape refused" is never collapsed into the module's other refusals: one field per refusal
    // direction, plus the latch's own read counters.
    Log("SCN shape_guard calls=%u held=%u gate_member_unreadable=%u gate_member_not_one=%u "
        "session_count_unreadable=%u session_count_not_zero=%u session_zero=%u",
        g_shapeCalls, g_shapeHeld, g_shapeGateUnreadable, g_shapeGateNotOne,
        g_shapeSessionUnreadable, g_shapeSessionNotZero, g_shapeSessionZero);
    // Row-completion hold counts are separate from hero-id counts. OPEN holds its
    // name and may fill a missing race; HUMAN holds both. The held and written
    // fields are read back, and declared rows retain the required counted type.
    Log("SCN shape_kind skips=%u moved=%u runtime=%s (a row whose `ai<N>.kind` is OPEN/HUMAN keeps "
        "the engine's own WIDE NAME - no name write - while its TYPE dword is completed as before; a "
        "declared `OPEN` row's RACE IS completed from the host's own slot-0 source (it has no occupant "
        "whose selection it could contradict, and an unresolvable race is what the engine faults on), "
        "and a declared `HUMAN` row keeps its race too, because that race is its real occupant's own)",
        g_shapeKindSkips, g_shapeKindMoved, g_shapeKindRefuse);
    Log("SCN member_latch calls=%u reads=%u changes=%u unreadable=%u seen=%u last=%ld "
        "(read-only: the gate's own member count, latched at 0x%08X)",
        g_memberCountCalls, g_memberCountReads, g_memberCountChanges, g_memberCountUnreadable,
        g_memberCountSeen, g_memberCountLast, kMemSiteVa);
    // THE PER-PLAYER NAME ANSWER (section 8d), on its own line: which shape site 2 was installed in,
    // how many players took each direction, the distinct ids it was asked about, and ONE FIELD PER
    // GUARD - so "the constant answered" always says by which refusal, and a live case can prove the
    // host got his own slot name while no guard fired for him.
    {
        char ids[8 * 12];
        ids[0] = '\0';
        for (unsigned i = 0u; i < g_nameIdCount; ++i) {
            char one[16];
            wsprintfA(one, "%s0x%X", (i == 0u) ? "" : ",", g_nameIdSeen[i]);
            lstrcatA(ids, one);
        }
        Log("SCN name_resolve summary per_player=%u src=%s config=\"%s\" hook=%u attempts=%u "
            "slot_answers=%u const_answers=%u fallbacks=%u ids=%s [%s=%u %s=%u %s=%u %s=%u %s=%u "
            "%s=%u %s=%u %s=%u %s=%u] (site=0x%08X stub_va=0x%08X; read-only, writes nothing)",
            NameResolveArmed() ? 1u : 0u, g_nameResolveSrcName, g_namesConfigPath, g_nameHooks,
            g_nameAttempts, g_nameSrcSlot, g_nameSrcConst, g_nameFallbacks, ids,
            kGuardPlayerNull, g_nameCounts[0], kGuardPlayerUnread, g_nameCounts[1],
            kGuardPlayerVtbl, g_nameCounts[2], kGuardPlayerId, g_nameCounts[3],
            kGuardGi, g_nameCounts[4], kGuardSlotTable, g_nameCounts[5],
            kGuardSlotBounds, g_nameCounts[6], kGuardSlotMissing, g_nameCounts[7],
            kGuardNameUnread, g_nameCounts[8],
            kNameFetchVa, NameResolveArmed() ? (g_stubVa + kNameStubOff) : 0u);
    }
    // The AI hero-id commit (section 8c), on its own line: the setting's own source, what was
    // committed per row, and one field per refusal direction.
    Log("SCN aihero summary present=%u config=\"%s\" row1=%s row2=%s install_refuse=%s "
        "seen=%u/%u writes=%u auto_draws=%u random_draws=%u resolved_repeats=%u none_skips=%u "
        "refusals=%u runtime=%s "
        "roster_refusals=%u "
        "roster_runtime=%s ids=%u,%u roster=%u seed=0x%08X kind1=%s kind2=%s kind_seen=%u "
        "kind_skips=%u kind_refusals=%u kind_runtime=%s",
        g_aiConfigPresent ? 1u : 0u, g_aiConfigPath,
        g_aiHero[0].src, g_aiHero[1].src, g_aiInstallRefuse, g_aiHeroSeen[0], g_aiHeroSeen[1],
        g_aiHeroWrites, g_aiHeroAutoDraws, g_aiHeroRandomDraws, g_aiHeroResolvedRepeats,
        g_aiHeroNoneSkips, g_aiHeroRefusals,
        g_aiHeroRefuse,
        g_aiRosterRefusals, g_aiRosterRefuse,
        g_matchRuntime.ResolvedForTest(0), g_matchRuntime.ResolvedForTest(1), g_matchRuntime.RosterForTest(), g_matchRuntime.SeedForTest(),
        g_aiKind[0].src, g_aiKind[1].src, g_aiKindSeen, g_aiKindSkips, g_aiKindRefusals,
        g_aiKindRefuse);
    // THE SPAWN-IDENTITY SEAM (section 8e), on its own line: whether it was installed, how many of
    // the engine's draws it looked at, how many it steered, and ONE FIELD PER GUARD NAME - so "it
    // did not steer" always says by which refusal. `getrand_shape` is the one direction that can
    // only be known HERE: the hero pick is identified BY its shape, so an armed slot whose draw
    // never arrived as `(1, 7)` is refused by name at report time - and it names what actually
    // happened (a changed `#heroData`) rather than leaving a silently random spawn.
    {
        unsigned armed = 0u;
        for (unsigned i = 0u; i < kTargetCount; ++i)
            if (g_matchRuntime.ResolvedForTest(i) != kAiHeroUnset) ++armed;
        const unsigned matchSteered = g_productSessionRequired != 0u ? g_productMatchSteered : g_grSteered;
        if (g_grArmed && matchSteered < armed) {
            ++g_grRefusals;
            g_grRefuse = kRejectGrShape;
            ++g_grRefuseCount[GrGuardIndex(kRejectGrShape)];
            Log("SCN getrand_refuse guard=%s why=hero_draw_never_seen armed=%u steered=%u draws=%u "
                "(the `(min=%u, range=%u)` draw this build is pinned to never arrived: the spawn "
                "keeps the mission's own roll)", kRejectGrShape, armed, matchSteered, g_grHeroDraws,
                kHeroOrdinalMin, kHeroOrdinalRange);
        }
        Log("SCN getrand summary armed=%u installed=%u calls=%u hero_draws=%u hero_draws_lifetime=%u "
            "steered=%u steered_match=%u passed=%u "
            "slots=%u,%u ids=%u,%u ordinals=%u,%u refusals=%u runtime=%s cont=%s site=0x%08X "
            "[%s=%u %s=%u %s=%u %s=%u %s=%u %s=%u %s=%u]",
            g_grArmed ? 1u : 0u, g_grInstalled ? 1u : 0u, g_grCalls, g_grHeroDraws,
            g_grHeroDrawsTotal, g_grSteered, matchSteered,
            g_grPassed, g_grSteerSlot[0], g_grSteerSlot[1], g_grSteerId[0], g_grSteerId[1],
            g_grSteerOrd[0], g_grSteerOrd[1], g_grRefusals, g_grRefuse,
            g_grContDetour ? "detour" : "engine", kGetRandSiteVa,
            kGrGuardOrder[0], g_grRefuseCount[0], kGrGuardOrder[1], g_grRefuseCount[1],
            kGrGuardOrder[2], g_grRefuseCount[2], kGrGuardOrder[3], g_grRefuseCount[3],
            kGrGuardOrder[4], g_grRefuseCount[4], kGrGuardOrder[5], g_grRefuseCount[5],
            kGrGuardOrder[6], g_grRefuseCount[6]);
    }
}

void Uninstall() {
    if (g_installed && Accessible(kImageBase, 0x1000u)) {
        Image im;
        im.map = (unsigned char*)(ULONG_PTR)kImageBase;
        im.size = kSizeOfImage;
        im.reportedBase = (unsigned)(ULONG_PTR)GetModuleHandleA(0);
        im.synthetic = false;
        if (WriteBytesRaw(im, kSiteVa, kSiteBytes, kHookLen)) {
            unsigned char back[kHookLen];
            char got[3 * 8];
            bool same = ReadBytes(im, kSiteVa, back, kHookLen);
            for (unsigned i = 0; same && i < kHookLen; ++i) same = (back[i] == kSiteBytes[i]);
            Hex(im, kSiteVa, kHookLen, got, sizeof(got));
            ++g_reverts;
            Log("SCN revert site=0x%08X read=[%s] exact=%u", kSiteVa, got, same ? 1u : 0u);
        } else {
            Log("SCN revert FAILED site=0x%08X (the engine bytes were not restored)", kSiteVa);
        }
        FreeStubPage();
        g_installed = false;
        // the (a0)/(a1) name site goes back too, read back byte for byte - the SAME seven original
        // bytes whether the site was installed as the constant or as the per-player jump (section 8d)
        if (WriteBytesRaw(im, kNameFetchVa, kNameFetchBytes, kNameFetchLen)) {
            unsigned char back[kNameFetchLen];
            char got[3 * 12];
            bool same = ReadBytes(im, kNameFetchVa, back, kNameFetchLen);
            for (unsigned i = 0; same && i < kNameFetchLen; ++i) same = (back[i] == kNameFetchBytes[i]);
            Hex(im, kNameFetchVa, kNameFetchLen, got, sizeof(got));
            ++g_reverts;
            Log("SCN revert name_site=0x%08X read=[%s] exact=%u", kNameFetchVa, got, same ? 1u : 0u);
        } else {
            Log("SCN revert FAILED name_site=0x%08X (the engine bytes were not restored)", kNameFetchVa);
        }
        // ...and the record-completion site
        if (WriteBytesRaw(im, kRecSiteVa, kRecSiteBytes, kRecSiteLen)) {
            unsigned char back[kRecSiteLen];
            char got[3 * 12];
            bool same = ReadBytes(im, kRecSiteVa, back, kRecSiteLen);
            for (unsigned i = 0; same && i < kRecSiteLen; ++i) same = (back[i] == kRecSiteBytes[i]);
            Hex(im, kRecSiteVa, kRecSiteLen, got, sizeof(got));
            ++g_reverts;
            Log("SCN revert rec_site=0x%08X read=[%s] exact=%u", kRecSiteVa, got, same ? 1u : 0u);
        } else {
            Log("SCN revert FAILED rec_site=0x%08X (the engine bytes were not restored)", kRecSiteVa);
        }
        // ...and the READ-ONLY member-count latch site (site 4)
        if (WriteBytesRaw(im, kMemSiteVa, kMemSiteBytes, kMemSiteLen)) {
            unsigned char back[kMemSiteLen];
            char got[3 * 12];
            bool same = ReadBytes(im, kMemSiteVa, back, kMemSiteLen);
            for (unsigned i = 0; same && i < kMemSiteLen; ++i) same = (back[i] == kMemSiteBytes[i]);
            Hex(im, kMemSiteVa, kMemSiteLen, got, sizeof(got));
            ++g_reverts;
            Log("SCN revert mem_site=0x%08X read=[%s] exact=%u", kMemSiteVa, got, same ? 1u : 0u);
        } else {
            Log("SCN revert FAILED mem_site=0x%08X (the engine bytes were not restored)", kMemSiteVa);
        }
        if (g_descriptorHookInstalled) {
            if (WriteBytesRaw(im, kDescriptorBuildSiteVa, kDescriptorBuildSiteBytes,
                              sizeof(kDescriptorBuildSiteBytes))) {
                unsigned char back[sizeof(kDescriptorBuildSiteBytes)];
                bool same = ReadBytes(im, kDescriptorBuildSiteVa, back, sizeof(back));
                for (unsigned i = 0u; same && i < sizeof(back); ++i)
                    same = back[i] == kDescriptorBuildSiteBytes[i];
                char got[3 * 8];
                Hex(im, kDescriptorBuildSiteVa, sizeof(back), got, sizeof(got));
                ++g_reverts;
                g_descriptorHookInstalled = false;
                Log("SCN revert descriptor_builder_site=0x%08X read=[%s] exact=%u",
                    kDescriptorBuildSiteVa, got, same ? 1u : 0u);
            } else {
                Log("SCN revert FAILED descriptor_builder_site=0x%08X (the engine bytes were not restored)",
                    kDescriptorBuildSiteVa);
            }
        }
        // ...and the SPAWN-IDENTITY seam (section 8e), ONLY when it was installed: an unarmed run
        // never wrote there, and "the OFF direction writes nothing" includes not writing the
        // engine's own bytes back over themselves.
        if (g_grInstalled) {
            if (WriteBytesRaw(im, kGetRandSiteVa, kGetRandSiteBytes, kGetRandSiteLen)) {
                unsigned char back[kGetRandSiteLen];
                char got[3 * 16];
                bool same = ReadBytes(im, kGetRandSiteVa, back, kGetRandSiteLen);
                for (unsigned i = 0; same && i < kGetRandSiteLen; ++i)
                    same = (back[i] == kGetRandSiteBytes[i]);
                Hex(im, kGetRandSiteVa, kGetRandSiteLen, got, sizeof(got));
                ++g_reverts;
                g_grInstalled = false;
                g_grArmed = false;
                Log("SCN revert getrand_site=0x%08X read=[%s] exact=%u (the engine's own `subss "
                    "xmm1,xmm3 ; cvttss2si eax,xmm1` is back in place)", kGetRandSiteVa, got,
                    same ? 1u : 0u);
            } else {
                Log("SCN revert FAILED getrand_site=0x%08X (the engine bytes were not restored)",
                    kGetRandSiteVa);
            }
        }
    }
    Log("SCN session_state_written rows=%u slots=%u total_writes=%u (slot fields are session state and "
        "are NOT reverted)", g_rows, g_lastSlotCount, g_rows);
    LogSummary();
}

} // namespace scn

// ===========================================================================
// 10. the self-tests (run in the 32-bit host, on synthetic state)
// ===========================================================================
namespace scn {

extern "C" void scn_fake_narrow_probe();     // the synthetic writers, in scenario_thunks.S
extern "C" void scn_fake_wide_probe();
extern "C" unsigned g_fakeNarrowCalls;       // they count themselves, so "written" is observable
extern "C" unsigned g_fakeWideCalls;

// --- the synthetic GameInfo the logic test drives ---------------------------------------------
struct Synth {
    unsigned char* gi;
    unsigned char* base;
    unsigned count;
};

unsigned char g_synth[0x1000];

char g_raceText[32];
wchar_t g_wideText[4][32];

void ZeroSynth(Synth* s) {
    memset(g_synth, 0, sizeof(g_synth));
    s->gi = g_synth;
    s->base = g_synth + 0x100;
    s->count = 8u;
    *(unsigned*)(s->gi + kGiSlotsPtr) = (unsigned)(ULONG_PTR)s->base;
    *(unsigned*)(s->gi + kGiSlotCount) = s->count;
    // The engine's own shape for the rows below the host: row 1 is a spare/computer row (type 1), row 2
    // is the "closed AI" row (type 8, counted by nobody) and rows 3..7 are the pristine unused rows
    // (type 7) - exactly what our live census reads. Slot 0 stays type 0: the local human, never
    // written. The vanilla-shape rule completes rows 1..7 to counted computers.
    *(unsigned*)(s->base + 1u * kSlotStride + kSlotType) = 1u;
    *(unsigned*)(s->base + 2u * kSlotStride + kSlotType) = 8u;
    for (unsigned r = 3u; r < s->count; ++r) {
        *(unsigned*)(s->base + r * kSlotStride + kSlotType) = 7u;
    }
}

unsigned SlotAddr(const Synth& s, unsigned i) {
    return (unsigned)(ULONG_PTR)(s.base + i * kSlotStride);
}

// Emulate the two fields of an "already identified" or "empty" row.
void SetRace(unsigned slot, char* text) { *(char**)(ULONG_PTR)(slot + kSlotRaceName) = text; }
void SetWide(unsigned slot, const wchar_t* text) {
    *(const wchar_t**)(ULONG_PTR)(slot + kSlotWideName) = text;
}
// The engine's own spare/computer type. A row with type 0 is the LOCAL HUMAN and is never written -
// which is exactly what case 4 checks, so every synthetic AI row must carry a non-zero type.
void SetAiType(unsigned slot, unsigned type) { *(unsigned*)(ULONG_PTR)(slot + kSlotType) = type; }

// A test-only seam. The per-slot write cap is per SESSION (in the game the module sees one session
// per process), and the self-test drives several synthetic sessions in one process, so it resets the
// session state between cases. It can only ever make the host write MORE; the game never calls it.
void ResetSession() {
    for (unsigned i = 0; i < 16u; ++i) { g_slotWrites[i] = 0u; g_inertLogged[i] = false; }
    for (unsigned i = 0; i < 16u; ++i) g_productSlotWrites[i] = 0u;
    g_productRows = 0u;
    g_productMatchResets = 0u;
    // ... and the row completion's own hold: its INPUT is the declaration, which the case
    // sets itself, so a case cannot inherit another case's held row by accident.
    g_shapeKindSkips = 0u;
    g_shapeKindMoved = 0u;
    g_shapeKindRefuse = "none";
    for (unsigned i = 0; i < 16u; ++i) g_shapeKindLogged[i] = false;
    g_rows = 0u;
    g_humanSourceLogged = false;
    g_capLogged = false;
    g_runtimeRefusals = 0u;
    g_inertSkips = 0u;
    g_humanSkips = 0u;
    g_censusLogged = false;
    g_rowCensusLogged = false;
    g_typeWrites = 0u;
    g_shapeLogged = false;
    g_recLogged = false;
    g_recWrites = 0u;
    g_recSkips = 0u;
    g_computerRaceFallbackUsed = false;
    g_computerRaceRecordIndex = 0xFFFFFFFFu;
    // the session-shape guard's counters (its INPUTS - the latch and the session table - are set by
    // the case itself, so a case cannot inherit another case's shape by accident)
    g_shapeCalls = 0u; g_shapeHeld = 0u; g_shapeGateUnreadable = 0u; g_shapeGateNotOne = 0u;
    g_shapeSessionUnreadable = 0u; g_shapeSessionNotZero = 0u; g_shapeSessionZero = 0u;
    // the AI hero-id commit's own counters (its INPUT - the operator's choice - is set by the case)
    g_aiHeroSeen[0] = 0u; g_aiHeroSeen[1] = 0u;
    g_aiHeroWrites = 0u; g_aiHeroNoneSkips = 0u; g_aiHeroRefusals = 0u; g_aiHeroRefuse = "none";
    g_aiRosterRefusals = 0u; g_aiRosterRefuse = "none";
    g_aiRosterOutOverride = 0u; g_aiRosterOutOverrideOn = false;
    g_matchRuntime.ResetIdentity();
    g_aiHeroAutoDraws = 0u;
    g_aiHeroRandomDraws = 0u;
    g_aiHeroResolvedRepeats = 0u;
    g_aiHeroLogged = false;
    g_grHeroDraws = 0u; g_grHeroDrawsTotal = 0u;
    g_grSteered = 0u; g_productMatchSteered = 0u;
    g_grSteerSlot[0] = g_grSteerSlot[1] = 0u;
    g_grSteerId[0] = g_grSteerId[1] = 0u;
    g_grSteerOrd[0] = g_grSteerOrd[1] = 0u;
    // Reset the per-slot kind counters for each self-test case.
    g_aiKindSeen = 0u; g_aiKindSkips = 0u; g_aiKindRefusals = 0u; g_aiKindRefuse = "none";
}

// Runtime product matches share one DLL lifetime. A newly frozen provider generation is the
// proven boundary: discard only per-match row/identity/RNG caches there, while cumulative counters,
// refusal totals, and one-shot diagnostics remain available in the process summary. In particular,
// this does not re-read the mutable player store and does not perform allocation in any hook.
void ResetProductMatch() {
    for (unsigned i = 0u; i < 16u; ++i) g_productSlotWrites[i] = 0u;
    g_productRows = 0u;
    g_matchRuntime.ResetIdentity();
    g_aiHeroLogged = false;
    g_grHeroDraws = 0u;
    g_productMatchSteered = 0u;
    g_grSteerSlot[0] = g_grSteerSlot[1] = 0u;
    g_grSteerId[0] = g_grSteerId[1] = 0u;
    g_grSteerOrd[0] = g_grSteerOrd[1] = 0u;
    g_grLastGuard = "none";
    g_grSteerLogged = false;
    g_grLinesWritten = 0u;
    g_computerRaceFallbackUsed = false;
    g_computerRaceRecordIndex = 0xFFFFFFFFu;
    ++g_productMatchResets;
}

// --- the AI hero-id commit's test seams --------------------------------------------------------
// The host is not the engine, so it cannot call the engine's hero-group accessor (the same reason
// the two writers have synthetic targets) and it does not own the operator's file: a case sets the
// parsed choice directly. `installRefuse` is the install-time refusal the loader would have set.
void SetAiHeroForTest(unsigned row1, unsigned row2, bool row1Seen, bool row2Seen,
                      bool row1Parsed, bool row2Parsed) {
    g_aiHero[0].value = row1; g_aiHero[0].seen = row1Seen; g_aiHero[0].parsed = row1Parsed;
    g_aiHero[0].src = row1Parsed ? (row1Seen ? "file" : "unset") : "config_malformed";
    g_aiHero[1].value = row2; g_aiHero[1].seen = row2Seen; g_aiHero[1].parsed = row2Parsed;
    g_aiHero[1].src = row2Parsed ? (row2Seen ? "file" : "unset") : "config_malformed";
    g_aiConfigLoaded = true;
    g_aiConfigPresent = row1Seen || row2Seen;
    g_aiInstalls = 0u;
    g_aiInstallRefuse = "none";
    g_matchRuntime.RosterForTest() = 0u;
    g_matchRuntime.SeedForTest() = 0u;
    // Reset both slot-kind declarations to absent for the next self-test case.
    AiKindChoiceDefault(&g_aiKind[0]);
    AiKindChoiceDefault(&g_aiKind[1]);
}
// The same seam, one row at a time: a case that must isolate ONE row's refusal (a value only row 1
// carries, so the pair check of the other row cannot stand in front of it) sets `none` on the other.
void SetAiHeroForTestRow(unsigned row, unsigned value, bool seen, bool parsed) {
    if (row > 1u) return;
    AiHeroChoice& c = g_aiHero[row];
    c.value = value; c.seen = seen; c.parsed = parsed;
    c.src = parsed ? (seen ? "file" : "unset") : "config_malformed";
    g_aiConfigLoaded = true;
    g_aiConfigPresent = true;
    g_aiInstalls = 0u;
    g_aiInstallRefuse = "none";
    g_matchRuntime.RosterForTest() = 0u;
    g_matchRuntime.SeedForTest() = 0u;
    AiKindChoiceDefault(&g_aiKind[0]);
    AiKindChoiceDefault(&g_aiKind[1]);
}
void SetAiRosterForTest(unsigned count, bool on) {
    g_aiRosterOverride = count;
    g_aiRosterOverrideOn = on;
}
// The roster out-parameter test seam can supply an invalid pointer; with the
// seam disabled the helper uses its normal parameter.
void SetAiRosterOutForTest(unsigned value, bool on) {
    g_aiRosterOutOverride = value;
    g_aiRosterOutOverrideOn = on;
}
void SetAiSeedForTest(unsigned seed, bool on) {
    g_aiSeedOverride = seed;
    g_aiSeedOverrideOn = on;
}
unsigned AiHeroWrittenId(unsigned row) { return (row < 2u) ? g_matchRuntime.ResolvedForTest(row) : kAiHeroUnset; }
unsigned AiHeroWriteCount() { return g_aiHeroWrites; }
unsigned AiHeroRefusalCount() { return g_aiHeroRefusals; }
const char* AiHeroRefusalName() { return g_aiHeroRefuse; }
unsigned AiHeroAutoDrawCount() { return g_aiHeroAutoDraws; }
unsigned AiHeroRandomDrawCount() { return g_aiHeroRandomDraws; }
unsigned AiHeroResolvedRepeatCount() { return g_aiHeroResolvedRepeats; }
unsigned AiHeroNoneSkipCount() { return g_aiHeroNoneSkips; }
// The one predicate both ends of the identity use: exported for the self-test's own assertion that
// a DECLARED slot resolves (and therefore arms the seam) while a declaration that forbids an id
// does not - measured through the production function and not through a copy of its rule.
bool AiRowResolvesForTest(unsigned k) { return AiRowResolves(k); }
// ---- the SPAWN-IDENTITY seam's test seams (section 8e) ------------------------------------------
// The seam's state is the module's own, so a case can set it directly - except the ROW, which is
// read through the same guarded `GameInfo` walk the live path uses (the fixture at the engine's own
// container address is what proves that walk). `armed` is the committed set, `roster` the id space.
void SetGetRandForTest(unsigned roster, unsigned id1, unsigned id2) {
    g_matchRuntime.RosterForTest() = roster;
    g_matchRuntime.RosterReadForTest() = true;
    g_matchRuntime.ResolvedForTest(0) = id1;
    g_matchRuntime.ResolvedForTest(1) = id2;
    g_grArmed = true;
    g_grInstalled = true;
    g_grCalls = 0u; g_grPassed = 0u; g_grHeroDraws = 0u; g_grHeroDrawsTotal = 0u;
    g_grSteered = 0u; g_productMatchSteered = 0u;
    g_grSteerSlot[0] = g_grSteerSlot[1] = 0u;
    g_grSteerId[0] = g_grSteerId[1] = 0u;
    g_grSteerOrd[0] = g_grSteerOrd[1] = 0u;
    g_grRefusals = 0u; g_grRefuse = "none"; g_grLastGuard = "none";
    g_grSteerLogged = false; g_grPassLogged = false; g_grLinesWritten = kGetRandMaxLines;
    for (unsigned i = 0u; i < 7u; ++i) g_grRefuseCount[i] = 0u;
}
// The self-test's row seam: it replaces the `slot+0x1C` word the handler reads (the fixture is
// still mapped and still has to be readable - only the VALUE's source is forced).
void SetGetRandRowForTest(unsigned value, bool on) {
    g_grRowOverride = value;
    g_grRowOverrideOn = on;
}
void SetGetRandDisarmedForTest() { g_grArmed = false; g_grInstalled = false; }
unsigned GetRandSteeredCount() { return g_grSteered; }
unsigned GetRandHeroDrawCount() { return g_grHeroDraws; }
unsigned GetRandPassedCount() { return g_grPassed; }
unsigned GetRandRefusalCount() { return g_grRefusals; }
const char* GetRandRefusalName() { return g_grRefuse; }
// The roster READ's own counter and name: they separate "the read refused" from "the row refused",
// which is the difference between an unreadable group and an out-parameter that cannot be honoured.
unsigned AiRosterRefusalCount() { return g_aiRosterRefusals; }
const char* AiRosterRefusalName() { return g_aiRosterRefuse; }
void SetAiInstallRefuseForTest(const char* why) {
    g_aiInstalls = (why && why[0] && lstrcmpA(why, "none") != 0) ? 1u : 0u;
    g_aiInstallRefuse = g_aiInstalls ? why : "none";
}
// The self-test kind seam resets both rows before setting declarations, so
// each case is independent of the operator-owned store and earlier cases.
void SetAiKindForTest(unsigned k1, bool seen1, const char* why1, unsigned k2, bool seen2,
                      const char* why2) {
    g_aiKind[0].value = k1; g_aiKind[0].seen = seen1;
    g_aiKind[0].why = (why1 && why1[0]) ? why1 : "none";
    g_aiKind[0].src = seen1 ? (k1 == kAiKindInert ? g_aiKind[0].why : "file") : "unset";
    g_aiKind[1].value = k2; g_aiKind[1].seen = seen2;
    g_aiKind[1].why = (why2 && why2[0]) ? why2 : "none";
    g_aiKind[1].src = seen2 ? (k2 == kAiKindInert ? g_aiKind[1].why : "file") : "unset";
}
void ClearAiKindForTest() { SetAiKindForTest(kAiKindAbsent, false, "none", kAiKindAbsent, false, "none"); }
unsigned AiKindSeenCount() { return g_aiKindSeen; }
unsigned AiKindSkipCount() { return g_aiKindSkips; }
unsigned AiKindRefusalCount() { return g_aiKindRefusals; }
const char* AiKindRefusalName() { return g_aiKindRefuse; }
unsigned AiKindOfRow(unsigned row) { return (row < 2u) ? g_aiKind[row].value : kAiKindAbsent; }
// ... and the ROW COMPLETION's own hold, beside them: how many rows kept the engine's own
// race and name because their declaration is not an AI companion, and the name that was reported.
unsigned ShapeKindSkipCount() { return g_shapeKindSkips; }
// ... and the held row's READ-BACK: how many held rows the completion moved (must be 0), and the
// name a violation is refused under.
unsigned ShapeKindMovedCount() { return g_shapeKindMoved; }
const char* ShapeKindKeptRefusalName() { return kRejectShapeKept; }
const char* ShapeKindRefuseName() { return g_shapeKindRefuse; }

// --- the synthetic manager + session the shape guard reads ------------------------------------
// The guard dereferences ONE global (`g_sessionGlobalVa`, the engine's 0x01335030 in the game) and
// reads the session table's count at `[manager + 0x1908 + 0x1E0]`. The host cannot map the engine's
// own global, so the seam below points it at this block instead - the same pattern start eligibility uses for
// the party-service global, and the guard's own code path is unchanged.
unsigned char g_synthNet[0x2000];
unsigned g_synthNetGlobal = 0u;
unsigned g_synthSavedGlobal = 0u;

// `count < 0` = an unreadable session (a null manager pointer); otherwise the count word is set
// exactly where the engine keeps it.
void SetSessionForTest(int count) {
    memset(g_synthNet, 0, sizeof(g_synthNet));
    g_synthSavedGlobal = g_sessionGlobalVa;
    g_sessionGlobalVa = (unsigned)(ULONG_PTR)&g_synthNetGlobal;
    if (count < 0) {
        g_synthNetGlobal = 0u;
    } else {
        g_synthNetGlobal = (unsigned)(ULONG_PTR)g_synthNet;
        const unsigned mi = (unsigned)(ULONG_PTR)g_synthNet + kSessionMatchInternalOff;
        *(unsigned*)(ULONG_PTR)(mi + kSessionTableBaseOffset) = 0x00C0FFEEu;
        *(unsigned*)(ULONG_PTR)(mi + kSessionTableCountOffset) = (unsigned)count;
    }
    // the latch: the gate's own member count as site 4 reads it. 1 = the measured local value; 0
    // would be refused too, and `unseen` proves the unreadable direction.
    g_memberCountSeen = 1u;
    g_memberCountLast = 1;
}
void SetMemberCountForTest(unsigned seen, long count) {
    g_memberCountSeen = seen;
    g_memberCountLast = count;
}
void RestoreSessionSeam() { g_sessionGlobalVa = g_synthSavedGlobal; }

// --- the per-player NAME resolver's test seam (section 8d) ---------------------------------------
// `NameResolveForPlayer` dereferences TWO engine globals: the `GameInfo` container
// (`kGiGlobalVa`) and - through `[Player]` - the analysed `Player` vtable. The host maps neither, so
// this seam points the container global at a synthetic block. The vtable needs no seam: it is a
// CONSTANT, and the synthetic `Player` carries it, so the guard that reads it is the real guard.
// THE SELF-TEST FIXTURE, AND WHY IT MAPS THE ENGINE'S OWN ADDRESS.
//
// The resolver reads exactly ONE address that is not derived from its argument: the module's pointer
// to the engine's GameInfo container, `kGiGlobalVa`. Two ways of standing in for it were tried and
// both are MEASURED-BAD in this host:
//
//   * a `static unsigned char g_synthGi[0x2000]` in the DLL's `.bss`, addressed through the pointer:
//     the four bytes of the field came back as the value written and the 32-bit read of the same four
//     bytes came back as ZERO, at -O0 and -O2, in the module and in a standalone 32-bit probe;
//   * a `VirtualAlloc` block with the pointer stored in a module variable: `SelfTest` reads the block
//     correctly (five different read forms, all correct) and the resolver - in the SAME call, on the
//     SAME address - reads zeros, while a read of that address immediately after the call returns the
//     written value again. The harness is recycling the mapping under the handler.
//
// So the fixture does the one thing that has no indirection to go wrong: it MAPS THE ENGINE'S OWN
// ADDRESS and writes the synthetic GameInfo there. The resolver then reads exactly what it reads in
// the game - `*(0x01335A78) + 0x118` - with no seam, no override variable and no second copy of the
// value. The block is unmapped again by `RestoreNameGiSeam`.
unsigned char* g_synthGi = 0;         // the mapped block (its base IS kGiGlobalVa)

unsigned char* SynthGiBlock() { return g_synthGi; }

// Maps the engine's container-global address with room for the GameInfo it points at. A host that
// cannot map it gets 0 and the caller's case fails BY NAME instead of silently measuring the wrong
// address.
unsigned char* MapNameGiFixture(unsigned size) {
    if (g_synthGi != 0) return g_synthGi;
    // The engine's own address first; if the host has something mapped there already, a set of
    // well-separated fallbacks, and whichever one is taken becomes the address the resolver reads -
    // `NameGiGlobalAddr()` - so the fixture and the handler can never disagree about it.
    const unsigned want[5] = { kGiGlobalVa, 0x013A0000u, 0x02000000u, 0x04000000u, 0x06000000u };
    for (unsigned i = 0u; i < 5u; ++i) {
        unsigned char* p = (unsigned char*)VirtualAlloc((void*)(ULONG_PTR)want[i], size,
                                                        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (p == 0) continue;
        if ((unsigned)(ULONG_PTR)p != want[i]) { VirtualFree(p, 0, MEM_RELEASE); continue; }
        g_synthGi = p;
        g_nameGiAddr = want[i];
        Log("SCN name_fixture va=0x%08X size=0x%X engine_va=0x%08X (the self-test's synthetic GameInfo "
            "container; the resolver reads the SAME address in the host and in the game)",
            g_nameGiAddr, size, kGiGlobalVa);
        return p;
    }
    return 0;
}
void UnmapNameGiFixture() {
    if (g_synthGi) { VirtualFree(g_synthGi, 0, MEM_RELEASE); g_synthGi = 0; }
}

// The fixture maps the engine's container-global address and fills it: `[0x01335A78]` holds the
// address of the synthetic GameInfo, which is the fixture block itself. The resolver's own read -
// `*(0x01335A78) + 0x118` - therefore lands inside the block, exactly as it lands inside the engine's
// GameInfo in the game. NO module variable stands between the fixture and the resolver.
bool SetNameGiForTest(unsigned base, unsigned count) {
    unsigned char* blk = MapNameGiFixture(0x2000u);
    if (blk == 0) return false;
    memset(blk, 0, 0x2000u);
    *(unsigned*)(blk + 0) = (unsigned)(ULONG_PTR)blk;   // [0x01335A78] = the GameInfo container
    *(unsigned*)(blk + kGiInContainer + kGiSlotsPtr) = base;
    *(unsigned*)(blk + kGiInContainer + kGiSlotCount) = count;
    return true;
}
// The "no GameInfo yet" direction: the container global reads NULL, which is a NAMED refusal.
void ClearNameGiContainer() {
    if (g_synthGi) *(unsigned*)(g_synthGi + 0) = 0u;
}
void RestoreNameGiSeam() { UnmapNameGiFixture(); }
// One synthetic slot: its `+0x9C` player id and its `+0x04` wide name pointer.
void SetNameSlotForTest(unsigned slot, unsigned id, const wchar_t* name) {
    *(unsigned*)(ULONG_PTR)(slot + kSlotPlayerId) = id;
    *(const wchar_t**)(ULONG_PTR)(slot + kSlotWideName) = name;
}

int NamedFail(char* detail, unsigned cap, const char* what) {
    if (detail && cap) { lstrcpynA(detail, what, cap); }
    return 0;
}

int Check(bool ok, char* detail, unsigned cap, const char* what) {
    if (ok) return 1;
    return NamedFail(detail, cap, what);
}

// Product SOLO still creates the mission's internal GameInfo roles. Its two OPEN declarations
// complete missing type/race fields while preserving the engine's names and the host's selection.
int ProductSoloRowsSelfTest() {
    char detail[256] = { 0 };
    const unsigned savedSessionGlobal = g_sessionGlobalVa;
    const unsigned savedMemberSeen = g_memberCountSeen;
    const long savedMemberLast = g_memberCountLast;
    const unsigned savedNarrowTarget = g_narrowTarget, savedWideTarget = g_wideTarget;
    const unsigned savedFakeNarrowCalls = g_fakeNarrowCalls, savedFakeWideCalls = g_fakeWideCalls;
    unsigned char savedSynth[sizeof(g_synth)];
    memcpy(savedSynth, g_synth, sizeof(g_synth));

    Synth solo;
    ResetSession();
    ZeroSynth(&solo);
    SetSessionForTest(0);
    SetRace(SlotAddr(solo, 0), g_raceText);
    SetWide(SlotAddr(solo, 0), L"Host's selected hero");
    const unsigned host = SlotAddr(solo, 0);
    const unsigned hostType = *(unsigned*)(ULONG_PTR)(host + kSlotType);
    const char* const hostRace = *(char**)(ULONG_PTR)(host + kSlotRaceName);
    const wchar_t* const hostName = *(const wchar_t**)(ULONG_PTR)(host + kSlotWideName);
    *(unsigned*)(ULONG_PTR)(host + kSlotRaceId) = 0x21u;
    *(unsigned*)(ULONG_PTR)(host + kSlotHeroId) = 0x37u;
    const unsigned hostRaceId = *(unsigned*)(ULONG_PTR)(host + kSlotRaceId);
    const unsigned hostHeroId = *(unsigned*)(ULONG_PTR)(host + kSlotHeroId);

    static wchar_t openName1[] = L"Easy Computer Player ?#2";
    static wchar_t openName2[] = L"Easy Computer Player ?#3";
    SetWide(SlotAddr(solo, 1), openName1);
    SetWide(SlotAddr(solo, 2), openName2);
    SetRace(SlotAddr(solo, 2), (char*)"Unknown_Race");
    const wchar_t* const openName1Before = *(const wchar_t**)(ULONG_PTR)(SlotAddr(solo, 1) + kSlotWideName);
    const wchar_t* const openName2Before = *(const wchar_t**)(ULONG_PTR)(SlotAddr(solo, 2) + kSlotWideName);
    g_fakeNarrowCalls = 0u;
    g_fakeWideCalls = 0u;
    const unsigned heldBefore = g_productSessionHeld;

    ScnOnSync((unsigned)(ULONG_PTR)solo.gi);

    unsigned humans = 0u, computers = 0u, other = 0u;
    bool allComputerRaces = true;
    for (unsigned r = 0u; r < solo.count; ++r) {
        const unsigned slot = SlotAddr(solo, r);
        const unsigned type = *(unsigned*)(ULONG_PTR)(slot + kSlotType);
        if (type == kTypeHumanLocal || type == kTypeHumanRemote) ++humans;
        else if (type == kTypeComputerHost || type == kTypeComputerClient) ++computers;
        else ++other;
        if (r != 0u) {
            const char* const race = *(char**)(ULONG_PTR)(slot + kSlotRaceName);
            if (!race || lstrcmpA(race, g_raceText) != 0) allComputerRaces = false;
        }
    }
    const unsigned open1 = SlotAddr(solo, 1), open2 = SlotAddr(solo, 2);
    const bool openNamesKept =
        *(const wchar_t**)(ULONG_PTR)(open1 + kSlotWideName) == openName1Before &&
        *(const wchar_t**)(ULONG_PTR)(open2 + kSlotWideName) == openName2Before &&
        lstrcmpW(openName1Before, openName1) == 0 && lstrcmpW(openName2Before, openName2) == 0;
    const bool hostKept = *(unsigned*)(ULONG_PTR)(host + kSlotType) == hostType &&
        *(char**)(ULONG_PTR)(host + kSlotRaceName) == hostRace &&
        *(const wchar_t**)(ULONG_PTR)(host + kSlotWideName) == hostName &&
        *(unsigned*)(ULONG_PTR)(host + kSlotRaceId) == hostRaceId &&
        *(unsigned*)(ULONG_PTR)(host + kSlotHeroId) == hostHeroId;
    int ok = 1;
    if (!Check(g_matchRuntime.CapturedForTest() && g_matchRuntime.GenerationForTest() == 5u &&
               g_productSessionHeld == heldBefore && g_productRows == 7u && g_rows == 7u,
               detail, sizeof(detail), "frozen SOLO snapshot completes seven simulation rows")) ok = 0;
    if (ok && !Check(humans == 1u && computers == 7u && other == 0u &&
                     g_shapeLogged && allComputerRaces,
                     detail, sizeof(detail), "SOLO GameInfo has one human and seven raced computers")) ok = 0;
    if (ok && !Check(g_fakeNarrowCalls == 7u && g_fakeWideCalls == 5u &&
                     g_typeWrites == 6u && g_shapeKindSkips == 2u &&
                     g_shapeKindMoved == 0u,
                     detail, sizeof(detail), "OPEN rows complete type/race without name writes")) ok = 0;
    if (ok && !Check(openNamesKept &&
                     *(char**)(ULONG_PTR)(open1 + kSlotRaceName) == g_raceText &&
                     *(char**)(ULONG_PTR)(open2 + kSlotRaceName) == g_raceText &&
                     *(unsigned*)(ULONG_PTR)(open1 + kSlotType) == kTypeComputerHost &&
                     *(unsigned*)(ULONG_PTR)(open2 + kSlotType) == kTypeComputerHost,
                     detail, sizeof(detail), "declared OPEN names stay unchanged as type/race are completed")) ok = 0;
    if (ok && !Check(hostKept, detail, sizeof(detail), "host identity fields remain byte-for-byte unchanged")) ok = 0;
    Log("SCN product_solo_roles selftest=%s rows=%u humans=%u computers=%u open_names_kept=%u "
        "host_identity_kept=%u type_writes=%u race_writes=%u name_writes=%u detail=\"%s\"",
        ok ? "PASS" : "FAIL", g_productRows, humans, computers, openNamesKept ? 1u : 0u,
        hostKept ? 1u : 0u, g_typeWrites, g_fakeNarrowCalls, g_fakeWideCalls,
        detail[0] ? detail : "none");

    RestoreSessionSeam();
    g_sessionGlobalVa = savedSessionGlobal;
    g_memberCountSeen = savedMemberSeen;
    g_memberCountLast = savedMemberLast;
    g_narrowTarget = savedNarrowTarget;
    g_wideTarget = savedWideTarget;
    g_fakeNarrowCalls = savedFakeNarrowCalls;
    g_fakeWideCalls = savedFakeWideCalls;
    memcpy(g_synth, savedSynth, sizeof(g_synth));
    return ok;
}

// Drives the REAL handler on a synthetic slot table, with the REAL thunks pointed at the synthetic
// writers, so the calling convention is executed rather than asserted.
int SelfTest(char* detail, unsigned cap) {
    LogInit();
    g_wideTarget = (unsigned)(ULONG_PTR)&scn_fake_wide_probe;
    g_narrowTarget = (unsigned)(ULONG_PTR)&scn_fake_narrow_probe;
    lstrcpynA(g_raceText, "race_eldar", sizeof(g_raceText));
    // Set the synthetic local shape: one gate member and a zero session count.
    SetSessionForTest(0);

    // --- case 1: the human has a race, slots 1 and 2 are empty ---------------------------------
    Synth s;
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), g_raceText);                      // the human's slot: source, type 0
    SetWide(SlotAddr(s, 0), L"Local Human");
    const unsigned before0race = (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 0) + kSlotRaceName);
    const unsigned before0wide = (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 0) + kSlotWideName);
    const unsigned before0type = *(unsigned*)(ULONG_PTR)(SlotAddr(s, 0) + kSlotType);
    g_rows = 0;
    g_fakeNarrowCalls = 0u;
    g_fakeWideCalls = 0u;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(g_rows == 7u, detail, cap, "case1: every non-human row completed (7 of 7)")) return 0;
    if (!Check(g_fakeNarrowCalls == 7u && g_fakeWideCalls == 7u, detail, cap,
               "case1: each row was written through BOTH engine writers, once each")) return 0;
    if (!Check((unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 0) + kSlotRaceName) == before0race,
               detail, cap, "case1: the HUMAN's race field is byte-for-byte untouched")) return 0;
    if (!Check((unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 0) + kSlotWideName) == before0wide,
               detail, cap, "case1: the HUMAN's name field is byte-for-byte untouched")) return 0;
    if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s, 0) + kSlotType) == before0type,
               detail, cap, "case1: the HUMAN's type field is untouched")) return 0;
    for (unsigned k = 0; k < kTargetCount; ++k) {
        const unsigned slot = SlotAddr(s, kTargetSlots[k]);
        char* race = *(char**)(ULONG_PTR)(slot + kSlotRaceName);
        wchar_t* wide = *(wchar_t**)(ULONG_PTR)(slot + kSlotWideName);
        if (!Check(race != 0 && lstrcmpA(race, g_raceText) == 0, detail, cap,
                   "case1: the AI row's race name is the human's own resolvable name")) return 0;
        if (!Check(wide != 0 && lstrcmpW(wide, kCompanion[k]) == 0, detail, cap,
                   "case1: the AI row's name is the per-row companion name")) return 0;
        if (!Check(*(unsigned*)(ULONG_PTR)(slot + kSlotType) != 0u, detail, cap,
                   "case1: the AI row's type was not rewritten")) return 0;
    }

    // --- case 2: both rows already carry an identity -> NOTHING is written ---------------------
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), g_raceText);
    SetWide(SlotAddr(s, 0), L"Local Human");
    SetRace(SlotAddr(s, 1), (char*)"race_ork");
    SetWide(SlotAddr(s, 1), L"Player Two");
    SetRace(SlotAddr(s, 2), (char*)"race_marine");
    SetWide(SlotAddr(s, 2), L"Player Three");
    // ...and every remaining row carries a counted type and an identity too: this is the vanilla-shaped
    // table the module must leave byte-for-byte alone.
    for (unsigned r = 2u; r < s.count; ++r) {
        SetAiType(SlotAddr(s, r), (r == 2u) ? 8u : 1u);
        if (r > 2u) { SetRace(SlotAddr(s, r), (char*)"race_eldar"); SetWide(SlotAddr(s, r), L"NPC"); }
    }
    SetAiType(SlotAddr(s, 2), 1u);
    const unsigned r1 = (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotRaceName);
    const unsigned w1 = (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotWideName);
    const unsigned r2 = (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotRaceName);
    const unsigned w2 = (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotWideName);
    g_rows = 0;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(g_rows == 0u, detail, cap, "case2: a fully identified party is left alone")) return 0;
    if (!Check((unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotRaceName) == r1 &&
               (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotWideName) == w1 &&
               (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotRaceName) == r2 &&
               (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotWideName) == w2,
               detail, cap, "case2: both rows' four pointers are unchanged")) return 0;

    // --- case 3: a row that has a NAME but no race is completed (the vanilla "AI" default) -----
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), g_raceText);
    SetWide(SlotAddr(s, 0), L"Local Human");
    SetWide(SlotAddr(s, 1), (wchar_t*)L"AI");                 // FUN_0044CC8F's own spare default
    SetRace(SlotAddr(s, 1), 0);                               // ...and no race: the empty LS row
    g_rows = 0;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(g_rows == 7u, detail, cap, "case3: the rows without a race are completed (7 of 7)")) return 0;

    // --- case 4: a second HUMAN row (type 0) is never written ----------------------------------
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), g_raceText);
    SetWide(SlotAddr(s, 0), L"Local Human");
    *(unsigned*)(ULONG_PTR)(SlotAddr(s, 1) + kSlotType) = 0u;   // both rows below are human rows
    *(unsigned*)(ULONG_PTR)(SlotAddr(s, 2) + kSlotType) = 0u;
    g_rows = 0;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(g_rows == 5u, detail, cap,
               "case4: only the non-human rows were completed (rows 3..7), never a type-0 row")) return 0;
    if (!Check((unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotRaceName) == 0u &&
               (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotRaceName) == 0u,
               detail, cap, "case4: both human rows' fields are still NULL")) return 0;

    // --- case 5: the refusals, each by name, each writing nothing ------------------------------
    g_runtimeRefusals = 0;
    g_rows = 0;
    Complete(0u);
    if (!Check(g_runtimeRefuse && lstrcmpA(g_runtimeRefuse, "gi_null") == 0, detail, cap,
               "case5: gi=0 refuses as gi_null")) return 0;
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), g_raceText);
    SetWide(SlotAddr(s, 0), L"Local Human");
    *(unsigned*)(s.gi + kGiSlotCount) = 2u;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(lstrcmpA(g_runtimeRefuse, "slot_count") == 0 && g_rows == 0u, detail, cap,
               "case5: a two-slot table refuses as slot_count and writes nothing")) return 0;
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), 0);                               // the human has no race: no source
    SetWide(SlotAddr(s, 0), L"Local Human");
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(lstrcmpA(g_runtimeRefuse, "human_race_empty") == 0 && g_rows == 0u, detail, cap,
               "case5: an empty human race name refuses and writes nothing")) return 0;
    ResetSession();
    ZeroSynth(&s);
    {
        char sentinel[16];
        memcpy(sentinel, kUnknownRaceBytes, sizeof(kUnknownRaceBytes));
        sentinel[sizeof(kUnknownRaceBytes)] = '\0';
        SetRace(SlotAddr(s, 0), sentinel);                   // the human's own name is the sentinel
        SetWide(SlotAddr(s, 0), L"Local Human");
        Complete((unsigned)(ULONG_PTR)s.gi);
        if (!Check(lstrcmpA(g_runtimeRefuse, "human_race_unknown") == 0 && g_rows == 0u, detail,
                   cap, "case5: a sentinel human race name refuses and writes nothing")) return 0;
    }
    ResetSession();
    ZeroSynth(&s);
    *(unsigned*)(ULONG_PTR)(SlotAddr(s, 0) + kSlotType) = 1u;  // not the human's row
    SetRace(SlotAddr(s, 0), g_raceText);
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(lstrcmpA(g_runtimeRefuse, "human_not_slot0") == 0 && g_rows == 0u, detail, cap,
               "case5: a non-human slot 0 refuses as human_not_slot0")) return 0;
    ResetSession();
    ZeroSynth(&s);
    *(unsigned*)(s.gi + kGiSlotsPtr) = 0u;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(lstrcmpA(g_runtimeRefuse, "slot_base_null") == 0 && g_rows == 0u, detail, cap,
               "case5: a null slot base refuses and writes nothing")) return 0;

    // --- case 6: idempotence - a second call writes nothing ------------------------------------
    ResetSession();
    ZeroSynth(&s);
    SetRace(SlotAddr(s, 0), g_raceText);
    SetWide(SlotAddr(s, 0), L"Local Human");
    Complete((unsigned)(ULONG_PTR)s.gi);
    const unsigned first = g_rows;
    Complete((unsigned)(ULONG_PTR)s.gi);
    if (!Check(g_rows == first, detail, cap, "case6: the second call writes nothing (idempotent)"))
        return 0;
    if (!Check(first == 7u, detail, cap,
               "case6: the first call completed all seven non-human rows")) return 0;

    // A sentinel race and placeholder name are completed; a sibling with a
    // resolvable race and name remains unchanged.
    {
        ResetSession();
        ZeroSynth(&s);
        char sentinel[16];
        memcpy(sentinel, kUnknownRaceBytes, sizeof(kUnknownRaceBytes));   // the pinned bytes, not a
        sentinel[sizeof(kUnknownRaceBytes)] = '\0';                        // retyped string
        SetRace(SlotAddr(s, 0), g_raceText);                 // "race_eldar": the human's, resolves
        SetWide(SlotAddr(s, 0), L"Local Human");
        SetRace(SlotAddr(s, 1), sentinel);                   // *** the engine's Unknown_Race ***
        SetWide(SlotAddr(s, 1), L"Easy Computer Player ?#2"); // the placeholder the log showed
        SetRace(SlotAddr(s, 2), (char*)"race_ork");          // a real, resolvable race...
        SetWide(SlotAddr(s, 2), L"Player Two");              // ...and a real name
        SetAiType(SlotAddr(s, 2), 1u);                       // ...and a COUNTED computer type, so it is
                                                             // fully identified and must stay untouched
        const unsigned r2 = (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotRaceName);
        const unsigned w2 = (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotWideName);
        const unsigned t2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s, 2) + kSlotType);
        g_fakeNarrowCalls = 0u;
        g_fakeWideCalls = 0u;
        Complete((unsigned)(ULONG_PTR)s.gi);
        char* r1 = *(char**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotRaceName);
        const wchar_t* w1 = *(const wchar_t**)(ULONG_PTR)(SlotAddr(s, 1) + kSlotWideName);
        // (i) the sentinel-race placeholder row was completed, both fields, through both writers
    if (!Check(g_rows >= 1u && g_fakeNarrowCalls >= 1u && g_fakeWideCalls >= 1u, detail, cap,
               "case7(i): a sentinel-race placeholder row is completed through both writers"))
            return 0;
        if (!Check(r1 != 0 && lstrcmpA(r1, g_raceText) == 0, detail, cap,
                   "case7(i): its race name is now the human's resolvable one")) return 0;
        if (!Check(w1 != 0 && lstrcmpW(w1, kCompanion[0]) == 0, detail, cap,
                   "case7(i): its placeholder name is replaced by the companion name")) return 0;
        // (ii) the row with a real race and a real name is untouched, byte for byte
        if (!Check((unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotRaceName) == r2 &&
                   (unsigned)(ULONG_PTR)*(const wchar_t**)(ULONG_PTR)(SlotAddr(s, 2) + kSlotWideName) == w2 &&
                   *(unsigned*)(ULONG_PTR)(SlotAddr(s, 2) + kSlotType) == t2,
                   detail, cap,
                   "case7(ii): a row with a resolvable race and a real name is byte-for-byte untouched"))
            return 0;
        // and it is still that way on a second call
        const unsigned rowsAfterFirst = g_rows;
        Complete((unsigned)(ULONG_PTR)s.gi);
        if (!Check(g_rows == rowsAfterFirst, detail, cap,
                   "case7: a second call writes nothing (every completed row is now inert)")) return 0;
    }

    // --- case 8: the predicate's edges - the sentinel is recognised as a WHOLE string, and a real
    // name that merely CONTAINS it is not mistaken for it ----------------------------------------
    {
        char probe[32];
        lstrcpynA(probe, "Unknown_Race", sizeof(probe));
        if (!Check(IsUnknownRace(probe), detail, cap,
                   "case8: the pinned sentinel text is recognised (exact)")) return 0;
        lstrcpynA(probe, "unknown_race", sizeof(probe));
        if (!Check(IsUnknownRace(probe), detail, cap,
                   "case8: it is recognised case-insensitively")) return 0;
        lstrcpynA(probe, "", sizeof(probe));
        if (!Check(IsUnknownRace(probe), detail, cap, "case8: an empty name counts as absent"))
            return 0;
        lstrcpynA(probe, "Unknown_Race_Eldar", sizeof(probe));
        if (!Check(!IsUnknownRace(probe), detail, cap,
                   "case8: a longer name that starts with the sentinel is NOT the sentinel")) return 0;
        lstrcpynA(probe, "eldar", sizeof(probe));
        if (!Check(!IsUnknownRace(probe), detail, cap,
                   "case8: a real race name is not the sentinel")) return 0;
        // a race-only row (real race, NO name) is completed too - the name side still matters
        ResetSession();
        ZeroSynth(&s);
        SetRace(SlotAddr(s, 0), g_raceText);
        SetWide(SlotAddr(s, 0), L"Local Human");
        SetRace(SlotAddr(s, 1), (char*)"race_ork");
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)s.gi);
        if (!Check(g_rows >= 1u, detail, cap,
                   "case8: a row with a race but no name is completed")) return 0;
    }

    // --- case 9: a table SMALLER than the vanilla shape is REFUSED, not overrun -------------------
    // The shape needs eight rows (1 human + 7 computers). A table that declares fewer is refused by
    // name before anything is written - overrunning it would write past the table's own count.
    {
        Synth s6;
        ResetSession();
        ZeroSynth(&s6);
        s6.count = 6u;
        *(unsigned*)(s6.gi + kGiSlotCount) = s6.count;
        SetRace(SlotAddr(s6, 0), g_raceText);
        SetWide(SlotAddr(s6, 0), L"Local Human");
        g_rows = 0;
        g_runtimeRefusals = 0u;
        g_runtimeRefuse = 0;
        Complete((unsigned)(ULONG_PTR)s6.gi);
        if (!Check(g_runtimeRefuse != 0 && lstrcmpA(g_runtimeRefuse, "row_count") == 0, detail, cap,
                   "case9: a table with fewer rows than the vanilla shape refuses as row_count")) return 0;
        if (!Check(g_rows == 0u, detail, cap, "case9: the refusal wrote nothing at all")) return 0;
        if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s6, 1) + kSlotType) == 1u &&
                   (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s6, 1) + kSlotRaceName) == 0u,
                   detail, cap, "case9: no row was touched by the refused call")) return 0;
    }

    // The eight-row fixture completes non-human rows as counted host computers.
    // The engine count must then report one human and seven computers.
    {
        Synth s8;
        ResetSession();
        ZeroSynth(&s8);
        SetRace(SlotAddr(s8, 0), g_raceText);
        SetWide(SlotAddr(s8, 0), L"Local Human");
        const unsigned type0 = *(unsigned*)(ULONG_PTR)(SlotAddr(s8, 0) + kSlotType);
        g_rows = 0;
        g_typeWrites = 0u;
        g_fakeNarrowCalls = 0u;
        g_fakeWideCalls = 0u;
        Complete((unsigned)(ULONG_PTR)s8.gi);
        if (!Check(g_rows == 7u, detail, cap, "case11: all seven non-human rows were completed")) return 0;
        if (!Check(g_typeWrites == 6u, detail, cap,
                   "case11: the six rows that were not already counted computers got the type dword")) return 0;
        unsigned humans = 0u, computers = 0u, other = 0u;
        for (unsigned r = 0; r < s8.count; ++r) {
            const unsigned t = *(unsigned*)(ULONG_PTR)(SlotAddr(s8, r) + kSlotType);
            if (t == kTypeHumanLocal || t == kTypeHumanRemote) ++humans;
            else if (t == kTypeComputerHost || t == kTypeComputerClient) ++computers;
            else ++other;
        }
        if (!Check(humans == 1u && computers == 7u && other == 0u, detail, cap,
                   "case11: the engine's own count arithmetic reads 1 Human and 7 Computers")) return 0;
        if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s8, 0) + kSlotType) == type0, detail, cap,
                   "case11: the human's row keeps its type")) return 0;
        for (unsigned r = 1u; r < s8.count; ++r) {
            char* race = *(char**)(ULONG_PTR)(SlotAddr(s8, r) + kSlotRaceName);
            wchar_t* wide = *(wchar_t**)(ULONG_PTR)(SlotAddr(s8, r) + kSlotWideName);
            if (!Check(race != 0 && lstrcmpA(race, g_raceText) == 0, detail, cap,
                       "case11: every completed row carries the human's own resolvable race")) return 0;
            if (!Check(wide != 0 && lstrcmpW(wide, CompanionName(r)) == 0, detail, cap,
                       "case11: every completed row carries its companion name")) return 0;
        }
    }

    // --- case 10: the RECORD completion - only indices beyond the party, and only the dword --------
    {
        static unsigned char fix[0x1000];
        memset(fix, 0, sizeof(fix));
        const unsigned handleVa = (unsigned)(ULONG_PTR)fix;
        const unsigned handleObj = handleVa + 0x20u;      // the engine stores a POINTER at the global
        const unsigned gmV      = handleVa + 0x40u;
        const unsigned recVa    = handleVa + 0x100u;
        const unsigned elVa     = handleVa + 0x500u;
        *(unsigned*)(ULONG_PTR)(handleVa)                = handleObj;
        *(unsigned*)(ULONG_PTR)(handleObj + kGmPtrOff)   = gmV;
        *(unsigned*)(ULONG_PTR)(gmV + kRecordsFirstOff)  = recVa;
        *(unsigned*)(ULONG_PTR)(gmV + kRecordsCountOff)  = 5u;
        *(unsigned*)(ULONG_PTR)(gmV + kRecordsCapOff)    = 8u;
        *(unsigned*)(ULONG_PTR)(gmV + kElementsFirstOff) = elVa;
        *(unsigned*)(ULONG_PTR)(gmV + kElementsCountOff) = 6u;
        *(unsigned*)(ULONG_PTR)(gmV + kElementsCapOff)   = 8u;
        *(unsigned*)(ULONG_PTR)(recVa + 0u * kRecordStride + kRecordRaceIdOff) = 1u;   // the source
        *(unsigned*)(ULONG_PTR)(recVa + 1u * kRecordStride + kRecordRaceIdOff) = 3u;   // party
        *(unsigned*)(ULONG_PTR)(recVa + 2u * kRecordStride + kRecordRaceIdOff) = 4u;   // party
        *(unsigned*)(ULONG_PTR)(recVa + 3u * kRecordStride + kRecordRaceIdOff) = 0x6669725Fu; // "fire_"
        *(unsigned*)(ULONG_PTR)(recVa + 4u * kRecordStride + kRecordRaceIdOff) = 1u;   // already src
        for (unsigned e = 0; e < 5u; ++e) {
            *(unsigned*)(ULONG_PTR)(elVa + e * kElementStride)     = e;
            *(unsigned*)(ULONG_PTR)(elVa + e * kElementStride + 4) = 0x100u + e;
        }
        *(unsigned*)(ULONG_PTR)(elVa + 5u * kElementStride)     = 9u;      // >= cap: must refuse
        *(unsigned*)(ULONG_PTR)(elVa + 5u * kElementStride + 4) = 0x200u;
        const unsigned rec3 = recVa + 3u * kRecordStride + kRecordRaceIdOff;
        const unsigned savedHandle = g_gmHandleVa;
        g_gmHandleVa = handleVa;
        // (a) the gate: a session that invented no identity must write nothing at all
        ResetSession();
        g_rows = 0u;
        CompleteRecords();
        if (!Check(g_recWrites == 0u && *(unsigned*)(ULONG_PTR)rec3 == 0x6669725Fu, detail, cap,
                   "case10: with no invented identity the module writes no record at all")) {
            g_gmHandleVa = savedHandle; return 0;
        }
        // (b) the real path
        ResetSession();
        g_rows = 1u;
        g_productRows = 1u; // the current frozen match owns the row-completion cap
        CompleteRecords();
        if (!Check(g_recWrites == 1u, detail, cap,
                   "case10: exactly the uncovered index (3) was completed")) {
            g_gmHandleVa = savedHandle; return 0;
        }
        if (!Check(*(unsigned*)(ULONG_PTR)rec3 == 1u, detail, cap,
                   "case10: the uncovered record carries the engine's own resolvable id")) {
            g_gmHandleVa = savedHandle; return 0;
        }
        if (!Check(*(unsigned*)(ULONG_PTR)(recVa + 1u * kRecordStride + kRecordRaceIdOff) == 3u &&
                   *(unsigned*)(ULONG_PTR)(recVa + 2u * kRecordStride + kRecordRaceIdOff) == 4u, detail,
                   cap, "case10: the party's own records 1 and 2 were not touched")) {
            g_gmHandleVa = savedHandle; return 0;
        }
        if (!Check(*(unsigned*)(ULONG_PTR)(recVa + 4u * kRecordStride + kRecordRaceIdOff) == 1u,
                   detail, cap, "case10: a record already carrying the source id is left alone")) {
            g_gmHandleVa = savedHandle; return 0;
        }
        if (!Check(g_recSkips >= 4u, detail, cap,
                   "case10: the out-of-bounds element (index 9 >= cap) and the untouched ones were "
                   "refused, not written")) {
            g_gmHandleVa = savedHandle; return 0;
        }
        g_gmHandleVa = savedHandle;
    }

    // --- case 12: THE SESSION-SHAPE GUARD - the local shape proceeds, every other direction refuses --
    // The guard is an ALLOW-LIST of the two measured readings: field A = the gate's own member count
    // (the latch site 4 fills, the number compared at 0x0044874D) and field B = the persistent session
    // table's count ([manager+0x1908+0x1E0]). Each case drives the REAL handler on the live synthetic
    // shape and requires three things: the named refusal, that direction's own counter, and NOT ONE
    // BYTE written.
    {
        Synth s12;
        // (a) the measured local shape: gate count 1 AND session table 0 -> the whole completion runs
        ResetSession();
        SetSessionForTest(0);
        ZeroSynth(&s12);
        SetRace(SlotAddr(s12, 0), g_raceText);
        SetWide(SlotAddr(s12, 0), L"Local Human");
        g_rows = 0; g_fakeNarrowCalls = 0u; g_fakeWideCalls = 0u;
        Complete((unsigned)(ULONG_PTR)s12.gi);
        if (!Check(g_rows == 7u && g_fakeNarrowCalls == 7u && g_fakeWideCalls == 7u && g_shapeHeld == 0u &&
                   g_shapeSessionZero == 1u, detail, cap,
                   "case12a: the LOCAL shape (gate count 1 + session table 0) proceeds exactly as "
                   "before and is counted as the measured shape")) return 0;

        // (b)..(e) the four refusal directions, one per field and one per "unreadable"
        struct ShapeCase { int sessionCount; unsigned seen; long latch; unsigned counter; const char* name; };
        const ShapeCase sc[] = {
            {  3, 1u,  1, 3u, "session_count_not_zero" },    // the matchmade direction
            { -1, 1u,  1, 2u, "session_count_unreadable" },  // a null manager pointer
            {  0, 1u,  3, 1u, "gate_member_not_one" },       // a three-human party
            {  0, 0u, -1, 0u, "gate_member_unreadable" },    // the latch was never written
        };
        for (unsigned i = 0; i < sizeof(sc) / sizeof(sc[0]); ++i) {
            ResetSession();
            SetSessionForTest(sc[i].sessionCount);
            SetMemberCountForTest(sc[i].seen, sc[i].latch);
            ZeroSynth(&s12);
            SetRace(SlotAddr(s12, 0), g_raceText);
            SetWide(SlotAddr(s12, 0), L"Local Human");
            const unsigned type0Before = *(unsigned*)(ULONG_PTR)(SlotAddr(s12, 0) + kSlotType);
            const unsigned type1Before = *(unsigned*)(ULONG_PTR)(SlotAddr(s12, 1) + kSlotType);
            const unsigned race1Before = (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s12, 1) + kSlotRaceName);
            const unsigned wide1Before = (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s12, 1) + kSlotWideName);
            g_rows = 0; g_fakeNarrowCalls = 0u; g_fakeWideCalls = 0u;
            Complete((unsigned)(ULONG_PTR)s12.gi);
            const unsigned expect = (sc[i].counter == 0u) ? g_shapeGateUnreadable
                                  : (sc[i].counter == 1u) ? g_shapeGateNotOne
                                  : (sc[i].counter == 2u) ? g_shapeSessionUnreadable
                                                          : g_shapeSessionNotZero;
            if (!Check(g_rows == 0u && g_fakeNarrowCalls == 0u && g_fakeWideCalls == 0u &&
                       g_shapeHeld == 1u && expect == 1u, detail, cap,
                       "case12: a refused session writes nothing and moves only its own counter")) return 0;
            if (!Check(lstrcmpA(g_runtimeRefuse, sc[i].name) == 0, detail, cap,
                       "case12: the refusal is the named one of the four directions")) return 0;
            if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s12, 1) + kSlotType) == type1Before &&
                       (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(s12, 1) + kSlotRaceName) == race1Before &&
                       (unsigned)(ULONG_PTR)*(wchar_t**)(ULONG_PTR)(SlotAddr(s12, 1) + kSlotWideName) == wide1Before &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s12, 0) + kSlotType) == type0Before, detail, cap,
                       "case12: every row field is byte-for-byte untouched after a refusal")) return 0;
            // the record completion is downstream of the row loop: with no rows invented it is inert
            CompleteRecords();
            if (!Check(g_recWrites == 0u, detail, cap,
                       "case12: the record completion stays inert after a shape refusal")) return 0;
        }
        SetSessionForTest(0);
    }

    // --- case 13: THE AI HERO-ID COMMIT (section 8c) ---------------------------------------------
    // The operator's setting decides ONE dword per companion row (`slot+0x1C`, the loading row's own
    // hero id). The compiled default writes NOTHING; an explicit id writes that id; `auto` draws from
    // the engine's own roster; and every refusal - a malformed value, two rows naming the same hero,
    // an id outside the LIVE roster, an unreadable roster, a read-back that disagrees - refuses BY
    // NAME and leaves the field byte-for-byte alone.
    {
        Synth s13;
        const unsigned kRoster = 8u;
        SetAiRosterForTest(kRoster, true);
        SetAiSeedForTest(0x1234ABCDu, true);
        SetSessionForTest(0);

        // (a) THE DEFAULT: the key absent -> not one dword of any row moves.
        ResetSession();
        ZeroSynth(&s13);
        SetRace(SlotAddr(s13, 0), g_raceText);
        SetWide(SlotAddr(s13, 0), L"Local Human");
        SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
        unsigned d1cBefore[8];
        for (unsigned r = 0; r < 8u; ++r)
            d1cBefore[r] = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, r) + kSlotHeroId);
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)s13.gi);
        for (unsigned r = 0; r < 8u; ++r) {
            if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s13, r) + kSlotHeroId) == d1cBefore[r],
                       detail, cap, "case13a: with the setting absent not one hero-id dword moved"))
                return 0;
        }
        if (!Check(AiHeroWriteCount() == 0u && AiHeroRefusalCount() == 0u, detail, cap,
                   "case13a: the default writes nothing and refuses nothing")) return 0;

        // (b) an explicit id per row: exactly those two dwords move, nothing else does.
        ResetSession();
        ZeroSynth(&s13);
        SetRace(SlotAddr(s13, 0), g_raceText);
        SetWide(SlotAddr(s13, 0), L"Local Human");
        SetAiHeroForTest(3u, 5u, true, true, true, true);
        const unsigned d28Before13 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId);
        const unsigned d1c0Before13 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 0) + kSlotHeroId);
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)s13.gi);
        if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == 3u &&
                   *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == 5u, detail, cap,
                   "case13b: the two companion rows carry exactly the configured hero ids")) return 0;
        if (!Check(AiHeroWriteCount() == 2u && AiHeroRefusalCount() == 0u, detail, cap,
                   "case13b: two commits, no refusal")) return 0;
        // The fixture is ZEROED, so "before" means "the raw dword/pointer the buffer started with" -
        // and this module legitimately writes the ROW's own two fields (the race name at +0x10 and the
        // companion name at +0x04) for a row that lacks identity. What this case proves is that the
        // HERO-ID commit adds exactly ONE dword and nothing else: the wide name is the companion's own
        // constant, the race name is the source's own string, and both dwords the commit must not
        // touch (+0x28 on the row, the human's +0x1C) are exactly what they were.
        char* c1race = *(char**)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceName);
        wchar_t* c1wide = *(wchar_t**)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotWideName);
        const unsigned c1d28Now  = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId);
        const unsigned c0d1cNow  = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 0) + kSlotHeroId);
        Log("SCN case13b d28_now=0x%08X d28_before=0x%08X d1c0_now=0x%08X d1c0_before=0x%08X "
            "wide_is_companion=%u race_is_source=%u", c1d28Now, d28Before13, c0d1cNow, d1c0Before13,
            (c1wide != 0 && lstrcmpW(c1wide, kCompanion[0]) == 0) ? 1u : 0u,
            (c1race != 0 && lstrcmpA(c1race, g_raceText) == 0) ? 1u : 0u);
        if (!Check(c1d28Now == d28Before13 && c0d1cNow == d1c0Before13, detail, cap,
                   "case13b: slot+0x28 and the HUMAN's row are byte-for-byte untouched")) return 0;
        if (!Check(c1wide != 0 && lstrcmpW(c1wide, kCompanion[0]) == 0 &&
                   c1race != 0 && lstrcmpA(c1race, g_raceText) == 0, detail, cap,
                   "case13b: the row's own two fields are the module's own values, not the commit's"))
            return 0;
        for (unsigned r = 3u; r < 8u; ++r) {
            if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s13, r) + kSlotHeroId) == 0u,
                       detail, cap, "case13b: a row that is not a companion is never committed"))
                return 0;
        }

        // (c) `auto`: use the actual synthetic slot addresses to select a bounded, non-colliding
        // seed, then run the REAL handler once. A fixed seed alone is not a fixture: the slot pointer
        // participates in the mix, and relocation can make both draws equal. Also select a collision
        // seed so the pair refusal below is tested rather than silently avoided.
        ResetSession();
        ZeroSynth(&s13);
        SetRace(SlotAddr(s13, 0), g_raceText);
        SetWide(SlotAddr(s13, 0), L"Local Human");
        unsigned autoSeed = 0u, collisionSeed = 0u;
        unsigned expected1 = 0u, expected2 = 0u, collisionId = 0u;
        bool haveAutoSeed = false, haveCollisionSeed = false;
        for (unsigned n = 0u; n < 65536u && (!haveAutoSeed || !haveCollisionSeed); ++n) {
            const unsigned candidate = 0x1234ABCDu + n;
            const unsigned draw1 = MatchRuntime::Draw(candidate, SlotAddr(s13, 1), kRoster);
            const unsigned draw2 = MatchRuntime::Draw(candidate, SlotAddr(s13, 2), kRoster);
            if (draw1 != 0u && draw2 != 0u && draw1 != draw2 && !haveAutoSeed) {
                autoSeed = candidate; expected1 = draw1; expected2 = draw2; haveAutoSeed = true;
            }
            if (draw1 != 0u && draw1 == draw2 && !haveCollisionSeed) {
                collisionSeed = candidate; collisionId = draw1; haveCollisionSeed = true;
            }
        }
        if (!Check(haveAutoSeed && haveCollisionSeed, detail, cap,
                   "case13c: failed to construct non-colliding and colliding auto fixtures")) return 0;
        SetAiSeedForTest(autoSeed, true);
        SetAiHeroForTest(kAiHeroAuto, kAiHeroAuto, true, true, true, true);
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)s13.gi);
        const unsigned a1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
        const unsigned a2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
        if (!Check(a1 != 0u && a2 != 0u && a1 < kRoster && a2 < kRoster && a1 != a2 &&
                   a1 == expected1 && a2 == expected2, detail, cap,
                   "case13c: `auto` commits two DIFFERENT ids inside the engine's own roster")) return 0;
        if (!Check(AiHeroAutoDrawCount() == 2u && AiHeroWriteCount() == 2u &&
                   AiHeroRefusalCount() == 0u && AiHeroWrittenId(0u) == a1 &&
                   AiHeroWrittenId(1u) == a2, detail, cap,
                   "case13c: two draws, two commits")) return 0;
        const unsigned a1again = MatchRuntime::Draw(autoSeed, SlotAddr(s13, 1), kRoster);
        if (!Check(a1again == a1, detail, cap,
                   "case13c: the draw is a pure function of the engine's own seed and the slot"))
            return 0;

        // A colliding legacy-auto pair must still reach the live pair guard: the first row commits,
        // while the second row is refused by name and keeps its original hero-id field.
        ResetSession();
        ZeroSynth(&s13);
        SetRace(SlotAddr(s13, 0), g_raceText);
        SetWide(SlotAddr(s13, 0), L"Local Human");
        SetAiSeedForTest(collisionSeed, true);
        SetAiHeroForTest(kAiHeroAuto, kAiHeroAuto, true, true, true, true);
        const unsigned collisionBefore2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)s13.gi);
        if (!Check(AiHeroAutoDrawCount() == 2u && AiHeroWriteCount() == 1u &&
                   AiHeroRefusalCount() == 1u && lstrcmpA(AiHeroRefusalName(), kRejectAiDup) == 0 &&
                   AiHeroWrittenId(0u) == collisionId && AiHeroWrittenId(1u) == kAiHeroUnset &&
                   *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == collisionId &&
                   *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == collisionBefore2,
                   detail, cap, "case13c: colliding auto draw refuses the second commit by name")) return 0;
        SetAiSeedForTest(0x1234ABCDu, true);

        // (d) the refusals, one per direction, each writing NOTHING. Where the direction is a property
        // of the PAIR (two rows naming one id) both companions carry the refusing value, so no row can
        // be committed; where it is a property of ONE row (an id outside the roster, a malformed value)
        // the other row is `none`, so that row's own guard is the one that must fire.
        struct HeroCase { unsigned v; bool parsed; bool pair; unsigned roster; const char* name; };
        const HeroCase hc[] = {
            { 9u,            true,  false, 8u, kRejectAiRange  },  // an id outside the live roster
            { 7u,            true,  true,  8u, kRejectAiDup    },  // both companions name the SAME id
            { kAiHeroUnset,  false, false, 8u, kRejectAiValue  },  // a malformed value
            { 2u,            true,  false, 0u, kRejectAiRoster },  // a roster that cannot be verified
        };
        for (unsigned i = 0; i < sizeof(hc) / sizeof(hc[0]); ++i) {
            ResetSession();
            ZeroSynth(&s13);
            SetRace(SlotAddr(s13, 0), g_raceText);
            SetWide(SlotAddr(s13, 0), L"Local Human");
            SetAiRosterForTest(hc[i].roster, true);
            if (hc[i].pair) {
                SetAiHeroForTest(hc[i].v, hc[i].v, true, true, hc[i].parsed, hc[i].parsed);
            } else {
                SetAiHeroForTest(hc[i].v, kAiHeroNone, true, true, hc[i].parsed, true);
            }
            const unsigned before1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
            const unsigned before2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
            const unsigned d28a = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId);
            const unsigned d28b = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotRaceId);
            const unsigned want = hc[i].pair ? 2u : 1u;
            g_rows = 0;
            Complete((unsigned)(ULONG_PTR)s13.gi);
            const bool named = (AiHeroRefusalCount() >= want) &&
                               lstrcmpA(AiHeroRefusalName(), hc[i].name) == 0;
            Log("SCN case13d i=%u name=%s refusals=%u runtime=%s writes=%u d1=0x%08X/0x%08X "
                "d2=0x%08X/0x%08X d28=0x%08X/0x%08X", i, hc[i].name, AiHeroRefusalCount(),
                AiHeroRefusalName(), AiHeroWriteCount(),
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId), before1,
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId), before2,
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId), d28a);
            if (!Check(named, detail, cap,
                       "case13d: the refusal is the named one of the four directions")) return 0;
            if (!Check(AiHeroWriteCount() == 0u &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == before1 &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == before2 &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId) == d28a &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotRaceId) == d28b, detail, cap,
                       "case13d: a refused commit writes NOTHING - both companion rows keep every "
                       "dword, and not even a committable row beside a refused one is written"))
                return 0;
        }

        // (e) the install-time pair refusal blocks the whole commit, whatever the rows say.
        ResetSession();
        ZeroSynth(&s13);
        SetRace(SlotAddr(s13, 0), g_raceText);
        SetWide(SlotAddr(s13, 0), L"Local Human");
        SetAiHeroForTest(2u, 4u, true, true, true, true);
        SetAiInstallRefuseForTest(kRejectAiDup);
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)s13.gi);
        if (!Check(AiHeroWriteCount() == 0u, detail, cap,
                   "case13e: an install-time refusal commits nothing")) return 0;
        SetAiInstallRefuseForTest("none");

        // Per-slot kind tests: OPEN/HUMAN refuse hero writes; AI_RANDOM permits
        // none, absent or auto and rejects an explicit id; AI_CUSTOM permits an id.
        // Malformed declarations fail closed, and an absent key retains the default.
        // Assertions inspect the row dwords as well as refusal counters.
        {
            struct KindCase {
                unsigned k1; bool seen1; const char* why1; unsigned id1; bool parsed1;
                const char* name; unsigned writes;
            };
            const KindCase kc[] = {
                // ... a declaration that forbids the id outright
                { kAiKindOpen,    true, "none",                 4u, true,  kRejectAiKindSlot,     0u },
                { kAiKindHuman,   true, "none",                 4u, true,  kRejectAiKindSlot,     0u },
                { kAiKindHuman,   true, "none", kAiHeroAuto,        true,  kRejectAiKindSlot,     0u },
                // ... the roll declared, the roll's own values: `auto` is written, `none` writes nothing
                { kAiKindRandom,  true, "none", kAiHeroAuto,        true,  0,                     1u },
                { kAiKindRandom,  true, "none", 4u,                 true,  kRejectAiKindConflict, 0u },
                // ... a concrete identity declared: the id is written exactly as before
                { kAiKindCustom,  true, "none", 4u,                 true,  0,                     1u },
                // ... and the three unreadable states, each under its OWN name
                { kAiKindInert,   true, kAiKindWhyUnknown,   4u, true, kAiKindWhyUnknown,   0u },
                { kAiKindInert,   true, kAiKindWhyNotSlot,   4u, true, kAiKindWhyNotSlot,   0u },
                { kAiKindInert,   true, kAiKindWhyMalformed, 4u, true, kAiKindWhyMalformed, 0u },
            };
            for (unsigned i = 0; i < sizeof(kc) / sizeof(kc[0]); ++i) {
                ResetSession();
                ZeroSynth(&s13);
                SetRace(SlotAddr(s13, 0), g_raceText);
                SetWide(SlotAddr(s13, 0), L"Local Human");
                SetAiRosterForTest(kRoster, true);
                // ROW 1 carries the declaration under test; ROW 2 is `none`, so the pair check can
                // never stand in front of the direction this case is about.
                SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
                SetAiHeroForTestRow(0u, kc[i].id1, true, kc[i].parsed1);
                SetAiKindForTest(kc[i].k1, kc[i].seen1, kc[i].why1,
                                 kAiKindAbsent, false, "none");
                const unsigned before1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
                const unsigned before2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
                const unsigned refusalsBefore = AiHeroRefusalCount();
                g_rows = 0;
                Complete((unsigned)(ULONG_PTR)s13.gi);
                const unsigned after1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
                const unsigned after2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
                Log("SCN case13e2 i=%u kind=%u want=%s named=%s refusals=%u writes=%u d1c=%u/%u "
                    "d2c=%u/%u kind_refusals=%u kind_skips=%u kind_seen=%u",
                    i, kc[i].k1, kc[i].name ? kc[i].name : "(accepted)", AiKindRefusalName(),
                    AiHeroRefusalCount() - refusalsBefore, AiHeroWriteCount(), after1, before1,
                    after2, before2, AiKindRefusalCount(), AiKindSkipCount(), AiKindSeenCount());
                if (kc[i].name == 0) {
                    // ... an ACCEPTED declaration: the id is written, and for `auto` it is one draw
                    // from the engine's own live roster (so the assertion is the draw's own shape,
                    // never a fixed number).
                    const bool idOk = (kc[i].id1 <= kAiHeroMaxExplicit) ? (after1 == kc[i].id1)
                                                                       : (after1 < kRoster);
                    if (!Check(idOk && AiHeroWriteCount() == kc[i].writes, detail, cap,
                               "case13e2: a declaration that ALLOWS the id commits it exactly as "
                               "the absent key did")) return 0;
                } else {
                    if (!Check(lstrcmpA(AiKindRefusalName(), kc[i].name) == 0 &&
                               AiKindRefusalCount() >= 1u, detail, cap,
                               "case13e2: the declaration refuses under its OWN name")) return 0;
                    if (!Check(after1 == before1 && after2 == before2 && AiHeroWriteCount() == 0u,
                               detail, cap,
                               "case13e2: a declaration-refused row writes NOTHING - and the row "
                               "beside it keeps its own dword too")) return 0;
                }
                if (!Check(AiKindSeenCount() >= 1u, detail, cap,
                           "case13e2: the declaration was SEEN and counted, accepted or refused"))
                    return 0;
            }
            ClearAiKindForTest();
            // ... and the SPAWN-IDENTITY SEAM is not armed by such a store: a declaration that
            // forbids the id must not cost one byte of the engine's own code either. The seam's own
            // arming count is the thing measured, through the real installer's predicate.
            SetAiHeroForTest(4u, kAiHeroNone, true, true, true, true);
            SetAiKindForTest(kAiKindOpen, true, "none", kAiKindAbsent, false, "none");
            if (!Check(AiKindBlocksId(0u, g_aiHero[0]) != 0 &&
                       AiKindBlocksId(1u, g_aiHero[1]) == 0, detail, cap,
                       "case13e2: the seam's own predicate arms only the rows a declaration allows"))
                return 0;
            // ... and the DECLARED ROLL is the second way a row becomes this module's: a declared
            // slot with NO hero key at all resolves (and therefore arms the seam), while a row that
            // declares nothing and names no hero stays the engine's own - the two directions the
            // one predicate `AiRowResolves` has to keep apart.
            SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindAbsent, false, "none");
            if (!Check(AiRowResolvesForTest(0u) && !AiRowResolvesForTest(1u), detail, cap,
                       "case13e2: ONE predicate decides which rows this module resolves - a declared "
                       "roll resolves, an undeclared row with no key does not"))
                return 0;
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindRandom, true, "none");
            if (!Check(AiRowResolvesForTest(0u) && AiRowResolvesForTest(1u), detail, cap,
                       "case13e2: both declared slots resolve - the mode is PER SLOT and two "
                       "declared slots are two resolutions")) return 0;
            ClearAiKindForTest();
        }

        // The row fixture checks that OPEN and HUMAN retain their names, while only
        // HUMAN retains its race. A missing OPEN race is filled from the host; an
        // already resolvable race remains unchanged. Check the adjacent row too.
        {
            static const wchar_t kEngineRowName[] = L"Easy Computer Player ?#2";
            static char* const kEngineRowRace = (char*)"race_ork";
            struct ShapeCase {
                unsigned k1; bool seen1; const char* tag; unsigned type1;
                unsigned namePre;      // the engine's own wide name is already on the row
                unsigned racePre;      // ... and the engine's OWN race is already on it
                unsigned held;         // the shape hold fires on this row
                unsigned raceWritten;  // ... and the RACE is the half it completes
            };
            const ShapeCase sc[] = {
                { kAiKindOpen,   true,  "OPEN",      1u, 1u, 0u, 1u, 1u },
                { kAiKindHuman,  true,  "HUMAN",     1u, 1u, 0u, 1u, 0u },
                { kAiKindRandom, true,  "AI_RANDOM", 1u, 1u, 0u, 0u, 1u },
                { kAiKindCustom, true,  "AI_CUSTOM", 1u, 1u, 0u, 0u, 1u },
                { kAiKindAbsent, false, "(absent)",  1u, 1u, 0u, 0u, 1u },
                // A declared OPEN row still needs a counted type for record-table sizing;
                // its name remains the engine's own.
                { kAiKindOpen,   true,  "OPEN",      7u, 1u, 0u, 1u, 1u },
                // ... and the RACE half on a row that ALREADY has one: nothing is written there at
                // all, so the completion can never replace a race the engine has already resolved.
                { kAiKindOpen,   true,  "OPEN",      1u, 0u, 1u, 1u, 0u },
                { kAiKindHuman,  true,  "HUMAN",     1u, 0u, 1u, 1u, 0u },
            };
            for (unsigned i = 0; i < sizeof(sc) / sizeof(sc[0]); ++i) {
                ResetSession();
                ZeroSynth(&s13);
                SetRace(SlotAddr(s13, 0), g_raceText);
                SetWide(SlotAddr(s13, 0), L"Local Human");
                SetAiRosterForTest(kRoster, true);
                SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
                SetAiKindForTest(sc[i].k1, sc[i].seen1, "none", kAiKindAbsent, false, "none");
                if (sc[i].namePre) SetWide(SlotAddr(s13, 1), (wchar_t*)kEngineRowName);
                if (sc[i].racePre) SetRace(SlotAddr(s13, 1), kEngineRowRace);
                SetAiType(SlotAddr(s13, 1), sc[i].type1);
                const unsigned skipsBefore = ShapeKindSkipCount();
                g_rows = 0;
                Complete((unsigned)(ULONG_PTR)s13.gi);
                const wchar_t* w1 = *(const wchar_t**)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotWideName);
                const wchar_t* w2 = *(const wchar_t**)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotWideName);
                const char* r1 = *(char**)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceName);
                const unsigned t1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotType);
                Log("SCN case13e5 i=%u kind=%s type_was=%u name_pre=%u race_pre=%u held=%u "
                    "name_row1=%s race_row1=%s type_row1=%u skips=%u refuse=%s",
                    i, sc[i].tag, sc[i].type1, sc[i].namePre, sc[i].racePre, sc[i].held,
                    (w1 == 0) ? "(null)" : ((w1 == kEngineRowName) ? "<-engine"
                                        : ((w1 == CompanionName(1)) ? "<-ours" : "?")),
                    (r1 == 0) ? "(null)"
                              : ((lstrcmpA(r1, g_raceText) == 0)
                                     ? "<-ours"
                                     : ((lstrcmpA(r1, kEngineRowRace) == 0) ? "<-engine" : "?")),
                    t1, ShapeKindSkipCount(), ShapeKindRefuseName());
                // THE ROW BESIDE IT WAS WRITTEN: the completion RAN, and only row 1's write is at
                // stake in this case.
                if (!Check(w2 == CompanionName(2), detail, cap,
                           "case13e5: the row with no declaration beside the declared one was still "
                           "completed - the case measures this row's write, not a completion that "
                           "never ran")) return 0;
                if (sc[i].held) {
                    // THE NAME HALF, for BOTH held declarations: the engine's own wide name, or - when
                    // the row never had one - still no wide name at all.
                    if (!Check(sc[i].namePre ? (w1 == (const wchar_t*)kEngineRowName) : (w1 == 0),
                               detail, cap,
                               "case13e5: a declared OPEN/HUMAN row keeps the ENGINE'S OWN wide name "
                               "- no name write")) return 0;
                    // THE RACE HALF, PER DECLARATION: completed from the host's own source on
                    // a declared-`OPEN` row that has none, kept on a declared `HUMAN` row, and kept on
                    // a row that already carries a resolvable race whatever it declares.
                    if (!Check(sc[i].raceWritten
                                   ? (r1 != 0 && lstrcmpA(r1, g_raceText) == 0)
                                   : (sc[i].racePre ? (r1 != 0 && lstrcmpA(r1, kEngineRowRace) == 0)
                                                    : r1 == 0),
                               detail, cap,
                               "case13e5: the RACE half follows the declaration alone - a declared "
                               "`OPEN` row with no race is completed from the HOST'S OWN source (the "
                               "state that stops it being the engine's race-less participant), while "
                               "a declared `HUMAN` row, or any row the engine has already given a "
                               "race, keeps its own")) return 0;
                    if (!Check(ShapeKindSkipCount() == skipsBefore + 1u, detail, cap,
                               "case13e5: the hold is COUNTED")) return 0;
                    if (!Check(lstrcmpA(ShapeKindRefuseName(), kRejectShapeKind) == 0, detail, cap,
                               "case13e5: the hold is reported under its OWN name "
                               "(aikind_shape_not_ai), never as the hero-id refusal beside it"))
                        return 0;
                    if (sc[i].type1 != 1u && !Check(t1 == kTypeComputerHost, detail, cap,
                           "case13e5: the TYPE dword is still completed on a declared-OPEN row - the "
                           "names are held, the counted type is not")) return 0;
                    if (sc[i].type1 == 1u && !Check(t1 == 1u, detail, cap,
                           "case13e5: a usable counted type is left exactly as it was")) return 0;
                    // ... and the HELD row's own read-back ran and agreed: the comparison is the
                    // reason `kept_ok=1` is printed on that row, and a completed run in which a half
                    // it promised to leave alone moved would have to name the row and both pointers.
                    if (!Check(ShapeKindMovedCount() == 0u &&
                               lstrcmpA(ShapeKindKeptRefusalName(), kRejectShapeKept) == 0, detail, cap,
                               "case13e5: the held row's read-back found what it promised to leave "
                               "alone unmoved - and the name a violation is refused under is its own "
                               "(aikind_shape_changed), not the write read-back's")) return 0;
                } else {
                    if (!Check(w1 == CompanionName(1) && r1 != 0 &&
                               lstrcmpA(r1, g_raceText) == 0, detail, cap,
                               "case13e5: an ACCEPTED declaration (AI_RANDOM / AI_CUSTOM) and an "
                               "ABSENT key write the row exactly as before - the accepting direction "
                               "beside the refusing one")) return 0;
                    if (!Check(ShapeKindSkipCount() == skipsBefore, detail, cap,
                               "case13e5: nothing was held, so no hold is counted")) return 0;
                }
            }
            ClearAiKindForTest();
        }

        // (h) THE DECLARED ROLL (`ai<N>.kind=AI_RANDOM`): ONE identity per slot,
        // resolved by THIS module, written into `slot+0x1C` - and the two companions stay two
        // identities. The store names NO hero at all, which is the shape the arming tool writes for
        // such a slot: the MODE is the declaration and the id is this module's resolution.
        {
            ResetSession();
            ZeroSynth(&s13);
            SetRace(SlotAddr(s13, 0), g_raceText);
            SetWide(SlotAddr(s13, 0), L"Local Human");
            SetAiRosterForTest(kRoster, true);
            SetAiSeedForTest(0x5A5A1234u, true);
            SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindRandom, true, "none");
            g_rows = 0;
            Complete((unsigned)(ULONG_PTR)s13.gi);
            const unsigned r1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
            const unsigned r2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
            Log("SCN case13h slot1=%u slot2=%u writes=%u random_draws=%u none_skips=%u refusals=%u "
                "ids=%u,%u", r1, r2, AiHeroWriteCount(), AiHeroRandomDrawCount(),
                AiHeroNoneSkipCount(), AiHeroRefusalCount(), AiHeroWrittenId(0u), AiHeroWrittenId(1u));
            if (!Check(r1 < kRoster && r2 < kRoster && r1 != r2 && r1 != kAiHeroUnset &&
                       r2 != kAiHeroUnset, detail, cap,
                       "case13h: a declared roll resolves ONE identity per slot, inside the live "
                       "roster, and the two companions stay two DIFFERENT identities")) return 0;
            if (!Check(AiHeroWriteCount() == 2u && AiHeroRandomDrawCount() == 2u &&
                       AiHeroNoneSkipCount() == 0u && AiHeroRefusalCount() == 0u, detail, cap,
                       "case13h: two resolutions, two writes, no refusal - and the `none` skip did "
                       "NOT swallow the slot that declared the roll")) return 0;
            // THE ONE VALUE, read where both ends read it: the commit's own record and the dword the
            // LOADING row is built from cannot disagree - they are the same number. (The seam reads
            // the row back at the moment of the draw; case15f drives that read end to end.)
            if (!Check(AiHeroWrittenId(0u) == r1 && AiHeroWrittenId(1u) == r2, detail, cap,
                       "case13h: the loading row's own dword IS the identity the module resolved "
                       "(one value per slot, not a roll for the UI and another for the match)"))
                return 0;
            // ... and a REPEAT of the whole commit on the same table resolves the same two ids: the
            // resolution is a pure function of (the engine's own seed, THIS slot's own address), so
            // it is a resolution and not "whatever came up this time" - no second RNG, no clock.
            ResetSession();
            ZeroSynth(&s13);
            SetRace(SlotAddr(s13, 0), g_raceText);
            SetWide(SlotAddr(s13, 0), L"Local Human");
            SetAiRosterForTest(kRoster, true);
            SetAiSeedForTest(0x5A5A1234u, true);
            SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindRandom, true, "none");
            g_rows = 0;
            Complete((unsigned)(ULONG_PTR)s13.gi);
            if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == r1 &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == r2, detail, cap,
                       "case13h: the same engine seed and the same slot table resolve the SAME two "
                       "identities - the resolution carries this slot's own context, not a counter"))
                return 0;
            // ... and the ONLY reason a second pass is safe: the resolution is STICKY. `Complete` is
            // called again on the SAME table (the engine's sync runs more than once) with NO reset,
            // and both ids must be exactly what the first pass resolved - a declared roll that drew
            // again could resolve a different pair (its exclusion set now holds the other row's id)
            // and leave the loading row, which was built from the first pass, behind the spawn.
            const unsigned before1b = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
            const unsigned before2b = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
            const unsigned drawsBefore = AiHeroRandomDrawCount();
            g_rows = 0;
            Complete((unsigned)(ULONG_PTR)s13.gi);
            Log("SCN case13h2 second_pass slot1=%u slot2=%u before=%u,%u draws=%u repeats=%u",
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId),
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId), before1b, before2b,
                AiHeroRandomDrawCount() - drawsBefore, AiHeroResolvedRepeatCount());
            if (!Check(*(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == before1b &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == before2b &&
                       AiHeroRandomDrawCount() == drawsBefore &&
                       AiHeroResolvedRepeatCount() == 2u, detail, cap,
                       "case13h: a SECOND sync re-commits the SAME identities - the resolution is "
                       "sticky per slot, so the loading row can never fall behind the spawn"))
                return 0;
            // ... and the store's OWN key still wins where the operator named one: a declared roll
            // beside an explicit id is the contradiction the declaration refuses by name (measured
            // again here because the `none` skip moved to make room for the roll).
            ResetSession();
            ZeroSynth(&s13);
            SetRace(SlotAddr(s13, 0), g_raceText);
            SetWide(SlotAddr(s13, 0), L"Local Human");
            SetAiRosterForTest(kRoster, true);
            SetAiHeroForTest(4u, kAiHeroNone, true, false, true, true);
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindAbsent, false, "none");
            const unsigned before1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
            g_rows = 0;
            Complete((unsigned)(ULONG_PTR)s13.gi);
            if (!Check(lstrcmpA(AiKindRefusalName(), kRejectAiKindConflict) == 0 &&
                       AiHeroWriteCount() == 0u &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == before1 &&
                       AiHeroRandomDrawCount() == 0u, detail, cap,
                       "case13h: a declared roll beside a pinned id is STILL the named conflict - "
                       "and it resolves nothing at all")) return 0;
            ClearAiKindForTest();
        }

        // (i) THE EXCLUSION, as a PROPERTY rather than one lucky seed: for EVERY id the other
        // companion can carry, the declared roll of this slot resolves to a DIFFERENT id inside the
        // live roster. That is what keeps "two companions, two identities" true without ever
        // refusing a slot - a refused row would keep the neutral loading art AND the mission's own
        // roll, i.e. exactly the incoherence a declared roll must not have.
        {
            const unsigned slotPtr = SlotAddr(s13, 1);
            unsigned cases = 0u, inside = 0u, avoided = 0u;
            for (unsigned taken = 0u; taken < kRoster; ++taken) {
                for (unsigned n = 0u; n < 4u; ++n) {
                    const unsigned seed = 0x1111u * (n + 1u) + 0x77u;
                    const unsigned got = MatchRuntime::DrawExcluding(seed, slotPtr, kRoster, taken);
                    ++cases;
                    if (got < kRoster) ++inside;
                    if (got != taken) ++avoided;
                }
            }
            Log("SCN case13i cases=%u in_roster=%u avoided=%u", cases, inside, avoided);
            if (!Check(cases == kRoster * 4u && inside == kRoster * 4u && avoided == kRoster * 4u,
                       detail, cap,
                       "case13i: the declared roll NEVER resolves the other companion's id and "
                       "never leaves the live roster - for every id in it (the pair guard is never "
                       "reached)")) return 0;
            // ... and with nothing to avoid it IS the pre-existing draw, byte for byte: the new rule
            // changes the declared slot's identity, never the meaning of a draw.
            if (!Check(MatchRuntime::DrawExcluding(0x1234ABCDu, slotPtr, kRoster, kAiHeroUnset) ==
                       MatchRuntime::Draw(0x1234ABCDu, slotPtr, kRoster), detail, cap,
                       "case13i: with nothing to avoid, the declared roll is EXACTLY the plain draw "
                       "- the no-collision direction is the one that already existed")) return 0;
            // ... and the CONFIGURED neighbour wins, whatever the slot order: the exclusion reads the
            // other row's explicit id even before that row's own commit has run.
            ResetSession();                              // the committed ids go back to `unset`
            SetAiHeroForTest(kAiHeroNone, 5u, false, true, true, true);
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindAbsent, false, "none");
            if (!Check(AiHeroTakenByOther(0u) == 5u, detail, cap,
                       "case13i: a declared roll avoids the id the OTHER row's store names, before "
                       "that row's commit has run")) return 0;
            ClearAiKindForTest();
        }

        // Exercise guarded roster reads and writable out-parameter refusal, alongside
        // a successful case so unconditional refusal cannot satisfy the test.
        // Why the hostile out-parameter is the shape that matters: in the live dump the parameter
        // was CORRECT at entry (the frame still agreed with itself) and only the value re-read at
        // the store was not - it was the function's own saved-ESI slot, value 1, so `mov %edx,(%eax)`
        // wrote the count 8 through address 1. `SetAiRosterOutForTest` reproduces exactly that: it
        // substitutes the value the store uses, not the parameter, so an entry-only ward passes and
        // ONLY the decision-point ward can refuse it.
        {
            // (g1) an unreadable group, ON THE REAL PATH: with the seam off, the host is not the
            // engine, so the pinned accessor bytes are not there - the real guard must refuse by
            // name and leave the caller's dword EXACTLY as it was (the old body zeroed it).
            unsigned poison = 0xA5A5A5A5u;
            SetAiRosterForTest(0u, false);
            const unsigned r0 = AiRosterRefusalCount();
            const bool ok0 = !AiHeroRosterCount(&poison);
            if (!Check(ok0 && poison == 0xA5A5A5A5u &&
                       lstrcmpA(AiRosterRefusalName(), kRejectAiRoster) == 0 &&
                       AiRosterRefusalCount() == r0 + 1u, detail, cap,
                       "case13g: an unreadable engine group refuses by name and writes NOTHING to "
                       "the out-parameter (not even the entry zeroing)")) return 0;

            // (g2) a zero and a garbage count, through the ARMED `auto` path on the real handler:
            // the count is not an id space, so the row refuses `aihero_roster` with nothing written.
            const unsigned bad[3] = { 0u, 65u, 0xFFFFFFFFu };
            for (unsigned i = 0u; i < 3u; ++i) {
                ResetSession();
                ZeroSynth(&s13);
                SetRace(SlotAddr(s13, 0), g_raceText);
                SetWide(SlotAddr(s13, 0), L"Local Human");
                SetAiRosterForTest(bad[i], true);
                SetAiHeroForTest(kAiHeroAuto, kAiHeroAuto, true, true, true, true);
                const unsigned b1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
                const unsigned b2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
                g_rows = 0;
                Complete((unsigned)(ULONG_PTR)s13.gi);
                const bool named = lstrcmpA(AiHeroRefusalName(), kRejectAiRoster) == 0 &&
                                   lstrcmpA(AiRosterRefusalName(), kRejectAiRoster) == 0;
                Log("SCN case13g count=%u named=%u refusals=%u roster_refusals=%u writes=%u "
                    "d1=0x%08X/0x%08X d2=0x%08X/0x%08X", bad[i], named ? 1u : 0u,
                    AiHeroRefusalCount(), AiRosterRefusalCount(), AiHeroWriteCount(),
                    *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId), b1,
                    *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId), b2);
                if (!Check(named, detail, cap,
                           "case13g: a zero/garbage live-roster count refuses `aihero_roster` - the "
                           "seam cannot produce a roster the real read could not")) return 0;
                if (!Check(AiHeroWriteCount() == 0u &&
                           *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == b1 &&
                           *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == b2, detail, cap,
                           "case13g: a refused hostile-count read writes NOTHING - both companion "
                           "rows keep every dword")) return 0;
            }

            // (g3) THE ACCEPTING DIRECTION (the specificity control): with a good roster and an
            // honourable seam target, the helper DOES write its count - through the seam value -
            // so the refusals above are a ward and not a blanket "always refuse".
            unsigned canary = 0x5A5A5A5Au;
            unsigned sink = 0xDEADBEEFu;
            SetAiRosterForTest(8u, true);
            SetAiRosterOutForTest((unsigned)(ULONG_PTR)&canary, true);
            const bool ok3 = AiHeroRosterCount(&sink);
            SetAiRosterOutForTest(0u, false);
            if (!Check(ok3 && canary == 8u && sink == 0xDEADBEEFu, detail, cap,
                       "case13g: an honour-able out-parameter IS written (the guard is not a blanket "
                       "refusal) and the store uses the value the ward tested")) return 0;

            // An invalid output pointer refuses as aihero_out without writing either row.
            ResetSession();
            ZeroSynth(&s13);
            SetRace(SlotAddr(s13, 0), g_raceText);
            SetWide(SlotAddr(s13, 0), L"Local Human");
            SetAiRosterForTest(8u, true);
            SetAiRosterOutForTest(0x00000001u, true);
            SetAiHeroForTest(kAiHeroAuto, kAiHeroAuto, true, true, true, true);
            const unsigned c1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId);
            const unsigned c2 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId);
            const unsigned d28c1 = *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId);
            g_rows = 0;
            Complete((unsigned)(ULONG_PTR)s13.gi);
            const bool named4 = lstrcmpA(AiHeroRefusalName(), kRejectAiOut) == 0 &&
                                lstrcmpA(AiRosterRefusalName(), kRejectAiOut) == 0 &&
                                AiRosterRefusalCount() > 0u;
            Log("SCN case13g out=0x00000001 named=%u refusals=%u roster_refusals=%u writes=%u "
                "d1=0x%08X/0x%08X d2=0x%08X/0x%08X canary=0x%08X", named4 ? 1u : 0u,
                AiHeroRefusalCount(), AiRosterRefusalCount(), AiHeroWriteCount(),
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId), c1,
                *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId), c2, canary);
            if (!Check(named4, detail, cap,
                       "case13g: an out-parameter that cannot be honoured refuses `aihero_out` BY "
                       "NAME - the case2 direction, not `aihero_roster`")) return 0;
            if (!Check(AiHeroWriteCount() == 0u &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotHeroId) == c1 &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 2) + kSlotHeroId) == c2 &&
                       *(unsigned*)(ULONG_PTR)(SlotAddr(s13, 1) + kSlotRaceId) == d28c1 &&
                       canary == 8u, detail, cap,
                       "case13g: the refused store writes NOTHING anywhere - both rows, their race "
                       "ids and the canary are exactly what they were")) return 0;
            SetAiRosterOutForTest(0u, false);
            SetAiRosterForTest(0u, false);
        }
        SetAiRosterForTest(0u, false);
        SetAiSeedForTest(0u, false);
        SetAiInstallRefuseForTest("none");
        SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
        SetSessionForTest(0);
    }

    // The synthetic Player and mapped GameInfo exercise the real name resolver.
    // Matching slots return their own names; each guarded refusal returns the
    // constant fallback.
    {
        wchar_t hostName[] = L"HostPlayer";
        wchar_t n1[] = L"AI Companion 1";
        wchar_t n2[] = L"AI Companion 2";
        unsigned char player[0x100];
        memset(player, 0, sizeof(player));
        *(unsigned*)player = kPlayerVtblVa;
        *(unsigned*)(player + kPlayerIdOff) = 0x3E8u;      // id 1000 = the host's own
        const unsigned pva = (unsigned)(ULONG_PTR)player;
        const unsigned cnt = 4u;
        unsigned char* const blk = MapNameGiFixture(0x2000u);
        if (!Check(blk != 0, detail, cap,
                   "case14: the fixture mapped the engine's own GameInfo container global")) return 0;
        const unsigned blkSlots = (unsigned)(ULONG_PTR)blk + kGiInContainer + 0x100u;
        if (!Check(SetNameGiForTest(blkSlots, cnt), detail, cap,
                   "case14: the synthetic GameInfo is in place at 0x01335A78 + 0x118")) return 0;
        SetNameSlotForTest(blkSlots + 0u * kSlotStride, 0x3E8u, hostName);
        SetNameSlotForTest(blkSlots + 1u * kSlotStride, 0x3E9u, n1);
        SetNameSlotForTest(blkSlots + 2u * kSlotStride, 0x3EAu, n2);
        SetNameSlotForTest(blkSlots + 3u * kSlotStride, 0u, 0);
        // The carrier is armed for the whole case: the resolver is what is under test, and the
        // install-shape half of it is proven by the guard self-test's section 1e.
        const unsigned savedSrc = g_nameResolveSrc;
        const char* savedSrcName = g_nameResolveSrcName;
        g_nameResolveSrc = 1u;
        g_nameResolveSrcName = "selftest_armed";
        ResetSession();
        SetSessionForTest(0);

        const wchar_t* got = 0;
        got = NameResolveForPlayer(pva);                    // (a) THE HOST
        if (!Check(got == hostName, detail, cap,
                   "case14a: a resolvable player answers with ITS OWN slot's name")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }
        if (!Check(g_nameSrcSlot == 1u && g_nameSrcConst == 0u && g_nameFallbacks == 0u &&
                   g_nameCounts[0] == 0u && g_nameCounts[8] == 0u, detail, cap,
                   "case14a: it was the SLOT direction (no guard fired), and no refusal was counted")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }
        // The resolver must return distinct companion names for distinct players.
        g_nameSrcSlot = 0u; g_nameSrcConst = 0u; g_nameFallbacks = 0u;
        *(unsigned*)(player + kPlayerIdOff) = 0x3E9u;
        got = NameResolveForPlayer(pva);
        const bool one = (got == n1);
        *(unsigned*)(player + kPlayerIdOff) = 0x3EAu;
        got = NameResolveForPlayer(pva);
        const bool two = (got == n2);
        if (!Check(one && two && g_nameSrcSlot == 2u && g_nameSrcConst == 0u, detail, cap,
                   "case14b: two other players answer with two DISTINCT slot names (never collapsed)")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }

        // (c) THE REFUSING DIRECTIONS, one at a time: each must answer with the module's CONSTANT,
        //     count under its own name, and write nothing at all.
        struct NRef { const char* guard; unsigned countIdx; };
        unsigned countsBefore[9];
        for (unsigned i = 0u; i < 9u; ++i) countsBefore[i] = g_nameCounts[i];
        const unsigned constBefore = g_nameSrcConst;
        const wchar_t* never = (const wchar_t*)0;
        unsigned refused = 0u;

        // 1. no player pointer at all
        got = NameResolveForPlayer(0u);
        if (got == kPlayerWideName) ++refused;
        // 2. the object is not the analysed Player vtable
        *(unsigned*)player = 0xDEADBEEFu;
        got = NameResolveForPlayer(pva);
        if (got == kPlayerWideName) ++refused;
        *(unsigned*)player = kPlayerVtblVa;
        // 3. the GameInfo container is NULL
        ClearNameGiContainer();
        got = NameResolveForPlayer(pva);
        if (got == kPlayerWideName) ++refused;
        // 4. a slot count outside the walkable range
        SetNameGiForTest(blkSlots, cnt);
        *(unsigned*)(blk + kGiInContainer + kGiSlotCount) = 0u;
        got = NameResolveForPlayer(pva);
        if (got == kPlayerWideName) ++refused;
        *(unsigned*)(blk + kGiInContainer + kGiSlotCount) = cnt;
        // 5. no slot carries this id
        *(unsigned*)(player + kPlayerIdOff) = 0x7FFu;
        got = NameResolveForPlayer(pva);
        if (got == kPlayerWideName) ++refused;
        *(unsigned*)(player + kPlayerIdOff) = 0x3E8u;
        // 6. the slot's own name pointer is NULL
        SetNameSlotForTest(blkSlots + 0u * kSlotStride, 0x3E8u, never);
        got = NameResolveForPlayer(pva);
        if (got == kPlayerWideName) ++refused;
        // 7. the slot's own name is EMPTY (the engine refuses an empty answer too: `0x007E748F`)
        SetNameSlotForTest(blkSlots + 0u * kSlotStride, 0x3E8u, L"");
        got = NameResolveForPlayer(pva);
        if (got == kPlayerWideName) ++refused;
        // ...and the slot is put back, so the case ends in a state a reader can predict
        SetNameSlotForTest(blkSlots + 0u * kSlotStride, 0x3E8u, hostName);
        got = NameResolveForPlayer(pva);
        const bool backAgain = (got == hostName);

        if (!Check(refused == 7u && backAgain, detail, cap,
                   "case14c: every refusing direction answers with the module's CONSTANT (7 of 7)")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }
        // Each refusal is COUNTED UNDER ITS OWN NAME, and the resolver never wrote anywhere: the
        // synthetic slot table is checked byte for byte after the whole run.
        const struct NRef want[] = {
            { kGuardPlayerNull, 0u }, { kGuardPlayerVtbl, 2u }, { kGuardGi, 4u },
            { kGuardSlotBounds, 6u }, { kGuardSlotMissing, 7u },
            { kGuardNameUnread, 8u }, { kGuardNameUnread, 8u },
        };
        bool counted = true;
        unsigned expect[9];
        for (unsigned i = 0u; i < 9u; ++i) expect[i] = countsBefore[i];
        for (unsigned i = 0u; i < sizeof(want) / sizeof(want[0]); ++i) expect[want[i].countIdx] += 1u;
        for (unsigned i = 0u; i < 9u; ++i) if (g_nameCounts[i] != expect[i]) counted = false;
        if (!Check(counted && g_nameSrcConst == constBefore + 7u, detail, cap,
                   "case14c: each refusal has its own counter (player_null/vtable/gi/bounds/missing/name)")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }
        const unsigned hostSlot = blkSlots + 0u * kSlotStride;
        const wchar_t* slotNameRead = *(const wchar_t**)(ULONG_PTR)(hostSlot + kSlotWideName);
        if (!Check(slotNameRead == hostName && NameRd32(hostSlot + kSlotPlayerId) == 0x3E8u &&
                   NameRd32(hostSlot + kSlotWideName) == (unsigned)(ULONG_PTR)hostName, detail, cap,
                   "case14c: the resolver wrote NOTHING into the slot table it walked")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }

        // The disabled name setting installs the constant path and leaves the
        // per-player resolver unreachable through that site.
        g_nameResolveSrc = 0u;
        g_nameResolveSrcName = "selftest_const";
        unsigned char offPatch[kNameFetchLen];
        EmitNamePatch(offPatch, NameStringVa());
        if (!Check(offPatch[0] == 0xB8u && offPatch[5] == 0xEBu && offPatch[6] == 0x00u &&
                   NameResolveArmed() == false, detail, cap,
                   "case14d: the OFF direction is the module's own constant patch, unarmed")) {
            RestoreNameGiSeam(); g_nameResolveSrc = savedSrc; g_nameResolveSrcName = savedSrcName;
            return 0;
        }
        RestoreNameGiSeam();
        g_nameResolveSrc = savedSrc;
        g_nameResolveSrcName = savedSrcName;
        ResetSession();
        SetSessionForTest(0);
    }

    // Case 15: spawn-identity seam.
    // The REAL handler is driven on the REAL `GameInfo` walk: the fixture MAPS `0x01335A78` and puts
    // a synthetic slot table at `+0x118`, so `GrCommittedId`'s own reads are what is under test and
    // no module variable stands in for the row. Both directions are asserted: an armed companion's
    // hero-shaped draw comes back as the OFFSET that makes the engine's own `add eax,edi` produce
    // the committed ORDINAL (never the committed index - the two differ, section 8e's table), a
    // non-hero draw is returned UNCHANGED, and every refusing direction names itself and returns the
    // engine's own offset.
    {
        unsigned char* const blk = MapNameGiFixture(0x2000u);
        if (!Check(blk != 0, detail, cap,
                   "case15: the fixture mapped the engine's own GameInfo container global")) return 0;
        const unsigned blkSlots = (unsigned)(ULONG_PTR)blk + kGiInContainer + 0x100u;
        if (!Check(SetNameGiForTest(blkSlots, 3u), detail, cap,
                   "case15: the synthetic GameInfo is in place at 0x01335A78 + 0x118")) return 0;
        unsigned char* const slot1 = (unsigned char*)(ULONG_PTR)(blkSlots + 1u * kSlotStride);
        unsigned char* const slot2 = (unsigned char*)(ULONG_PTR)(blkSlots + 2u * kSlotStride);
        // The roster-to-mission mapping is not index+1: Tau index 6 maps to ordinal
        // 7, and Mekboy index 1 maps to ordinal 4.
        const unsigned savedRoster = g_matchRuntime.RosterForTest(), savedId0 = g_matchRuntime.ResolvedForTest(0);
        const unsigned savedId1 = g_matchRuntime.ResolvedForTest(1);
        const bool savedRosterRead = g_matchRuntime.RosterReadForTest();
        const bool savedArmed = g_grArmed, savedInstalled = g_grInstalled;
        const bool savedRowOn = g_grRowOverrideOn;
        SetAiHeroForTestRow(0u, 6u, true, true);      // the store names Tau for companion 1
        SetAiHeroForTestRow(1u, 1u, true, true);      // ...and Mekboy for companion 2
        SetGetRandForTest(8u, 6u, 1u);
        SetNameSlotForTest(blkSlots + 1u * kSlotStride, 0x3E9u, L"AI Companion 1");
        SetNameSlotForTest(blkSlots + 2u * kSlotStride, 0x3EAu, L"AI Companion 2");
        *(unsigned*)(slot1 + kSlotHeroId) = 6u;
        *(unsigned*)(slot2 + kSlotHeroId) = 1u;
        SetGetRandRowForTest(0u, false);

        bool grOk = true;
        do {
        // (a) THE SHAPE FILTER: a wargear draw's shape is not the hero pick and is untouched. The
        //     measured wargear draws are (1,12) and (1,10), so this is the live shape.
        const unsigned pass = ScnOnGetRand(1u, 11u, 9u);
        if (!Check(pass == 9u && GetRandPassedCount() == 1u && GetRandHeroDrawCount() == 0u &&
                   GetRandSteeredCount() == 0u && GetRandRefusalCount() == 0u, detail, cap,
                   "case15a: a non-hero draw's shape returns the engine's own OFFSET unchanged")) {
            grOk = false; break;
        }
        // (b) THE STEER, both companions, in draw order: draw 1 -> slot 1 (index 6 -> ordinal 7),
        //     draw 2 -> slot 2 (index 1 -> ordinal 4). The answer is the OFFSET (ordinal - min), so
        //     the engine's own `add eax,edi` lands on the ordinal.
        const unsigned first  = ScnOnGetRand(1u, 7u, 5u);
        const unsigned second = ScnOnGetRand(1u, 7u, 0u);
        if (!Check(first == 6u && second == 3u && GetRandSteeredCount() == 2u &&
                   GetRandHeroDrawCount() == 2u && g_grSteerId[0] == 6u && g_grSteerOrd[0] == 7u &&
                   g_grSteerId[1] == 1u && g_grSteerOrd[1] == 4u, detail, cap,
                   "case15b: the two companion draws are answered with the committed ORDINALS "
                   "(index 6 -> ordinal 7, index 1 -> ordinal 4), never with the index")) { grOk = false; break; }
        // (c) AN UNEXPECTED THIRD HERO-SHAPED DRAW: refused by name, never steered, and the engine's
        //     own offset comes back.
        const unsigned third = ScnOnGetRand(1u, 7u, 2u);
        if (!Check(third == 2u && GetRandSteeredCount() == 2u &&
                   lstrcmpA(GetRandRefusalName(), kRejectGrExtra) == 0 && g_grRefuseCount[1] == 1u,
                   detail, cap,
                   "case15c: a third hero-shaped draw refuses by name (getrand_extra) and is NOT "
                   "steered")) { grOk = false; break; }
        // (d) THE REFUSING DIRECTIONS, one at a time. Each must return the engine's own offset, count
        //     under its own name and write nothing at all. Each sub-case drives its FIRST hero draw
        //     (which is steered, because it is answerable) and then the draw that must refuse.
        unsigned refused = 0u, named = 0u;
        // 1. ONE armed first row, TWO hero draws: the second row has no commit, so its own missing
        //    identity refuses `commit_never_ran` (draw count is not a committed-row count).
        SetGetRandForTest(8u, 6u, kAiHeroUnset);
        if (ScnOnGetRand(1u, 7u, 4u) == 6u && ScnOnGetRand(1u, 7u, 4u) == 4u) {
            ++refused;
            if (lstrcmpA(GetRandRefusalName(), kRejectGrAbsent) == 0 &&
                g_grRefuseCount[GrGuardIndex(kRejectGrAbsent)] == 1u) ++named;
        }
        // 2. the store's key for companion 2 is absent (the operator never armed it)
        SetAiHeroForTestRow(1u, kAiHeroNone, false, false);
        SetGetRandForTest(8u, 6u, 5u);
        if (ScnOnGetRand(1u, 7u, 4u) == 6u && ScnOnGetRand(1u, 7u, 4u) == 4u) {
            ++refused;
            if (lstrcmpA(GetRandRefusalName(), kRejectGrNokey) == 0 &&
                g_grRefuseCount[GrGuardIndex(kRejectGrNokey)] == 1u) ++named;
        }
        SetAiHeroForTestRow(1u, 1u, true, true);
        // 3. the row disagrees with what this module committed
        SetGetRandForTest(8u, 6u, 1u);
        SetGetRandRowForTest(3u, true);
        if (ScnOnGetRand(1u, 7u, 4u) == 4u) {
            ++refused;
            if (lstrcmpA(GetRandRefusalName(), kRejectGrAbsent) == 0 &&
                g_grRefuseCount[GrGuardIndex(kRejectGrAbsent)] == 1u) ++named;
        }
        SetGetRandRowForTest(0u, false);
        // 4. the committed index is outside the pinned relation (8 has no `heroData` ordinal)
        SetGetRandForTest(8u, 8u, 1u);
        if (ScnOnGetRand(1u, 7u, 4u) == 4u) {
            ++refused;
            if (lstrcmpA(GetRandRefusalName(), kRejectGrRange) == 0 &&
                g_grRefuseCount[GrGuardIndex(kRejectGrRange)] == 1u) ++named;
        }
        // 5. the GameInfo container is NULL: the slot table is unreadable, so nothing is steered
        SetGetRandForTest(8u, 6u, 1u);
        ClearNameGiContainer();
        if (ScnOnGetRand(1u, 7u, 4u) == 4u) {
            ++refused;
            if (lstrcmpA(GetRandRefusalName(), kRejectGrSlot) == 0 &&
                g_grRefuseCount[GrGuardIndex(kRejectGrSlot)] == 1u) ++named;
        }
        SetNameGiForTest(blkSlots, 3u);
        // 6. the roster was never read: an id space is never assumed
        SetGetRandForTest(0u, 6u, 1u);
        if (ScnOnGetRand(1u, 7u, 4u) == 4u) {
            ++refused;
            if (lstrcmpA(GetRandRefusalName(), "getrand_roster") == 0 &&
                g_grRefuseCount[GrGuardIndex("getrand_roster")] == 1u) ++named;
        }
        if (!Check(refused == 6u, detail, cap,
                   "case15d: every refusing direction returns the ENGINE'S OWN offset (6 of 6)")) { grOk = false; break; }
        if (!Check(named == 6u, detail, cap,
                   "case15d: each refusal NAMES itself and counts under its own name "
                   "(extra/nokey/absent/range/slot/roster)")) { grOk = false; break; }
        // (d2) THE MEASURED OPEN-THEN-AI SHAPE: player 1001 in OPEN slot 1 still makes a
        //     hero-shaped draw, while slot 2 is the one committed AI_RANDOM row. The first draw is
        //     refused by the row's missing key; the second must reach slot 2 even though drawIdx=2
        //     and only one AI identity is committed. Its live-row check remains authoritative.
        {
            SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
            SetAiKindForTest(kAiKindOpen, true, "none", kAiKindRandom, true, "none");
            SetGetRandForTest(8u, kAiHeroUnset, 5u);
            SetGetRandRowForTest(0u, false);
            *(unsigned*)(slot1 + kSlotHeroId) = kAiHeroUnset;
            *(unsigned*)(slot2 + kSlotHeroId) = 5u;
            const unsigned openAnswer = ScnOnGetRand(1u, 7u, 4u);
            const unsigned activeAnswer = ScnOnGetRand(1u, 7u, 4u);
            const bool openRefused = openAnswer == 4u &&
                lstrcmpA(GetRandRefusalName(), kRejectGrNokey) == 0 &&
                GetRandRefusalCount() == 1u &&
                g_grRefuseCount[GrGuardIndex(kRejectGrNokey)] == 1u;
            const bool activeSteered = activeAnswer == kHeroOrdinalOfRosterIndex[5u] - 1u &&
                GetRandHeroDrawCount() == 2u && GetRandSteeredCount() == 1u &&
                g_grSteerSlot[0] == 2u && g_grSteerId[0] == 5u &&
                g_grSteerOrd[0] == kHeroOrdinalOfRosterIndex[5u] &&
                g_grRefuseCount[GrGuardIndex(kRejectGrExtra)] == 0u;
            SetAiHeroForTestRow(0u, 6u, true, true);
            SetAiHeroForTestRow(1u, 1u, true, true);
            *(unsigned*)(slot1 + kSlotHeroId) = 6u;
            *(unsigned*)(slot2 + kSlotHeroId) = 1u;
            SetGetRandForTest(8u, 6u, 1u);
            SetGetRandRowForTest(0u, false);
            if (!Check(openRefused && activeSteered, detail, cap,
                       "case15d2: an OPEN row's draw does not consume the active AI commit count; "
                       "slot 2 is steered from its own committed and live row id")) {
                grOk = false; break;
            }
        }
        // (e) THE DISARMED DIRECTION: the handler is a pass-through, and it counts nothing. This is
        //     the compiled default's own shape - with no store key the site is never patched at all
        //     (asserted in the guard self-test's section 1g and by the install line's `inert`).
        SetGetRandDisarmedForTest();
        const unsigned before = GetRandSteeredCount() + GetRandRefusalCount() + GetRandPassedCount();
        const unsigned blind = ScnOnGetRand(1u, 7u, 4u);
        if (!Check(blind == 4u &&
                   (GetRandSteeredCount() + GetRandRefusalCount() + GetRandPassedCount()) == before,
                   detail, cap,
                   "case15e: UNARMED the handler returns the engine's own offset and counts nothing")) { grOk = false; break; }
        // (f) THE DECLARED ROLL, END TO END, ON THE VERY TABLE THE HANDLER WALKS. The COMMIT runs
        //     first (`Complete` on this fixture), so `slot+0x1C` is what the LOADING row is built
        //     from; then the REAL handler answers the two hero-shaped draws. The assertion is the
        //     random-draw pipeline in one place: the dword the loading row carries and the id the SPAWN
        //     is steered to are ONE value per slot, and the two slots' values differ. The direction
        //     that must FAIL BY NAME is driven beside it: a row that no longer carries the resolved
        //     identity (i.e. a loading row and a match that would resolve different identities) is
        //     refused (`getrand_absent`, `row_disagrees_with_commit`) and NOT steered.
        {
            SetGetRandRowForTest(0u, false);
            SetAiRosterForTest(8u, true);
            SetAiSeedForTest(0x0BADF00Du, true);
            SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
            SetAiKindForTest(kAiKindRandom, true, "none", kAiKindRandom, true, "none");
            ResetSession();
            SetSessionForTest(0);
            const unsigned blkGi = (unsigned)(ULONG_PTR)blk + kGiInContainer;
            SetNameGiForTest(blkSlots, 8u);              // `Complete` walks the eight-row table
            SetRace(blkSlots, g_raceText);
            SetWide(blkSlots, L"Local Human");
            for (unsigned r = 1u; r < 8u; ++r) SetAiType(blkSlots + r * kSlotStride, 1u);
            g_rows = 0;
            Complete(blkGi);
            const unsigned c1 = *(unsigned*)(ULONG_PTR)(slot1 + kSlotHeroId);
            const unsigned c2 = *(unsigned*)(ULONG_PTR)(slot2 + kSlotHeroId);
            Log("SCN case15f commit slot1=%u slot2=%u written=%u,%u draws=%u refusals=%u",
                c1, c2, AiHeroWrittenId(0u), AiHeroWrittenId(1u), AiHeroRandomDrawCount(),
                AiHeroRefusalCount());
            if (!Check(c1 < 8u && c2 < 8u && c1 != c2 && AiHeroWrittenId(0u) == c1 &&
                       AiHeroWrittenId(1u) == c2 && AiHeroRandomDrawCount() == 2u, detail, cap,
                       "case15f: the COMMIT resolved one identity per declared slot and the row "
                       "carries exactly the id the module recorded")) { grOk = false; }
            else {
                SetGetRandForTest(8u, c1, c2);           // the seam's own state, as the commit left it
                const unsigned d1 = ScnOnGetRand(1u, 7u, 4u);
                const unsigned d2 = ScnOnGetRand(1u, 7u, 1u);
                if (!Check(GetRandSteeredCount() == 2u && g_grSteerSlot[0] == 1u &&
                           g_grSteerSlot[1] == 2u && g_grSteerId[0] == c1 && g_grSteerId[1] == c2 &&
                           g_grSteerOrd[0] == kHeroOrdinalOfRosterIndex[c1] &&
                           g_grSteerOrd[1] == kHeroOrdinalOfRosterIndex[c2] &&
                           d1 == kHeroOrdinalOfRosterIndex[c1] - 1u &&
                           d2 == kHeroOrdinalOfRosterIndex[c2] - 1u, detail, cap,
                           "case15f: each slot's draw is answered with ITS OWN resolved identity - "
                           "the loading row and the spawn read one value per slot")) { grOk = false; }
                // ... and THE MUTATION THAT MUST FAIL BY NAME: the row stops carrying the id the
                // module resolved (as if the loading row had drawn a different identity). The seam
                // refuses under its own name and does NOT steer, so a mismatch can never be spawned
                // silently. The counters are reset first, so the draw under test is the FIRST
                // hero-shaped draw of its own run - otherwise the third-draw guard would refuse it
                // for the wrong reason and this check would prove nothing.
                *(unsigned*)(slot1 + kSlotHeroId) = (c1 + 1u) % 8u;
                SetGetRandForTest(8u, c1, c2);
                const unsigned disagree = ScnOnGetRand(1u, 7u, 4u);
                if (!Check(disagree == 4u && GetRandSteeredCount() == 0u &&
                           lstrcmpA(GetRandRefusalName(), kRejectGrAbsent) == 0, detail, cap,
                           "case15f: a row that does NOT carry the resolved identity is refused by "
                           "name (getrand_absent) and never steered - the loading row and the match "
                           "cannot resolve different identities silently")) { grOk = false; }
                *(unsigned*)(slot1 + kSlotHeroId) = c1;  // the fixture back to the resolved state
            }
            ClearAiKindForTest();
        }

        // Joined product callback regression: provider -> real sync/row -> real draw,
        // repeated sync, drift refusal and reversed slots on the next generation.
        // The committed IDs are produced only by the native row write/readback.
        if (grOk) {
            const MatchRuntime savedRuntime = g_matchRuntime;
            const unsigned savedRequired = g_productSessionRequired;
            const bool savedOverride = g_productSessionTestOverride;
            const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
            const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
            const unsigned savedHeld = g_productSessionHeld;
            const bool savedRosterOverride = g_aiRosterOverrideOn, savedSeedOverride = g_aiSeedOverrideOn;
            const unsigned savedRosterValue = g_aiRosterOverride, savedSeedValue = g_aiSeedOverride;
            AiHeroChoice savedChoices[2]; memcpy(savedChoices, g_aiHero, sizeof(savedChoices));
            AiKindChoice savedKinds[2]; memcpy(savedKinds, g_aiKind, sizeof(savedKinds));
            const bool savedLoaded = g_aiConfigLoaded, savedPresent = g_aiConfigPresent;
            const unsigned savedInstalls = g_aiInstalls;
            char savedPath[MAX_PATH]; lstrcpynA(savedPath, g_aiConfigPath, sizeof(savedPath));
            char fixture[MAX_PATH];
            bool joined = AiResolveConfigPath(fixture, sizeof(fixture));
            if (joined) {
                char* last = fixture;
                for (char* p = fixture; *p; ++p) if (*p == '\\') last = p;
                *last = '\0'; lstrcatA(fixture, "\\scn_b16_callback_store_selftest.ini");
            }
            const char store[] = "[ai]\r\nai1.kind=AI_RANDOM\r\nai2.kind=OPEN\r\n";
            HANDLE file = joined ? CreateFileA(fixture, GENERIC_WRITE, 0, 0, CREATE_NEW,
                                               FILE_ATTRIBUTE_NORMAL, 0) : INVALID_HANDLE_VALUE;
            const bool fixtureCreated = file != INVALID_HANDLE_VALUE;
            DWORD written = 0u;
            if (file == INVALID_HANDLE_VALUE) joined = false;
            else {
                joined = WriteFile(file, store, sizeof(store) - 1u, &written, 0) != 0 &&
                         written == sizeof(store) - 1u;
                CloseHandle(file);
            }
            if (joined) {
                lstrcpynA(g_aiConfigPath, fixture, sizeof(g_aiConfigPath));
                ResetSession();
                g_matchRuntime.CapturedForTest() = false;
                g_productSessionRequired = 1u; g_productSessionTestOverride = true;
                g_lssProductSessionTestQueryAnswersV1 = 1;
                g_grArmed = true; g_grInstalled = true;
                SetGetRandRowForTest(0u, false);
                SetAiRosterForTest(8u, true); SetAiSeedForTest(0u, false);
                SetSessionForTest(0);
                LssSessionStateV1* product = &g_lssProductSessionTestStateV1;
                memset(product, 0, sizeof(*product));
                product->abi_version = LSS_SESSION_STATE_ABI_V1; product->struct_size = sizeof(*product);
                product->phase = LSS_SESSION_FROZEN; product->start_kind = LSS_START_LOCAL;
                product->global_mode = LSS_MODE_AI; product->generation = product->freeze_generation = 101u;
                product->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
                product->slots[0].kind = LSS_SLOT_AI_RANDOM;
                product->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
                product->slots[0].level = 10u;
                product->slots[1].kind = LSS_SLOT_EMPTY; product->slots[1].fields = LSS_SLOT_HAS_KIND;
                const unsigned gi = (unsigned)(ULONG_PTR)blk + kGiInContainer;
                SetNameGiForTest(blkSlots, 8u);
                SetRace(blkSlots, g_raceText); SetWide(blkSlots, L"Local Human");
                for (unsigned r = 1u; r < 8u; ++r) SetAiType(blkSlots + r * kSlotStride, 1u);
                *(unsigned*)(ULONG_PTR)(gi + kGiSeedOff) = 0x13579BDFu;
                ScnOnSync(gi);
                const unsigned firstId = *(unsigned*)(slot1 + kSlotHeroId);
                joined = firstId < 8u && g_matchRuntime.Resolved(0u) == firstId &&
                         g_matchRuntime.Resolved(1u) == kAiHeroUnset &&
                         g_matchRuntime.Seed() == 0x13579BDFu && g_matchRuntime.Roster() == 8u;
                const unsigned draws = g_aiHeroRandomDraws, repeats = g_aiHeroResolvedRepeats;
                ScnOnSync(gi);
                joined = joined && *(unsigned*)(slot1 + kSlotHeroId) == firstId &&
                         g_aiHeroRandomDraws == draws && g_aiHeroResolvedRepeats == repeats + 1u;
                const unsigned steered = ScnOnGetRand(1u, 7u, 4u);
                const unsigned open = ScnOnGetRand(1u, 7u, 4u);
                joined = joined && steered == kHeroOrdinalOfRosterIndex[firstId] - 1u && open == 4u &&
                         g_productMatchSteered == 1u && g_grSteerSlot[0] == 1u;
                g_grHeroDraws = 0u;
                *(unsigned*)(slot1 + kSlotHeroId) = (firstId + 1u) % 8u;
                const unsigned beforeSteered = g_productMatchSteered;
                const unsigned mismatch = ScnOnGetRand(1u, 7u, 4u);
                joined = joined && mismatch == 4u && g_productMatchSteered == beforeSteered &&
                         lstrcmpA(g_grRefuse, kRejectGrAbsent) == 0;
                *(unsigned*)(slot1 + kSlotHeroId) = firstId;
                product->slots[0].level = 11u;
                const unsigned held = g_productSessionHeld;
                ScnOnSync(gi);
                joined = joined && g_productSessionHeld == held + 1u &&
                         g_matchRuntime.Generation() == 101u && g_matchRuntime.Resolved(0u) == firstId &&
                         ScnOnGetRand(1u, 7u, 4u) == 4u && g_productSessionHeld == held + 2u;

                product->generation = product->freeze_generation = 102u;
                product->slots[0].kind = LSS_SLOT_EMPTY; product->slots[0].fields = LSS_SLOT_HAS_KIND;
                product->slots[0].level = 0u;
                product->slots[1].kind = LSS_SLOT_AI_RANDOM;
                product->slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
                product->slots[1].level = 12u;
                SetNameGiForTest(blkSlots, 8u);
                SetRace(blkSlots, g_raceText); SetWide(blkSlots, L"Local Human");
                for (unsigned r = 1u; r < 8u; ++r) SetAiType(blkSlots + r * kSlotStride, 1u);
                *(unsigned*)(ULONG_PTR)(gi + kGiSeedOff) = 0x2468ACE0u;
                const unsigned resets = g_productMatchResets;
                ScnOnSync(gi);
                const unsigned secondId = *(unsigned*)(slot2 + kSlotHeroId);
                joined = joined && g_productMatchResets == resets + 1u &&
                         g_matchRuntime.Generation() == 102u && g_matchRuntime.Resolved(0u) == kAiHeroUnset &&
                         secondId < 8u && g_matchRuntime.Resolved(1u) == secondId &&
                         g_matchRuntime.Seed() == 0x2468ACE0u && g_grHeroDraws == 0u &&
                         g_productMatchSteered == 0u && g_grSteerSlot[0] == 0u;
                const unsigned openFirst = ScnOnGetRand(1u, 7u, 4u);
                const unsigned secondSteered = ScnOnGetRand(1u, 7u, 4u);
                joined = joined && openFirst == 4u && secondSteered == kHeroOrdinalOfRosterIndex[secondId] - 1u &&
                         g_productMatchSteered == 1u && g_grSteerSlot[0] == 2u;
                char after[sizeof(store)]; DWORD got = 0u;
                file = CreateFileA(fixture, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, 0);
                const bool storeSame = file != INVALID_HANDLE_VALUE &&
                    ReadFile(file, after, sizeof(after), &got, 0) != 0 &&
                    got == sizeof(store) - 1u && memcmp(after, store, got) == 0;
                if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                joined = joined && storeSame;
            }
            if (fixtureCreated) DeleteFileA(fixture);
            lstrcpynA(g_aiConfigPath, savedPath, sizeof(g_aiConfigPath));
            g_matchRuntime = savedRuntime;
            g_productSessionRequired = savedRequired; g_productSessionTestOverride = savedOverride;
            g_lssProductSessionTestStateV1 = savedProvider; g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
            g_productSessionHeld = savedHeld;
            g_aiRosterOverrideOn = savedRosterOverride; g_aiSeedOverrideOn = savedSeedOverride;
            g_aiRosterOverride = savedRosterValue; g_aiSeedOverride = savedSeedValue;
            memcpy(g_aiHero, savedChoices, sizeof(savedChoices)); memcpy(g_aiKind, savedKinds, sizeof(savedKinds));
            g_aiConfigLoaded = savedLoaded; g_aiConfigPresent = savedPresent; g_aiInstalls = savedInstalls;
            Log("SCN case15g product_callback_joined=%s", joined ? "PASS" : "FAIL");
            if (!Check(joined, detail, cap, "case15g: product callbacks preserve frozen, resolved and reset identity"))
                grOk = false;
        }

        // 2-human AI regression (CUSTOM/OPEN, RANDOM/OPEN, OPEN/EMPTY): first (1,7) hero draw
        // steers slot 2 (key=ai2.hero), never slot 1 (HUMAN), and later Wave (1,7) draws are ignored.
        if (grOk) {
            const MatchRuntime savedRuntime = g_matchRuntime;
            const unsigned savedRequired = g_productSessionRequired;
            const bool savedOverride = g_productSessionTestOverride;
            const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
            const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
            const unsigned savedHeld = g_productSessionHeld;
            const bool savedRosterOverride = g_aiRosterOverrideOn, savedSeedOverride = g_aiSeedOverrideOn;
            const unsigned savedRosterValue = g_aiRosterOverride, savedSeedValue = g_aiSeedOverride;
            AiHeroChoice savedChoices[2]; memcpy(savedChoices, g_aiHero, sizeof(savedChoices));
            AiKindChoice savedKinds[2]; memcpy(savedKinds, g_aiKind, sizeof(savedKinds));
            const bool savedLoaded = g_aiConfigLoaded, savedPresent = g_aiConfigPresent;
            const unsigned savedInstalls = g_aiInstalls;
            const unsigned savedMemberSeen = g_memberCountSeen;
            const long savedMemberLast = g_memberCountLast;
            const bool savedGrArmed = g_grArmed, savedGrInstalled = g_grInstalled;

            ResetSession();
            g_matchRuntime.CapturedForTest() = false;
            g_aiHeroLogged = false; g_grSteerLogged = false;
            g_grLastGuard = "none"; g_grLinesWritten = 0u;
            g_productSessionRequired = 1u; g_productSessionTestOverride = true;
            g_lssProductSessionTestQueryAnswersV1 = 1;
            g_grArmed = true; g_grInstalled = true;
            SetGetRandRowForTest(0u, false);
            SetAiRosterForTest(8u, true); SetAiSeedForTest(0u, false);
            SetSessionForTest(0);
            SetMemberCountForTest(1u, 2);

            const unsigned gi = (unsigned)(ULONG_PTR)blk + kGiInContainer;
            auto resetTwoHumanSlots = [&](unsigned seed) {
                SetNameGiForTest(blkSlots, 8u);
                SetRace(blkSlots, g_raceText); SetWide(blkSlots, L"Host Human");
                SetAiType(blkSlots + 0u * kSlotStride, 0u);
                SetAiType(blkSlots + 1u * kSlotStride, 3u);
                SetRace(blkSlots + 1u * kSlotStride, g_raceText); SetWide(blkSlots + 1u * kSlotStride, L"Guest Human");
                for (unsigned r = 2u; r < 8u; ++r) {
                    SetAiType(blkSlots + r * kSlotStride, 1u);
                    *(unsigned*)(ULONG_PTR)(blkSlots + r * kSlotStride + kSlotHeroId) = kAiHeroUnset;
                }
                *(unsigned*)(ULONG_PTR)(gi + kGiSeedOff) = seed;
            };

            // (a) 2-human AI_CUSTOM ("tacmarine" = index 2) steers draw 1 to slot 2, refuses draw 2.
            LssSessionStateV1* product = &g_lssProductSessionTestStateV1;
            memset(product, 0, sizeof(*product));
            product->abi_version = LSS_SESSION_STATE_ABI_V1; product->struct_size = sizeof(*product);
            product->phase = LSS_SESSION_FROZEN; product->start_kind = LSS_START_LOCAL;
            product->global_mode = LSS_MODE_AI; product->generation = product->freeze_generation = 201u;
            product->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE;
            product->slots[0].kind = LSS_SLOT_HUMAN; product->slots[0].fields = LSS_SLOT_HAS_KIND;
            product->slots[1].kind = LSS_SLOT_AI_CUSTOM;
            product->slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
            product->slots[1].level = 20u;
            lstrcpynA(product->slots[1].hero, "tacmarine", sizeof(product->slots[1].hero));
            product->slots[1].gear_count = 1u; product->slots[1].gear[0] = 63u;
            resetTwoHumanSlots(0x51525354u);
            ScnOnSync(gi);
            const unsigned customId = *(unsigned*)(slot2 + kSlotHeroId);
            const unsigned customSteered = ScnOnGetRand(1u, 7u, 4u);
            const unsigned customWave2 = ScnOnGetRand(1u, 7u, 6u);
            bool twoHumanOk = customId == 2u && g_matchRuntime.Resolved(1u) == 2u &&
                              customSteered == kHeroOrdinalOfRosterIndex[2u] - 1u &&
                              g_grSteerSlot[0] == 2u && g_productMatchSteered == 1u &&
                              customWave2 == 6u && lstrcmpA(g_grRefuse, kRejectGrExtra) == 0;

            // (b) Next generation: 2-human AI_RANDOM resolves slot 2, steers draw 1 to slot 2, resets log flags.
            product->generation = product->freeze_generation = 202u;
            product->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
            memset(&product->slots[1], 0, sizeof(product->slots[1]));
            product->slots[1].kind = LSS_SLOT_AI_RANDOM;
            product->slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
            product->slots[1].level = 20u;
            resetTwoHumanSlots(0x61626364u);
            ScnOnSync(gi);
            const unsigned randId = *(unsigned*)(slot2 + kSlotHeroId);
            const unsigned randSteered = ScnOnGetRand(1u, 7u, 3u);
            const unsigned randWave2 = ScnOnGetRand(1u, 7u, 5u);
            twoHumanOk = twoHumanOk && g_aiHeroLogged && g_grSteerLogged &&
                         g_matchRuntime.Resolved(0u) == kAiHeroUnset &&
                         randId < 8u && g_matchRuntime.Resolved(1u) == randId &&
                         randSteered == kHeroOrdinalOfRosterIndex[randId] - 1u &&
                         g_grSteerSlot[0] == 2u && g_productMatchSteered == 1u &&
                         randWave2 == 5u && lstrcmpA(g_grRefuse, kRejectGrExtra) == 0;

            // (c) Next generation: 2-human [HUMAN, EMPTY] (O2-E3 / E2-O3) refuses draw 1 as getrand_nokey.
            product->generation = product->freeze_generation = 203u;
            memset(&product->slots[1], 0, sizeof(product->slots[1]));
            product->slots[1].kind = LSS_SLOT_EMPTY;
            product->slots[1].fields = LSS_SLOT_HAS_KIND;
            resetTwoHumanSlots(0x71727374u);
            ScnOnSync(gi);
            const unsigned openDraw = ScnOnGetRand(1u, 7u, 4u);
            twoHumanOk = twoHumanOk && openDraw == 4u &&
                         g_productMatchSteered == 0u &&
                         lstrcmpA(g_grRefuse, kRejectGrNokey) == 0;

            g_matchRuntime = savedRuntime;
            g_productSessionRequired = savedRequired; g_productSessionTestOverride = savedOverride;
            g_lssProductSessionTestStateV1 = savedProvider; g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
            g_productSessionHeld = savedHeld;
            g_aiRosterOverrideOn = savedRosterOverride; g_aiSeedOverrideOn = savedSeedOverride;
            g_aiRosterOverride = savedRosterValue; g_aiSeedOverride = savedSeedValue;
            memcpy(g_aiHero, savedChoices, sizeof(savedChoices)); memcpy(g_aiKind, savedKinds, sizeof(savedKinds));
            g_aiConfigLoaded = savedLoaded; g_aiConfigPresent = savedPresent; g_aiInstalls = savedInstalls;
            SetMemberCountForTest(savedMemberSeen, savedMemberLast);
            g_grArmed = savedGrArmed; g_grInstalled = savedGrInstalled;
            Log("SCN case15h two_human_getrand=%s", twoHumanOk ? "PASS" : "FAIL");
            if (!Check(twoHumanOk, detail, cap, "case15h: two-human AI steers draw 1 to slot 2 and ignores draw 2"))
                grOk = false;
        }

        } while (0);
        RestoreNameGiSeam();
        g_matchRuntime.RosterForTest() = savedRoster; g_matchRuntime.ResolvedForTest(0) = savedId0; g_matchRuntime.ResolvedForTest(1) = savedId1;
        g_matchRuntime.RosterReadForTest() = savedRosterRead;
        g_grArmed = savedArmed; g_grInstalled = savedInstalled;
        g_grRowOverrideOn = savedRowOn;
        g_grRowOverride = 0u;
        if (!grOk) return 0;
        ResetSession();
        SetSessionForTest(0);
    }

    // Check the log-path boundary on synthetic paths in both directions.
    {
        const char* const ownDir  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules";
        const char* const inside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules\\scenario_logs\\scenario-1.log";
        const char* const upper   = "C:\\PROGRAM FILES (X86)\\STEAM\\STEAMAPPS\\COMMON\\GAME\\MODULES\\SCENARIO_LOGS\\SCENARIO-1.LOG";
        const char* const beside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\other\\scenario-1.log";
        const char* const sibling = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modulesX\\scenario-1.log";
        if (!Check(UnderSelfDir(ownDir, ownDir), detail, cap,
                   "case15a: the module's own directory IS inside itself")) return 0;
        if (!Check(UnderSelfDir(inside, ownDir), detail, cap,
                   "case15b: a Steam path inside the module's OWN directory is ACCEPTED")) return 0;
        if (!Check(UnderSelfDir(upper, ownDir), detail, cap,
                   "case15c: the own-directory prefix test is case-insensitive")) return 0;
        if (!Check(!UnderSelfDir(beside, ownDir), detail, cap,
                   "case15d: a Steam path that is NOT the module's own directory is still REFUSED")) return 0;
        if (!Check(!UnderSelfDir(sibling, ownDir), detail, cap,
                   "case15e: a sibling sharing the prefix is NOT inside the module's directory")) return 0;
    }

    // --- case 16: Tau human host keeps "tau" on slot 0 while computer slots get "eldar" ------
    {
        AiHeroChoice savedChoices[2]; memcpy(savedChoices, g_aiHero, sizeof(savedChoices));
        AiKindChoice savedKinds[2]; memcpy(savedKinds, g_aiKind, sizeof(savedKinds));
        char savedRaceText[sizeof(g_raceText)];
        lstrcpynA(savedRaceText, g_raceText, sizeof(savedRaceText));

        ClearAiKindForTest();
        SetAiHeroForTest(kAiHeroNone, kAiHeroNone, false, false, true, true);
        lstrcpynA(g_raceText, "tau", sizeof(g_raceText));

        Synth sTau;
        ResetSession();
        ZeroSynth(&sTau);
        SetRace(SlotAddr(sTau, 0), g_raceText);
        SetWide(SlotAddr(sTau, 0), L"Local Tau");
        const unsigned tauHostBeforeRace =
            (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(sTau, 0) + kSlotRaceName);
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)sTau.gi);
        bool tauOk = (g_rows == 7u) &&
            (unsigned)(ULONG_PTR)*(char**)(ULONG_PTR)(SlotAddr(sTau, 0) + kSlotRaceName) == tauHostBeforeRace &&
            lstrcmpA(*(char**)(ULONG_PTR)(SlotAddr(sTau, 0) + kSlotRaceName), "tau") == 0;
        for (unsigned k = 0; tauOk && k < kTargetCount; ++k) {
            const unsigned slot = SlotAddr(sTau, kTargetSlots[k]);
            const char* const race = *(const char**)(ULONG_PTR)(slot + kSlotRaceName);
            tauOk = (race != 0) && lstrcmpA(race, MatchRuntime::kComputerSlotFallbackRace) == 0;
        }
        if (!Check(tauOk, detail, cap,
                   "case16a: Tau host preserves slot 0 \"tau\" and falls back computer slots to \"eldar\"")) {
            memcpy(g_aiHero, savedChoices, sizeof(savedChoices));
            memcpy(g_aiKind, savedKinds, sizeof(savedKinds));
            lstrcpynA(g_raceText, savedRaceText, sizeof(g_raceText));
            ResetSession();
            SetSessionForTest(0);
            return 0;
        }

        static char preTauRace[] = "tau";
        ResetSession();
        ZeroSynth(&sTau);
        SetRace(SlotAddr(sTau, 0), g_raceText);
        SetWide(SlotAddr(sTau, 0), L"Local Tau");
        SetAiType(SlotAddr(sTau, 1), kTypeComputerHost);
        SetRace(SlotAddr(sTau, 1), preTauRace);
        SetWide(SlotAddr(sTau, 1), L"Easy Computer Player ?#2");
        g_rows = 0;
        Complete((unsigned)(ULONG_PTR)sTau.gi);
        const char* const repairedRace1 = *(const char**)(ULONG_PTR)(SlotAddr(sTau, 1) + kSlotRaceName);
        const bool repairOk =
            lstrcmpA(*(char**)(ULONG_PTR)(SlotAddr(sTau, 0) + kSlotRaceName), "tau") == 0 &&
            repairedRace1 != 0 && lstrcmpA(repairedRace1, MatchRuntime::kComputerSlotFallbackRace) == 0;

        bool recFallbackOk = false;
        if (repairOk) {
            static unsigned char tauRecFix[0x1000];
            memset(tauRecFix, 0, sizeof(tauRecFix));
            const unsigned handleVa = (unsigned)(ULONG_PTR)tauRecFix;
            const unsigned handleObj = handleVa + 0x20u;
            const unsigned gmV = handleVa + 0x40u;
            const unsigned recVa = handleVa + 0x100u;
            const unsigned elVa = handleVa + 0x500u;
            *(unsigned*)(ULONG_PTR)(handleVa)                = handleObj;
            *(unsigned*)(ULONG_PTR)(handleObj + kGmPtrOff)   = gmV;
            *(unsigned*)(ULONG_PTR)(gmV + kRecordsFirstOff)  = recVa;
            *(unsigned*)(ULONG_PTR)(gmV + kRecordsCountOff)  = 5u;
            *(unsigned*)(ULONG_PTR)(gmV + kRecordsCapOff)    = 8u;
            *(unsigned*)(ULONG_PTR)(gmV + kElementsFirstOff) = elVa;
            *(unsigned*)(ULONG_PTR)(gmV + kElementsCountOff) = 5u;
            *(unsigned*)(ULONG_PTR)(gmV + kElementsCapOff)   = 8u;
            *(unsigned*)(ULONG_PTR)(recVa + 0u * kRecordStride + kRecordRaceIdOff) = 6u;          // Tau host
            *(unsigned*)(ULONG_PTR)(recVa + 1u * kRecordStride + kRecordRaceIdOff) = 1u;          // Eldar companion 1
            *(unsigned*)(ULONG_PTR)(recVa + 2u * kRecordStride + kRecordRaceIdOff) = 1u;          // Eldar companion 2
            *(unsigned*)(ULONG_PTR)(recVa + 3u * kRecordStride + kRecordRaceIdOff) = 0x6669725Fu; // uncovered enemy
            *(unsigned*)(ULONG_PTR)(recVa + 4u * kRecordStride + kRecordRaceIdOff) = 6u;          // stale Tau enemy
            for (unsigned e = 0; e < 5u; ++e) {
                *(unsigned*)(ULONG_PTR)(elVa + e * kElementStride)     = e;
                *(unsigned*)(ULONG_PTR)(elVa + e * kElementStride + 4) = 1000u + e;
            }
            const unsigned savedHandle = g_gmHandleVa;
            g_gmHandleVa = handleVa;
            g_productRows = g_rows;
            CompleteRecords();
            g_gmHandleVa = savedHandle;
            recFallbackOk =
                *(unsigned*)(ULONG_PTR)(recVa + 0u * kRecordStride + kRecordRaceIdOff) == 6u &&
                *(unsigned*)(ULONG_PTR)(recVa + 1u * kRecordStride + kRecordRaceIdOff) == 1u &&
                *(unsigned*)(ULONG_PTR)(recVa + 2u * kRecordStride + kRecordRaceIdOff) == 1u &&
                *(unsigned*)(ULONG_PTR)(recVa + 3u * kRecordStride + kRecordRaceIdOff) == 1u &&
                *(unsigned*)(ULONG_PTR)(recVa + 4u * kRecordStride + kRecordRaceIdOff) == 1u;
        }

        memcpy(g_aiHero, savedChoices, sizeof(savedChoices));
        memcpy(g_aiKind, savedKinds, sizeof(savedKinds));
        lstrcpynA(g_raceText, savedRaceText, sizeof(g_raceText));
        ResetSession();
        SetSessionForTest(0);
        if (!Check(repairOk, detail, cap,
                   "case16b: pre-populated computer slot with \"tau\" is repaired to \"eldar\""))
            return 0;
        if (!Check(recFallbackOk, detail, cap,
                   "case16c: CompleteRecords copies companion \"eldar\" id (1) rather than host \"tau\" id (6)"))
            return 0;
    }

    RestoreSessionSeam();
    return 1;
}

// --- the guard chain, driven on the REAL image (loaded by the host) ---------------------------
unsigned char* g_img = 0;
unsigned g_imgSize = 0;

int LoadImageFile(const char* path) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD size = GetFileSize(h, 0);
    if (size == 0u || size > (64u << 20)) { CloseHandle(h); return 0; }
    if (g_img) { VirtualFree(g_img, 0, MEM_RELEASE); g_img = 0; }
    g_img = (unsigned char*)VirtualAlloc(0, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_img) { CloseHandle(h); return 0; }
    DWORD got = 0;
    const BOOL ok = ReadFile(h, g_img, size, &got, 0);
    CloseHandle(h);
    if (!ok || got != size) { VirtualFree(g_img, 0, MEM_RELEASE); g_img = 0; return 0; }
    g_imgSize = size;
    return 1;
}

Image RealImage() {
    Image im;
    im.map = g_img;
    im.size = g_imgSize;
    im.reportedBase = kImageBase;
    im.synthetic = true;
    return im;
}

// The guard self-test is split in two so the carrier seam it forces is restored on EVERY return
// path - including the failing ones, which are the paths a reader trusts least.
int GuardSelfTestBody(unsigned* detail);

int GuardSelfTest(unsigned* detail) {
    if (!g_img) { *detail = 1u; return 0; }
    // Force both name-site shapes for the guard test and restore the setting.
    const unsigned savedSrc = g_nameResolveSrc;
    const char* savedSrcName = g_nameResolveSrcName;
    // Force the name configuration seam so the guard test is independent of the
    // operator's file, then restore its loaded state.
    const bool savedLoaded = g_nameConfigLoaded;
    g_nameConfigLoaded = true;
    g_nameResolveSrc = kNamesConfigDefault;         // the constant shape first
    g_nameResolveSrcName = "selftest_const";
    // Force the identity seam so the guard test is independent of the operator's
    // store; separate tests exercise both spawn-seam shapes.
    const bool savedLoadedAi = g_aiConfigLoaded;
    const AiHeroChoice savedAi0 = g_aiHero[0], savedAi1 = g_aiHero[1];
    const unsigned savedAiInstalls = g_aiInstalls;
    const char* savedAiRefuse = g_aiInstallRefuse;
    const bool savedGrArmed = g_grArmed, savedGrInst = g_grInstalled;
    g_aiConfigLoaded = true;
    g_aiInstalls = 0u;
    g_aiInstallRefuse = "none";
    AiHeroChoiceDefault(&g_aiHero[0]);
    AiHeroChoiceDefault(&g_aiHero[1]);
    g_grArmed = false;
    g_grInstalled = false;
    const unsigned d = GuardSelfTestBody(detail);
    g_nameConfigLoaded = savedLoaded;
    g_nameResolveSrc = savedSrc;
    g_nameResolveSrcName = savedSrcName;
    g_aiConfigLoaded = savedLoadedAi;
    g_aiHero[0] = savedAi0;
    g_aiHero[1] = savedAi1;
    g_aiInstalls = savedAiInstalls;
    g_aiInstallRefuse = savedAiRefuse;
    g_grArmed = savedGrArmed;
    g_grInstalled = savedGrInst;
    return d;
}

int GuardSelfTestBody(unsigned* detail) {
    unsigned checks = 0;
    Image im = RealImage();
    g_page = (unsigned char*)VirtualAlloc(0, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                          PAGE_EXECUTE_READWRITE);
    if (!g_page) { *detail = 2u; return 0; }
    g_stubVa = (unsigned)(ULONG_PTR)g_page;
    if (!InstallOn(im, "synthetic")) { FreeStubPage(); *detail = 3u; return 0; }
    ++checks;
    // 1b. The current product install selects the guarded per-player name stub.
    // Check the real site, the complete emitted stub and its page-local handler slot.
    {
        const unsigned stubVa = g_stubVa + kProductNameStubOff;
        unsigned char got[kNameFetchLen], want[kNameFetchLen];
        unsigned char wantStub[kProductNameStubLen];
        EmitNameJump(want, kNameFetchVa, stubVa);
        EmitProductNameStub(wantStub, g_stubVa, stubVa, kNameResumeVa, kNativeNameResolverVa);
        if (!ReadBytes(im, kNameFetchVa, got, sizeof(got)) ||
            memcmp(got, want, sizeof(got)) != 0 ||
            memcmp(g_page + kProductNameStubOff, wantStub, sizeof(wantStub)) != 0 ||
            !ProductNameStubHandlerSlotMatches(g_stubVa) ||
            Rd32(g_stubVa + kProductNameHandlerSlot) != (unsigned)(ULONG_PTR)NameHandlerAddress()) {
            *detail = 4u;
            FreeStubPage();
            return 0;
        }
        ++checks;
    }
    // Check that the record stub's indirect call uses the page-based handler slot.
    {
        unsigned char gotHookR[kHookLen];
        bool same = ReadBytes(im, kRecSiteVa, gotHookR, kHookLen);
        if (!same || gotHookR[0] != kHookOpcode) { *detail = 5u; FreeStubPage(); return 0; }
        unsigned char wantStub[kRecStubLen];
        EmitRecStub(wantStub, g_stubVa, g_stubVa + kRecStubOff, kRecContVa, 0);
        unsigned char gotStub[kRecStubLen];
        memcpy(gotStub, g_page + kRecStubOff, kRecStubLen);
        bool stubSame = true;
        for (unsigned i = 0; i < kRecStubLen; ++i) stubSame = stubSame && (gotStub[i] == wantStub[i]);
        unsigned slotVa = 0;
        for (unsigned i = 0; i < 4u; ++i) slotVa |= ((unsigned)wantStub[kRecCallOff + 2u + i]) << (8u * i);
        if (!stubSame || slotVa != g_stubVa + kRecHandlerSlot || !RecStubHandlerSlotMatches(g_stubVa)) {
            *detail = 6u;
            FreeStubPage();
            return 0;
        }
        ++checks;
    }
    // The member-count latch calls its page-based slot, passes the getter's second
    // argument, and replays pop edi / pop esi / ret 8.
    {
        unsigned char gotHookM[kHookLen];
        bool same = ReadBytes(im, kMemSiteVa, gotHookM, kHookLen);
        if (!same || gotHookM[0] != kHookOpcode) { *detail = 7u; FreeStubPage(); return 0; }
        unsigned char wantStub[kMemStubLen];
        EmitMemStub(wantStub, g_stubVa, g_stubVa + kMemStubOff);
        unsigned char gotStub[kMemStubLen];
        memcpy(gotStub, g_page + kMemStubOff, kMemStubLen);
        bool stubSame = true;
        for (unsigned i = 0; i < kMemStubLen; ++i) stubSame = stubSame && (gotStub[i] == wantStub[i]);
        const unsigned char tail[kMemSiteLen] = { 0x5F, 0x5E, 0xC2, 0x08, 0x00 };
        bool tailSame = true;
        for (unsigned i = 0; i < kMemSiteLen; ++i)
            tailSame = tailSame && (wantStub[kMemStubMovOff + i] == tail[i]) &&
                       (wantStub[kMemStubMovOff + i] == kMemSiteBytes[i]);
        const bool pushOk = wantStub[kMemStubPushOff + 0] == 0xFF &&
                            wantStub[kMemStubPushOff + 1] == 0x74 &&
                            wantStub[kMemStubPushOff + 2] == 0x24 &&
                            wantStub[kMemStubPushOff + 3] == (unsigned char)kMemStubPushDisp &&
                            kMemStubPushDisp == 32u + 4u + 0x10u;
        unsigned slotVa2 = 0;
        for (unsigned i = 0; i < 4u; ++i) slotVa2 |= ((unsigned)wantStub[kMemStubCallOff + 2u + i]) << (8u * i);
        if (!stubSame || !tailSame || !pushOk || slotVa2 != g_stubVa + kMemHandlerSlot ||
            !MemStubHandlerSlotMatches(g_stubVa)) {
            *detail = 8u;
            FreeStubPage();
            return 0;
        }
        ++checks;
    }
    // 1d1. force both product-hook directions on the synthetic image, independent of the local
    // carrier: ON writes/read-backs the exact page call and handler; OFF leaves engine bytes intact.
    {
        const unsigned savedRequired = g_productSessionRequired;
        const bool savedInstalled = g_descriptorHookInstalled;
        unsigned char savedSite[sizeof(kDescriptorBuildSiteBytes)];
        unsigned char gotSite[sizeof(kDescriptorBuildSiteBytes)];
        unsigned char wantHook[sizeof(kDescriptorBuildSiteBytes)];
        unsigned char wantWrapper[kDescriptorWrapperLen];
        const bool savedRead = ReadBytes(im, kDescriptorBuildSiteVa, savedSite, sizeof(savedSite));
        EmitDescriptorBuilderCallHook(wantHook, kDescriptorBuildSiteVa,
                                      g_stubVa + kDescriptorWrapperOff, 0);
        EmitDescriptorBuilderWrapper(wantWrapper, g_stubVa,
            g_stubVa + kDescriptorWrapperOff, kDescriptorBuilderVa, 0);

        memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
               sizeof(kDescriptorBuildSiteBytes));
        g_descriptorHookInstalled = false;
        g_productSessionRequired = 1u;
        const bool active = InstallDescriptorBuilderHook(im);
        const bool activeOk = active && g_descriptorHookInstalled &&
            ReadBytes(im, kDescriptorBuildSiteVa, gotSite, sizeof(gotSite)) &&
            memcmp(gotSite, wantHook, sizeof(wantHook)) == 0 &&
            memcmp(g_page + kDescriptorWrapperOff, wantWrapper, sizeof(wantWrapper)) == 0 &&
            Rd32(g_stubVa + kDescriptorHandlerSlot) ==
                (unsigned)(ULONG_PTR)&SoloDescriptorCountMode &&
            DescriptorBuilderWrapperMatches(g_stubVa, g_stubVa + kDescriptorWrapperOff,
                                            kDescriptorBuilderVa);

        memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
               sizeof(kDescriptorBuildSiteBytes));
        g_descriptorHookInstalled = false;
        g_productSessionRequired = 0u;
        const bool inactive = InstallDescriptorBuilderHook(im);
        const bool inactiveOk = inactive && !g_descriptorHookInstalled &&
            WindowMatches(im, kDescriptorBuildSiteVa, kDescriptorBuildSiteBytes,
                          sizeof(kDescriptorBuildSiteBytes));

        if (savedRead) memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), savedSite,
                              sizeof(savedSite));
        g_descriptorHookInstalled = savedInstalled;
        g_productSessionRequired = savedRequired;
        if (!savedRead || !activeOk || !inactiveOk) {
            *detail = 19u; FreeStubPage(); return 0;
        }
        ++checks;
    }
    // Reinstall on a pristine image with a stale test setting requesting the old
    // constant path. Current product initialization must still select the real
    // per-player stub, with the correct continuation and handler-slot ABI.
    {
        memcpy(im.map + (kNameFetchVa - kImageBase), kNameFetchBytes, kNameFetchLen);
        memcpy(im.map + (kSiteVa - kImageBase), kSiteBytes, kHookLen);
        memcpy(im.map + (kRecSiteVa - kImageBase), kRecSiteBytes, kRecSiteLen);
        memcpy(im.map + (kMemSiteVa - kImageBase), kMemSiteBytes, kMemSiteLen);
        memcpy(im.map + (kGetRandSiteVa - kImageBase), kGetRandSiteBytes, kGetRandSiteLen);
        memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
               sizeof(kDescriptorBuildSiteBytes));
        g_descriptorHookInstalled = false;
        g_nameResolveSrc = 0u;
        if (!InstallOn(im, "synthetic-product-name")) { *detail = 13u; FreeStubPage(); return 0; }
        const unsigned stubVa = g_stubVa + kProductNameStubOff;
        unsigned char got[kNameFetchLen], want[kNameFetchLen];
        unsigned char wantStub[kProductNameStubLen];
        EmitNameJump(want, kNameFetchVa, stubVa);
        EmitProductNameStub(wantStub, g_stubVa, stubVa, kNameResumeVa, kNativeNameResolverVa);
        const bool valid = g_productSessionRequired == 1u && NameResolveArmed() &&
            ReadBytes(im, kNameFetchVa, got, sizeof(got)) &&
            memcmp(got, want, sizeof(got)) == 0 &&
            memcmp(g_page + kProductNameStubOff, wantStub, sizeof(wantStub)) == 0 &&
            ProductNameStubHandlerSlotMatches(g_stubVa) &&
            Rd32(g_stubVa + kProductNameHandlerSlot) == (unsigned)(ULONG_PTR)NameHandlerAddress();
        if (!valid) { *detail = 14u; FreeStubPage(); return 0; }
        memcpy(im.map + (kNameFetchVa - kImageBase), kNameFetchBytes, kNameFetchLen);
        memcpy(im.map + (kSiteVa - kImageBase), kSiteBytes, kHookLen);
        memcpy(im.map + (kRecSiteVa - kImageBase), kRecSiteBytes, kRecSiteLen);
        memcpy(im.map + (kMemSiteVa - kImageBase), kMemSiteBytes, kMemSiteLen);
        memcpy(im.map + (kGetRandSiteVa - kImageBase), kGetRandSiteBytes, kGetRandSiteLen);
        memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
               sizeof(kDescriptorBuildSiteBytes));
        g_descriptorHookInstalled = false;
        ++checks;
    }
    // Product installs the spawn seam before the frozen slot choices exist. Check
    // both configured-identity and no-preconfigured-identity initial states.
    {
        const bool savedLoadedAi = g_aiConfigLoaded;
        const AiHeroChoice saved0 = g_aiHero[0], saved1 = g_aiHero[1];
        const unsigned savedInstalls = g_aiInstalls;
        const char* savedInstallRefuse = g_aiInstallRefuse;
        const bool savedGrArmed = g_grArmed, savedGrInst = g_grInstalled;
        g_aiConfigLoaded = true;
        g_aiInstalls = 0u;
        g_aiInstallRefuse = "none";
        // THE IMAGE GOES BACK FIRST, all FIVE sites: the sections above left this module's own
        // patches in the synthetic image, and an install against those would refuse by name before it
        // ever reached the seam.
        memcpy(im.map + (kGetRandSiteVa - kImageBase), kGetRandSiteBytes, kGetRandSiteLen);
        memcpy(im.map + (kNameFetchVa - kImageBase), kNameFetchBytes, kNameFetchLen);
        memcpy(im.map + (kSiteVa - kImageBase), kSiteBytes, kHookLen);
        memcpy(im.map + (kRecSiteVa - kImageBase), kRecSiteBytes, kRecSiteLen);
        memcpy(im.map + (kMemSiteVa - kImageBase), kMemSiteBytes, kMemSiteLen);
        // (i) ARMED
        SetAiHeroForTestRow(0u, 6u, true, true);
        SetAiHeroForTestRow(1u, kAiHeroNone, true, true);
        memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
               sizeof(kDescriptorBuildSiteBytes));
        g_descriptorHookInstalled = false;
        bool armedOk = InstallOn(im, "synthetic-getrand-armed");
        if (armedOk) {
            unsigned char got[kGetRandSiteLen];
            unsigned char want[kGetRandSiteLen];
            EmitGetRandHook(want, kGetRandSiteVa, g_stubVa + kGetRandStubOff);
            armedOk = ReadBytes(im, kGetRandSiteVa, got, kGetRandSiteLen);
            for (unsigned i = 0; armedOk && i < kGetRandSiteLen; ++i) armedOk = (got[i] == want[i]);
            unsigned rel = 0;
            for (unsigned i = 0; i < 4u; ++i) rel |= ((unsigned)got[1u + i]) << (8u * i);
            armedOk = armedOk && got[0] == kHookOpcode && got[5] == 0x90u && got[6] == 0x90u &&
                      got[7] == 0x90u &&
                      (unsigned)(kGetRandSiteVa + kJmpLen + (int)rel) == g_stubVa + kGetRandStubOff &&
                      GetRandStubHandlerSlotMatches(g_stubVa) &&
                      Rd32(g_stubVa + kGetRandHandlerSlot) ==
                          (unsigned)(ULONG_PTR)GetRandHandlerAddress() &&
                      g_grArmed && g_grInstalled && !g_grContDetour;
        }
        // (ii) No preconfigured identity, on a pristine image: product still installs
        // the seam because the frozen session supplies the choices later.
        memcpy(im.map + (kGetRandSiteVa - kImageBase), kGetRandSiteBytes, kGetRandSiteLen);
        memcpy(im.map + (kNameFetchVa - kImageBase), kNameFetchBytes, kNameFetchLen);
        memcpy(im.map + (kSiteVa - kImageBase), kSiteBytes, kHookLen);
        memcpy(im.map + (kRecSiteVa - kImageBase), kRecSiteBytes, kRecSiteLen);
        memcpy(im.map + (kMemSiteVa - kImageBase), kMemSiteBytes, kMemSiteLen);
        SetAiHeroForTestRow(0u, kAiHeroNone, true, true);
        SetAiHeroForTestRow(1u, kAiHeroNone, true, true);
        // Zero the handler slot so installation must populate the real target again.
        PutU32(g_page + kGetRandHandlerSlot, 0u);
        memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
               sizeof(kDescriptorBuildSiteBytes));
        g_descriptorHookInstalled = false;
        unsigned char expectedProductHook[kGetRandSiteLen];
        EmitGetRandHook(expectedProductHook, kGetRandSiteVa, g_stubVa + kGetRandStubOff);
        const bool noPresetOk = InstallOn(im, "synthetic-getrand-current") &&
                           WindowMatches(im, kGetRandSiteVa, expectedProductHook, kGetRandSiteLen) &&
                           g_grArmed && g_grInstalled &&
                           Rd32(g_stubVa + kGetRandHandlerSlot) ==
                               (unsigned)(ULONG_PTR)GetRandHandlerAddress();
        // ...and the image goes back for the mutation walk.
        memcpy(im.map + (kGetRandSiteVa - kImageBase), kGetRandSiteBytes, kGetRandSiteLen);
        memcpy(im.map + (kNameFetchVa - kImageBase), kNameFetchBytes, kNameFetchLen);
        memcpy(im.map + (kSiteVa - kImageBase), kSiteBytes, kHookLen);
        memcpy(im.map + (kRecSiteVa - kImageBase), kRecSiteBytes, kRecSiteLen);
        memcpy(im.map + (kMemSiteVa - kImageBase), kMemSiteBytes, kMemSiteLen);
        g_aiConfigLoaded = savedLoadedAi;
        g_aiHero[0] = saved0; g_aiHero[1] = saved1;
        g_aiInstalls = savedInstalls;
        g_aiInstallRefuse = savedInstallRefuse;
        g_grArmed = savedGrArmed; g_grInstalled = savedGrInst;
        if (!armedOk || !noPresetOk) { *detail = 17u; FreeStubPage(); return 0; }
        ++checks;
    }
    memcpy(im.map + (kSiteVa - kImageBase), kSiteBytes, kHookLen);
    // ...and the (a0) name patch, for the same reason: every mutation below must be tested against an
    // image that is otherwise pristine, or the name window would mismatch first and mask the guard the
    // mutation is about.
    memcpy(im.map + (kNameFetchVa - kImageBase), kNameFetchBytes, kNameFetchLen);
    // ...and the record-completion site, for the same reason.
    memcpy(im.map + (kRecSiteVa - kImageBase), kRecSiteBytes, kRecSiteLen);
    // ...and the READ-ONLY member-count latch site (site 4), likewise.
    memcpy(im.map + (kMemSiteVa - kImageBase), kMemSiteBytes, kMemSiteLen);
    memcpy(im.map + (kDescriptorBuildSiteVa - kImageBase), kDescriptorBuildSiteBytes,
           sizeof(kDescriptorBuildSiteBytes));
    g_descriptorHookInstalled = false;
    // 2. every pinned window refuses BY NAME, one mutated byte at a time
    struct W { const char* name; unsigned va; unsigned len; const char* guard; };
    const W ws[] = {
        { "site",          kSiteVa,        5u,  kRejectSite },
        { "prolog",        kContVa,        5u,  kRejectProlog },
        { "count_read",    kCountReadVa,   6u,  kRejectCount },
        { "name_read",     kNameReadVa,    4u,  kRejectNameRead },
        { "race_read",     kRaceReadVa,    3u,  kRejectRaceRead },
        { "accessor",      kAccessorVa,    10u, kRejectAccessor },
        { "wide_assign",   kWideAssignVa,  6u,  kRejectWideW },
        { "narrow_assign", kNarrowAssignVa,6u,  kRejectNarrowW },
        { "local_human",   kLocalHumanVa,  24u, kRejectLiterals },
        { "ai_literal",    kAiLiteralVa,   6u,  kRejectLiterals },
        { "unknown_race",  kUnknownRaceVa, 13u, kRejectUnknown  },
        { "descriptor_build_site", kDescriptorBuildSiteVa, 5u, kRejectDescriptorSite },
        { "descriptor_count_route", kDescriptorCountRouteVa, 3u, kRejectDescriptorRoute },
        { "descriptor_count_bound", kDescriptorCountBoundVa, 3u, kRejectDescriptorRoute },
        { "descriptor_fixed_route", kDescriptorFixedRouteVa, 3u, kRejectDescriptorRoute },
        { "descriptor_fixed_bound", kDescriptorFixedBoundVa, 3u, kRejectDescriptorRoute },
        { "descriptor_builder_return", kDescriptorBuilderReturnVa, 3u, kRejectDescriptorRoute },
        { "name_fetch",    kNameFetchVa,        kNameFetchLen, kRejectNameSite },
        { "name_empty",    kNameEmptyVa,        2u,            kRejectNameSite },
        { "name_resume",   kNameResumeVa,       2u,            kRejectNameSite },
        { "name_setter",   kPlayerNameSetterVa, 6u,            kRejectNameSite },
        { "slot_scan",     kSlotScanVa,         20u,           kRejectNameSite },
        { "slot_scan_cmp", kSlotScanCmpVa,      6u,            kRejectNameSite },
        { "slot_accessor", kSlotAccessorVa,     6u,            kRejectNameSite },
        { "player_getid",  kPlayerGetIdCallVa,  15u,           kRejectNameSite },
        { "rec_site",      kRecSiteVa,          kRecSiteLen,   kRejectRecSite },
        { "rec_cont",      kRecContVa,          2u,            kRejectRecSite },
        { "mem_site",      kMemSiteVa,          kMemSiteLen,   kRejectMemSite },
        { "getrand_site",  kGetRandSiteVa,      kGetRandSiteLen, kRejectGrSite },
    };
    for (unsigned w = 0; w < sizeof(ws) / sizeof(ws[0]); ++w) {
        for (unsigned b = 0; b < ws[w].len; ++b) {
            const unsigned va = ws[w].va + b;
            const unsigned char orig = im.map[va - kImageBase];
            im.map[va - kImageBase] = (unsigned char)(orig ^ 0xA5u);
            const unsigned refusedBefore = g_refused;
            const bool refused = !InstallOn(im, "mutated");
            im.map[va - kImageBase] = orig;
            if (refused && g_refused == refusedBefore + 1u &&
                lstrcmpA(g_refuseReason, ws[w].guard) == 0) { ++checks; continue; }
            *detail = 100u + w * 32u + b;
            FreeStubPage();
            return 0;
        }
    }
    // 3. an identity mutation refuses too
    {
        const unsigned char orig = im.map[0x3C];
        im.map[0x3C] = (unsigned char)(orig ^ 0xFFu);
        const unsigned before = g_refused;
        const bool refused = !InstallOn(im, "identity");
        im.map[0x3C] = orig;
        if (refused && g_refused == before + 1u && lstrcmpA(g_refuseReason, kRejectIdentity) == 0) ++checks;
        else { *detail = 900u; FreeStubPage(); return 0; }
    }
    // 4. the read-back seam refuses and restores
    {
        g_injectReadback = g_readbacks + 1u;
        const unsigned before = g_refused, reverts = g_reverts;
        const bool refused = !InstallOn(im, "readback");
        g_injectReadback = 0u;
        char got[3 * 8];
        Hex(im, kSiteVa, kHookLen, got, sizeof(got));
        const bool restored = WindowMatches(im, kSiteVa, kSiteBytes, kHookLen);
        if (refused && g_refused == before + 1u && g_reverts == reverts + 1u && restored &&
            lstrcmpA(g_refuseReason, kRejectReadback) == 0) ++checks;
        else { *detail = 901u; FreeStubPage(); return 0; }
    }
    // 5. the stub-page refusal on an exhausted walk
    {
        g_testRejectAll = 1u;
        char det[256];
        det[0] = '\0';
        unsigned char* p = AllocStubPage(det, sizeof(det));
        g_testRejectAll = 0u;
        if (p == 0 && g_pageRejects > 0u) ++checks;
        else { *detail = 902u; FreeStubPage(); return 0; }
    }
    FreeStubPage();
    *detail = checks;
    return 1;
}

// --- the emitted stub, EXECUTED on the real CPU -------------------------------------------------
// The stub calls the module's OWN handler (ScnOnSync) and then runs the displaced instruction, so
// this test proves four things on the real CPU rather than on paper: the argument survives
// pushad/pushfd and arrives as the handler's argument, the handler is entered exactly once, the
// call/return shape of `call dword [handler slot]` is balanced, and EAX after the continuation is
// the displaced instruction's `mov eax,0xF0EB7E`. The SITE-4 latch stub is executed in the same test
// through `scn_mem_exec_driver`, which builds the getter's own tail frame; the SITE-2 name stub
// through `scn_name_exec_driver`, which builds the frame the fallback block has at the site and
// returns the EAX the resume would consume.
extern "C" int scn_exec_driver(void* stub, unsigned gi);
extern "C" void scn_exec_continue();
extern "C" int scn_mem_exec_driver(void* stub, unsigned outVec);
extern "C" {
unsigned g_syncExecFlags = 0u;
unsigned g_syncExecFlagsBefore = 0u;
unsigned g_syncExecEntryEsp = 0u;
unsigned g_syncExecResumeEsp = 0u;
unsigned g_syncExecAnswer = 0u;
unsigned g_syncExecEbx = 0u, g_syncExecEsi = 0u, g_syncExecEdi = 0u;
unsigned g_syncExecEbxBefore = 0u, g_syncExecEsiBefore = 0u, g_syncExecEdiBefore = 0u;
unsigned g_syncExecStub = 0u;
}

// What the name stub's execution observed, written by `scn_name_exec_continue` (scenario_thunks.S).
// The driver plants the engine's frame at the site, sets a known EFLAGS pattern and enters the REAL
// stub with a `jmp`; the continuation - the test's stand-in for `0x007E7479` - fills this record and
// returns the answer in EAX. The struct's layout IS the assembly's, field for field: it is asserted
// below so a reordering on either side is a build failure rather than a silent misread.
//
// ExecSelfTest checks the resumed values as well as the emitted bytes.
struct ExecRegs {
    unsigned Flags;         // +0x00  EFLAGS at the continuation: pushfd/popfd must restore the pattern
    unsigned Esp;           // +0x04  ESP at the continuation - must equal EnterEsp
    unsigned EnterEsp;      // +0x08  the ESP the driver handed the stub
    unsigned Ebx;           // +0x0C  EBX at the continuation: the Player the resume keeps using
    unsigned Esi;           // +0x10  ESI at the continuation
    unsigned Edi;           // +0x14  EDI at the continuation
    unsigned Ebp;           // +0x18  EBP at the continuation: the driver's frame pointer
    unsigned FrameEbp;      // +0x1C  ...as the driver itself recorded it before the `jmp`
    unsigned Player;        // +0x20  the Player the driver handed over (the caller's own copy)
    unsigned ResumeWord;    // +0x24  [EnterEsp] AFTER the stub: must still be the marker
    unsigned FlagsBefore;   // +0x28  the EFLAGS pattern the driver set BEFORE the stub
    unsigned Answer;        // +0x2C  the EAX at the continuation: the operand of `mov ecx,eax`
    unsigned Canary[4];     // +0x30  the four frame canaries ABOVE the resume word, still intact
};
static_assert(sizeof(ExecRegs) == 0x40u, "the record is exactly what scenario_thunks.S writes");
static_assert(__builtin_offsetof(ExecRegs, Answer) == 0x2Cu &&
              __builtin_offsetof(ExecRegs, ResumeWord) == 0x24u &&
              __builtin_offsetof(ExecRegs, EnterEsp) == 0x08u &&
              __builtin_offsetof(ExecRegs, Canary) == 0x30u,
              "the fields the assembly stores by displacement must stay where it stores them");
extern "C" int scn_name_exec_driver(void* stub, unsigned handler, unsigned marker, unsigned player,
                                    ExecRegs* out);
extern "C" unsigned scn_descriptor_exec_driver(void* wrapper, unsigned descriptorVector,
                                                unsigned recordsVector, unsigned arg0,
                                                unsigned flags, unsigned arg2, unsigned arg3,
                                                unsigned arg4, unsigned* balanced);
extern "C" int scn_descriptor_fake_native(void);
extern "C" {
unsigned g_descriptorExecEax = 0u;
unsigned g_descriptorExecEcx = 0u;
unsigned g_descriptorExecArgs[5] = { 0u, 0u, 0u, 0u, 0u };
unsigned g_descriptorExecManager = 0u;
unsigned g_descriptorExecForce = 0u;
}
// The SPAWN-IDENTITY seam's executed-stub machinery (scenario_thunks.S, section 8e): it plants the
// register and FP state `World_GetRand` has at 0x008D1CB4, enters the REAL stub with a `jmp` and
// returns the EAX the continuation saw - the value the engine's own `add eax,edi` consumes.
extern "C" int scn_getrand_exec_driver(void* stub, unsigned min, unsigned range, ExecRegs* out);
extern "C" void scn_getrand_exec_continue(void);
extern "C" unsigned __cdecl scn_getrand_exec_probe(unsigned min, unsigned range, unsigned offset);
extern "C" unsigned g_grExecArgs[3];// The stub's continuation in this test (scenario_thunks.S): it stands where `0x007E7479` stands in
// the engine, captures what the stub left and returns the answer to the driver's caller.
extern "C" void scn_name_exec_continue(void);
// The assembly probe handler (scenario_thunks.S) and the handle it recorded. The probe is assembly
// because a cdecl C/C++ handler may clobber EBX, and EBX is exactly what this test must observe.
extern "C" const wchar_t* __cdecl scn_name_exec_argprobe(unsigned handle);
extern "C" unsigned g_nameExecLastArg;
// The answer the probe handler returns: it is what the "Player" carries at `+0x28`, so the test
// primes that word with this process-lifetime literal and then compares both the answer EAX and the
// continuation's copy of it against this pointer.
static wchar_t kNameProbeAnswer[] = L"probe-answer";

// The wide name the executed-stub test's synthetic slot carries. A process-lifetime literal, so the
// pointer the resolver returns is comparable by value.
static wchar_t kNameResumeTestName[] = L"HostPlayer";

int ProductDeniedSyncStubExecSelfTest() {
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const bool savedCaptured = g_matchRuntime.CapturedForTest();
    const unsigned savedGeneration = g_matchRuntime.GenerationForTest();
    const LssSessionStateV1 savedSnapshot = g_matchRuntime.SnapshotForTest();
    const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
    const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
    const unsigned savedHeld = g_productSessionHeld;
    const unsigned savedRows = g_rows, savedProductRows = g_productRows;
    const unsigned savedRuntimeRefusals = g_runtimeRefusals;
    const char* savedRuntimeRefuse = g_runtimeRefuse;
    const unsigned savedLastGi = g_lastGi;
    const long savedInHandler = g_inHandler;
    int fail = 0;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, kStubPageBytes,
        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) return 0;
    unsigned char stub[kStubLen];
    EmitStub(stub, (unsigned)(ULONG_PTR)page, (unsigned)(ULONG_PTR)&scn_exec_continue, 0);
    memcpy(page, stub, sizeof(stub));
    EmitPageHandlerSlot(page, (unsigned)(ULONG_PTR)&ScnOnSync);
    FlushInstructionCache(GetCurrentProcess(), page, kStubLen);
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    g_matchRuntime.CapturedForTest() = false;
    g_matchRuntime.GenerationForTest() = 0u;
    g_inHandler = 0;
    for (unsigned test = 0u; test < 3u && !fail; ++test) {
        LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
        memset(s, 0, sizeof(*s));
        s->abi_version = LSS_SESSION_STATE_ABI_V1;
        s->struct_size = sizeof(*s);
        s->phase = LSS_SESSION_FROZEN;
        s->start_kind = LSS_START_LOCAL;
        s->global_mode = LSS_MODE_AI;
        s->generation = 10u;
        s->freeze_generation = 10u;
        s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        s->slots[0].kind = LSS_SLOT_AI_RANDOM;
        s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        s->slots[0].level = 10u;
        s->slots[1].kind = LSS_SLOT_EMPTY;
        s->slots[1].fields = LSS_SLOT_HAS_KIND;
        g_lssProductSessionTestQueryAnswersV1 = 1;
        if (test == 0u) {
            s->start_kind = LSS_START_VANILLA_SEARCH;
            s->global_mode = LSS_MODE_VANILLA;
        } else if (test == 1u) {
            s->generation = 10u;
            s->freeze_generation = 9u;
        } else {
            g_lssProductSessionTestQueryAnswersV1 = 0;
        }
        g_matchRuntime.CapturedForTest() = false;
        const unsigned heldBefore = g_productSessionHeld;
        const unsigned rowsBefore = g_rows, productRowsBefore = g_productRows;
        const unsigned refusalsBefore = g_runtimeRefusals;
        g_lastGi = 0xFFFFFFFFu;
        const int answer = scn_exec_driver(page, 0u);
        const bool nativeFlags = ((g_syncExecFlags ^ g_syncExecFlagsBefore) & ~0x2u) == 0u;
        if (answer != (int)0x00F0EB7Eu || g_syncExecAnswer != 0x00F0EB7Eu || !nativeFlags ||
            g_syncExecResumeEsp != g_syncExecEntryEsp || g_syncExecEbx != g_syncExecEbxBefore ||
            g_syncExecEsi != g_syncExecEsiBefore || g_syncExecEdi != g_syncExecEdiBefore ||
            g_productSessionHeld != heldBefore + 1u || g_matchRuntime.CapturedForTest() ||
            g_rows != rowsBefore || g_productRows != productRowsBefore ||
            g_runtimeRefusals != refusalsBefore || g_lastGi != 0u) fail = (int)test + 1;
    }
    VirtualFree(page, 0, MEM_RELEASE);
    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_matchRuntime.CapturedForTest() = savedCaptured;
    g_matchRuntime.GenerationForTest() = savedGeneration;
    g_matchRuntime.SnapshotForTest() = savedSnapshot;
    g_lssProductSessionTestStateV1 = savedProvider;
    g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
    g_productSessionHeld = savedHeld;
    g_rows = savedRows; g_productRows = savedProductRows;
    g_runtimeRefusals = savedRuntimeRefusals; g_runtimeRefuse = savedRuntimeRefuse;
    g_lastGi = savedLastGi; g_inHandler = savedInHandler;
    return fail == 0;
}

unsigned g_productNameNativeArg = 0u;
extern "C" const wchar_t* __cdecl scn_product_name_sentinel(unsigned player) {
    g_nameExecLastArg = player;
    return (const wchar_t*)(ULONG_PTR)kProductNameFallbackSentinel;
}

int ProductNameStubExecSelfTest(unsigned* detail) {
    if (detail) *detail = 0u;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, kStubPageBytes,
        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) { if (detail) *detail = 1u; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned stubVa = pageVa + kProductNameStubOff;
    const unsigned nativeVa = pageVa + 0x600u;
    unsigned char stub[kProductNameStubLen];
    EmitProductNameStub(stub, pageVa, stubVa,
                        (unsigned)(ULONG_PTR)&scn_name_exec_continue, nativeVa);
    memcpy(page + kProductNameStubOff, stub, sizeof(stub));
    if (!ProductNameStubHandlerSlotMatches(pageVa)) {
        VirtualFree(page, 0, MEM_RELEASE); if (detail) *detail = 2u; return 0;
    }
    unsigned char* native = page + 0x600u;
    native[0] = 0xA3; PutU32(native + 1u, (unsigned)(ULONG_PTR)&g_productNameNativeArg);
    native[5] = 0xB8; PutU32(native + 6u, (unsigned)(ULONG_PTR)kNameProbeAnswer); native[10] = 0xC3;
    unsigned char player[0x100];
    memset(player, 0, sizeof(player));
    *(const wchar_t**)(player + 0x28u) = kNameProbeAnswer;
    const unsigned playerVa = (unsigned)(ULONG_PTR)player;
    ExecRegs regs;
    int fail = 0;

    PutU32(page + kProductNameHandlerSlot, (unsigned)(ULONG_PTR)&scn_name_exec_argprobe);
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);
    memset(&regs, 0, sizeof(regs));
    g_nameExecLastArg = 0u; g_productNameNativeArg = 0xDEADBEEFu;
    const int active = scn_name_exec_driver(page + kProductNameStubOff,
        (unsigned)(ULONG_PTR)&scn_name_exec_argprobe, 0xCAFEBABEu, playerVa, &regs);
    if (active != (int)(unsigned)(ULONG_PTR)kNameProbeAnswer ||
        regs.Answer != (unsigned)(ULONG_PTR)kNameProbeAnswer || g_nameExecLastArg != playerVa ||
        g_productNameNativeArg != 0xDEADBEEFu || regs.Esp != regs.EnterEsp ||
        regs.Ebx != playerVa || regs.Esi != 0x22222222u || regs.Edi != 0x33333333u ||
        regs.ResumeWord != 0xCAFEBABEu ||
        ((regs.Flags ^ regs.FlagsBefore) & ~0x2u) != 0u) fail = 3;

    PutU32(page + kProductNameHandlerSlot, (unsigned)(ULONG_PTR)&scn_product_name_sentinel);
    FlushInstructionCache(GetCurrentProcess(), page + kProductNameHandlerSlot, 4u);
    memset(&regs, 0, sizeof(regs));
    g_nameExecLastArg = 0u; g_productNameNativeArg = 0u;
    const int replay = scn_name_exec_driver(page + kProductNameStubOff,
        (unsigned)(ULONG_PTR)&scn_product_name_sentinel, 0xCAFEBABEu, playerVa, &regs);
    if (!fail && (replay != (int)(unsigned)(ULONG_PTR)kNameProbeAnswer ||
        regs.Answer != (unsigned)(ULONG_PTR)kNameProbeAnswer || g_nameExecLastArg != playerVa ||
        g_productNameNativeArg != 0x33333333u || regs.Esp != regs.EnterEsp ||
        regs.Ebx != playerVa || regs.Esi != 0x22222222u || regs.Edi != 0x33333333u ||
        regs.ResumeWord != 0xCAFEBABEu || ((regs.Flags ^ regs.FlagsBefore) & ~0x2u) != 0u)) fail = 4;

    // The actual product handler must choose that same sentinel for VANILLA. Execute it through
    // the emitted branch so the native resolver receives EDI, returns its value in EAX, and the
    // stub restores the caller's frame and flags.
    if (!fail) {
        const unsigned savedRequired = g_productSessionRequired;
        const bool savedOverride = g_productSessionTestOverride;
        const bool savedCaptured = g_matchRuntime.CapturedForTest();
        const unsigned savedGeneration = g_matchRuntime.GenerationForTest();
        const LssSessionStateV1 savedSnapshot = g_matchRuntime.SnapshotForTest();
        const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
        const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
        const unsigned savedHeld = g_productSessionHeld, savedPlayer = g_lastNamePlayer;
        LssSessionStateV1 cached;
        memset(&cached, 0, sizeof(cached));
        cached.abi_version = LSS_SESSION_STATE_ABI_V1; cached.struct_size = sizeof(cached);
        cached.phase = LSS_SESSION_FROZEN; cached.start_kind = LSS_START_LOCAL;
        cached.global_mode = LSS_MODE_AI; cached.generation = cached.freeze_generation = 4u;
        cached.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        cached.slots[0].kind = LSS_SLOT_AI_RANDOM;
        cached.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        cached.slots[0].level = 10u;
        cached.slots[1].kind = LSS_SLOT_EMPTY; cached.slots[1].fields = LSS_SLOT_HAS_KIND;
        g_matchRuntime.SnapshotForTest() = cached; g_matchRuntime.GenerationForTest() = 4u; g_matchRuntime.CapturedForTest() = true;
        g_productSessionRequired = 1u; g_productSessionTestOverride = true;
        g_lssProductSessionTestQueryAnswersV1 = 1;
        memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
        LssSessionStateV1* vanilla = &g_lssProductSessionTestStateV1;
        vanilla->abi_version = LSS_SESSION_STATE_ABI_V1; vanilla->struct_size = sizeof(*vanilla);
        vanilla->phase = LSS_SESSION_FROZEN; vanilla->start_kind = LSS_START_VANILLA_SEARCH;
        vanilla->global_mode = LSS_MODE_VANILLA;
        vanilla->generation = vanilla->freeze_generation = 4u;
        vanilla->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        for (unsigned i = 0u; i < 2u; ++i) {
            vanilla->slots[i].kind = LSS_SLOT_EMPTY;
            vanilla->slots[i].fields = LSS_SLOT_HAS_KIND;
        }
        PutU32(page + kProductNameHandlerSlot, (unsigned)(ULONG_PTR)&ScnOnNameResolve);
        FlushInstructionCache(GetCurrentProcess(), page + kProductNameHandlerSlot, 4u);
        memset(&regs, 0, sizeof(regs));
        g_nameExecLastArg = 0u; g_lastNamePlayer = 0u; g_productNameNativeArg = 0u;
        const int vanillaReplay = scn_name_exec_driver(page + kProductNameStubOff,
            (unsigned)(ULONG_PTR)&ScnOnNameResolve, 0xCAFEBABEu, playerVa, &regs);
        if (vanillaReplay != (int)(unsigned)(ULONG_PTR)kNameProbeAnswer ||
            regs.Answer != (unsigned)(ULONG_PTR)kNameProbeAnswer || g_lastNamePlayer != playerVa ||
            g_productNameNativeArg != 0x33333333u || regs.Esp != regs.EnterEsp ||
            regs.Ebx != playerVa || regs.Esi != 0x22222222u || regs.Edi != 0x33333333u ||
            regs.ResumeWord != 0xCAFEBABEu ||
            ((regs.Flags ^ regs.FlagsBefore) & ~0x2u) != 0u ||
            g_productSessionHeld != savedHeld + 1u) fail = 5;
        g_productSessionRequired = savedRequired;
        g_productSessionTestOverride = savedOverride;
        g_matchRuntime.CapturedForTest() = savedCaptured;
        g_matchRuntime.GenerationForTest() = savedGeneration;
        g_matchRuntime.SnapshotForTest() = savedSnapshot;
        g_lssProductSessionTestStateV1 = savedProvider;
        g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
        g_productSessionHeld = savedHeld; g_lastNamePlayer = savedPlayer;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);
    VirtualFree(page, 0, MEM_RELEASE);
    if (detail) *detail = (unsigned)fail;
    return fail == 0;
}

unsigned __cdecl DescriptorExecGate(unsigned manager) {
    g_descriptorExecManager = manager;
    return g_descriptorExecForce;
}

int DescriptorBuilderExecSelfTest(unsigned* detail) {
    if (!detail) return 0;
    *detail = 0u;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, kStubPageBytes,
        MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!page) { *detail = 1u; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned wrapperVa = pageVa + kDescriptorWrapperOff;
    unsigned char wrapper[kDescriptorWrapperLen];
    int nativeRel = 0;
    EmitDescriptorBuilderWrapper(wrapper, pageVa, wrapperVa,
        (unsigned)(ULONG_PTR)&scn_descriptor_fake_native, &nativeRel);
    memcpy(page + kDescriptorWrapperOff, wrapper, sizeof(wrapper));
    PutU32(page + kDescriptorHandlerSlot, (unsigned)(ULONG_PTR)&DescriptorExecGate);
    FlushInstructionCache(GetCurrentProcess(), page + kDescriptorWrapperOff, sizeof(wrapper));

    unsigned managerWords[0x100];
    memset(managerWords, 0, sizeof(managerWords));
    const unsigned manager = (unsigned)(ULONG_PTR)managerWords;
    const unsigned recordsVector = manager + kDescriptorRecordsFirstOff;
    const unsigned descriptorVector = manager + 0x320u;
    const unsigned args[5] = { recordsVector, 0x20u, 0xAABBCCDDu, 0x11223344u, 0x55667788u };
    bool ok = DescriptorBuilderWrapperMatches(pageVa, wrapperVa,
        (unsigned)(ULONG_PTR)&scn_descriptor_fake_native) &&
        Rel32Fits(wrapperVa + kDescriptorNativeCallOff,
                  (unsigned)(ULONG_PTR)&scn_descriptor_fake_native, 0) && nativeRel != 0;

    for (unsigned mode = 0u; ok && mode < 2u; ++mode) {
        memset(g_descriptorExecArgs, 0, sizeof(g_descriptorExecArgs));
        g_descriptorExecEax = g_descriptorExecEcx = g_descriptorExecManager = 0u;
        g_descriptorExecForce = mode;
        unsigned balanced = 0u;
        const unsigned answer = scn_descriptor_exec_driver(
            page + kDescriptorWrapperOff, descriptorVector, recordsVector,
            args[0], args[1], args[2], args[3], args[4], &balanced);
        const unsigned wantFlags = mode ? kDescriptorForceFlags : args[1];
        ok = answer == 0x13572401u && balanced == 1u &&
             g_descriptorExecManager == manager &&
             g_descriptorExecEax == descriptorVector && g_descriptorExecEcx == recordsVector &&
             g_descriptorExecArgs[0] == args[0] && g_descriptorExecArgs[1] == wantFlags &&
             g_descriptorExecArgs[2] == args[2] && g_descriptorExecArgs[3] == args[3] &&
             g_descriptorExecArgs[4] == args[4];
    }
    unsigned char hook[5];
    int siteRel = 0;
    EmitDescriptorBuilderCallHook(hook, kDescriptorBuildSiteVa, wrapperVa, &siteRel);
    unsigned hookRel = 0u;
    for (unsigned i = 0u; i < 4u; ++i) hookRel |= ((unsigned)hook[i + 1u]) << (8u * i);
    ok = ok && hook[0] == 0xE8u &&
         kDescriptorBuildSiteVa + 5u + hookRel == wrapperVa && siteRel != 0;
    VirtualFree(page, 0, MEM_RELEASE);
    if (!ok) { *detail = 2u; return 0; }
    *detail = 1u;
    return 1;
}

int ExecSelfTest(unsigned* detail) {
    unsigned char* page = (unsigned char*)VirtualAlloc(0, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { *detail = 1u; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    unsigned char stub[kStubLen];
    // The continuation is the host's own `ret`, standing in for 0x0041B39F: in the engine the stub's
    // final jmp lands there, and the only thing this test needs from it is "return EAX to the
    // driver".
    EmitStub(stub, pageVa, (unsigned)(ULONG_PTR)&scn_exec_continue, 0);
    memcpy(page, stub, kStubLen);
    EmitPageHandlerSlot(page, (unsigned)(ULONG_PTR)HandlerAddress());
    FlushInstructionCache(GetCurrentProcess(), page, kStubLen);

    const unsigned writesBefore = g_rows;
    const unsigned refusalsBefore = g_runtimeRefusals;
    g_lastGi = 0u;
    const int rc = scn_exec_driver(page, 0x1234ABCDu);
    VirtualFree(page, 0, MEM_RELEASE);

    if (g_lastGi != 0x1234ABCDu) { *detail = 2u; return 0; }        // the argument arrived
    if (rc != 0x00F0EB7Eu) { *detail = 4u; return 0; }              // EAX = the displaced mov
    if (g_rows != writesBefore) { *detail = 5u; return 0; }       // a fake gi writes nothing
    if (g_runtimeRefusals != refusalsBefore + 1u) { *detail = 6u; return 0; }
    if (lstrcmpA(g_runtimeRefuse, "gi_unreadable") != 0) { *detail = 7u; return 0; }

    // --- the SITE-4 member-count latch stub, also executed on the real CPU -----------------------
    // The getter's tail is a different frame from the sync's: the stub must push the getter's OWN
    // second argument (the out vector) read from the stack, and the five stolen bytes end in `ret 8`,
    // so the stub returns to the getter's caller with both arguments dropped. `scn_mem_exec_driver`
    // builds that frame and returns the ESI canary it planted in the saved-ESI slot, so a wrong push
    // or a wrong pop order is a test failure rather than a live surprise.
    {
        unsigned char* page2 = (unsigned char*)VirtualAlloc(0, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                                           PAGE_EXECUTE_READWRITE);
        if (!page2) { *detail = 8u; return 0; }
        const unsigned page2Va = (unsigned)(ULONG_PTR)page2;
        unsigned char memStub[kMemStubLen];
        EmitMemStub(memStub, page2Va, page2Va + kMemStubOff);
        memcpy(page2 + kMemStubOff, memStub, kMemStubLen);
        PutU32(page2 + kMemHandlerSlot, (unsigned)(ULONG_PTR)MemHandlerAddress());
        FlushInstructionCache(GetCurrentProcess(), page2 + kMemStubOff, kMemStubLen);

        // the out vector the gate passes: {begin, capacity, COUNT} - the count is what the gate
        // compares at 0x0044874D and what the game-state telemetry publishes as `gate_member_count_last`.
        static unsigned outVec[4];
        outVec[0] = 0x12340000u;
        outVec[1] = 16u;
        outVec[2] = 7u;
        outVec[3] = 0u;
        g_memberCountSeen = 0u;
        g_memberCountLast = -1;
        g_memberCountCalls = 0u;
        g_memberCountReads = 0u;
        g_memberCountChanges = 0u;
        g_memberCountUnreadable = 0u;
        const int memCanary = scn_mem_exec_driver(page2 + kMemStubOff, (unsigned)(ULONG_PTR)outVec);
        VirtualFree(page2, 0, MEM_RELEASE);
        if (memCanary != 0x5F5F5F5F) { *detail = 9u; return 0; }     // the replayed `pop esi` slot
        if (g_memberCountReads != 1u || g_memberCountSeen != 1u) { *detail = 10u; return 0; }
        if (g_memberCountLast != 7) { *detail = 11u; return 0; }     // the count arrived, not garbage
        if (g_memberCountUnreadable != 0u) { *detail = 12u; return 0; }
    }

    // Execute the name stub and check its Player argument, handler answer,
    // registers, flags and native frame at the continuation.
    // TWO RUNS, because one run cannot assert both contracts honestly:
    //   A. THE FRAME AND THE REGISTERS, with the stand-in handler (`ScnOutcomeHandler`, no real
    //      handler armed). It touches nothing, so the EBX canary survives only if the stub preserved
    //      EBX - and it answers with a recognisable pointer, so the EAX assertion is exact.
    //   B. THE RESOLVED ANSWER, with the REAL handler armed: the synthetic `GameInfo` is mapped at
    //      the real container address and carries the id the synthetic `Player` has, so the answer is
    //      a pointer into the fixture - and the handler must have observed the Player itself.
    {
        unsigned char* page3 = (unsigned char*)VirtualAlloc(0, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                                           PAGE_EXECUTE_READWRITE);
        if (!page3) { *detail = 18u; return 0; }
        const unsigned page3Va = (unsigned)(ULONG_PTR)page3;
        unsigned char nameStub[kNameStubLen];
        EmitNameStub(nameStub, page3Va, page3Va + kNameStubOff, (unsigned)(ULONG_PTR)&scn_name_exec_continue, 0);
        memcpy(page3 + kNameStubOff, nameStub, kNameStubLen);
        PutU32(page3 + kNameHandlerSlot, (unsigned)(ULONG_PTR)&scn_name_exec_argprobe);
        FlushInstructionCache(GetCurrentProcess(), page3 + kNameStubOff, kNameStubLen);

        unsigned char player[0x100];
        memset(player, 0, sizeof(player));
        *(unsigned*)player = kPlayerVtblVa;
        *(unsigned*)(player + kPlayerIdOff) = 0x3E8u;              // the id the fixture slot carries
        *(const wchar_t**)(player + 0x28u) = kNameProbeAnswer;     // what the probe handler answers
        const unsigned pva = (unsigned)(ULONG_PTR)player;

        // (A) THE ARGUMENT, THE EAX AND THE FRAME - the assembly probe handler: it touches nothing,
        // returns the word at `Player+0x28` and records the handle it received, so both the pushed
        // operand and the resume's EAX are asserted exactly.
        ExecRegs regs;
        memset(&regs, 0, sizeof(regs));
        g_nameExecLastArg = 0u;
        const int eaxA = scn_name_exec_driver(page3 + kNameStubOff,
                                              (unsigned)(ULONG_PTR)&scn_name_exec_argprobe, 0xCAFEBABEu,
                                              pva, &regs);
        // Log the resumed frame and register values for the following assertions.
        Log("SCN name_exec run=A arg=0x%08X answer_ret=0x%08X answer_at_resume=0x%08X want=0x%08X "
            "esp=0x%08X enter_esp=0x%08X ebx=0x%08X esi=0x%08X edi=0x%08X ebp=0x%08X frame_ebp=0x%08X "
            "resume_word=0x%08X flags=0x%08X flags_before=0x%08X",
            g_nameExecLastArg, (unsigned)eaxA, regs.Answer, (unsigned)(ULONG_PTR)kNameProbeAnswer,
            regs.Esp, regs.EnterEsp, regs.Ebx, regs.Esi, regs.Edi, regs.Ebp, regs.FrameEbp,
            regs.ResumeWord, regs.Flags, regs.FlagsBefore);
        // The pushed argument must be the Player itself; the probe records it.
        if (g_nameExecLastArg != pva) {
            char hx2[3 * 24];
            HexOf(page3 + kNameStubOff, kNameStubLen, hx2, sizeof(hx2));
            Log("SCN name_exec FAIL detail=13 the pushed argument is 0x%08X, not the Player 0x%08X "
                "(stub=[%s])", g_nameExecLastArg, pva, hx2);
            *detail = 13u; goto nameExecDone;
        }
        // The resumed EAX must equal the handler answer both at the continuation
        // and when the driver returns.
        if (regs.Answer != (unsigned)(ULONG_PTR)kNameProbeAnswer ||
            eaxA != (int)(unsigned)(ULONG_PTR)kNameProbeAnswer) {
            Log("SCN name_exec FAIL detail=14 the resumed EAX is 0x%08X / 0x%08X, not the handler's "
                "answer 0x%08X", regs.Answer, (unsigned)eaxA,
                (unsigned)(ULONG_PTR)kNameProbeAnswer);
            *detail = 14u; goto nameExecDone;
        }
        // The resumed ESP, EBP and frame marker must match the entry frame.
        if (regs.Esp != regs.EnterEsp || regs.Ebp != regs.FrameEbp ||
            regs.ResumeWord != 0xCAFEBABEu || regs.Player != pva) {
            Log("SCN name_exec FAIL detail=15 stack: esp=0x%08X enter=0x%08X ebp=0x%08X frame_ebp="
                "0x%08X resume_word=0x%08X want=0xCAFEBABE player=0x%08X want_player=0x%08X",
                regs.Esp, regs.EnterEsp, regs.Ebp, regs.FrameEbp, regs.ResumeWord, regs.Player, pva);
            *detail = 15u; goto nameExecDone;
        }
        // 16. THE CALLEE-SAVED REGISTERS the engine's own code keeps using: EBX IS the Player for the
        // rest of the function (`mov ecx,ebx` at 0x007E7497), ESI/EDI/EBP are the frame the caller
        // had. `pushad`/`popad` must give all four back.
        if (regs.Ebx != pva || regs.Esi != 0x22222222u || regs.Edi != 0x33333333u) {
            Log("SCN name_exec FAIL detail=16 ebx=0x%08X (Player 0x%08X) esi=0x%08X want=0x22222222 "
                "edi=0x%08X want=0x33333333", regs.Ebx, pva, regs.Esi, regs.Edi);
            *detail = 16u; goto nameExecDone;
        }
        // 17. THE FLAGS the caller had before the stub: pushfd/popfd must restore them, never leave
        // the handler's. `bit 1` is masked out because `popfd` leaves it set on some CPUs, so a
        // full-word compare would fail for a reason that has nothing to do with the stub.
        if ((regs.Flags & ~0x2u) != (regs.FlagsBefore & ~0x2u)) {
            Log("SCN name_exec FAIL detail=17 flags=0x%08X before=0x%08X", regs.Flags,
                regs.FlagsBefore);
            *detail = 17u; goto nameExecDone;
        }
        // The stub must preserve native frame words above the resume marker.
        if (regs.Canary[0] != 0x11111111u || regs.Canary[1] != 0x22222222u ||
            regs.Canary[2] != 0x33333333u || regs.Canary[3] != 0x44444444u) {
            Log("SCN name_exec FAIL detail=20 frame canaries are 0x%08X 0x%08X 0x%08X 0x%08X, want "
                "0x11111111 0x22222222 0x33333333 0x44444444", regs.Canary[0], regs.Canary[1],
                regs.Canary[2], regs.Canary[3]);
            *detail = 20u; goto nameExecDone;
        }

        // (B) the REAL handler, on the synthetic GameInfo at the engine's own container address.
        {
            PutU32(page3 + kNameHandlerSlot, (unsigned)(ULONG_PTR)&ScnOnNameResolve);
            FlushInstructionCache(GetCurrentProcess(), page3 + kNameHandlerSlot, 4u);
            unsigned char* const blk = MapNameGiFixture(0x2000u);
            if (blk == 0) { *detail = 19u; goto nameExecDone; }
            const unsigned blkSlots = (unsigned)(ULONG_PTR)blk + kGiInContainer + 0x100u;
            if (!SetNameGiForTest(blkSlots, 2u)) { *detail = 19u; goto nameExecDone; }
            SetNameSlotForTest(blkSlots + 0u * kSlotStride, 0x3E8u, kNameResumeTestName);
            SetNameSlotForTest(blkSlots + 1u * kSlotStride, 0u, 0);
            const unsigned savedSrc = g_nameResolveSrc;
            const char* savedSrcName = g_nameResolveSrcName;
            g_nameResolveSrc = 1u;
            g_nameResolveSrcName = "selftest_exec";
            ExecRegs regsB;
            memset(&regsB, 0, sizeof(regsB));
            g_lastNamePlayer = 0u;
            const unsigned answersBefore = g_nameSrcSlot;
            const int eaxB = scn_name_exec_driver(page3 + kNameStubOff,
                                                  (unsigned)(ULONG_PTR)&ScnOnNameResolve, 0xCAFEBABEu,
                                                  pva, &regsB);
            RestoreNameGiSeam();
            g_nameResolveSrc = savedSrc;
            g_nameResolveSrcName = savedSrcName;
            Log("SCN name_exec run=B arg=0x%08X answer_ret=0x%08X answer_at_resume=0x%08X want=0x%08X "
                "resolved=%u esp=0x%08X enter_esp=0x%08X ebx=0x%08X resume_word=0x%08X",
                g_lastNamePlayer, (unsigned)eaxB, regsB.Answer,
                (unsigned)(ULONG_PTR)kNameResumeTestName, g_nameSrcSlot - answersBefore, regsB.Esp,
                regsB.EnterEsp, regsB.Ebx, regsB.ResumeWord);
            if (g_lastNamePlayer != pva) { *detail = 13u; goto nameExecDone; }   // the Player arrived
            // The real handler's answer is the resolved fixture name, and the run RESOLVED it (the
            // per-player path, not the constant): the same two-part assertion as run A, with the
            // real cdecl handler in the frame instead of the register-preserving probe.
            if (eaxB != (int)(unsigned)(ULONG_PTR)kNameResumeTestName ||
                regsB.Answer != (unsigned)(ULONG_PTR)kNameResumeTestName ||
                g_nameSrcSlot != answersBefore + 1u) { *detail = 14u; goto nameExecDone; }
            if (regsB.Esp != regsB.EnterEsp || regsB.Ebp != regsB.FrameEbp ||
                regsB.ResumeWord != 0xCAFEBABEu || regsB.Player != pva) {
                *detail = 15u; goto nameExecDone;
            }
            if (regsB.Ebx != pva || regsB.Esi != 0x22222222u || regsB.Edi != 0x33333333u) {
                *detail = 16u; goto nameExecDone;
            }
            if (regsB.Canary[0] != 0x11111111u || regsB.Canary[1] != 0x22222222u ||
                regsB.Canary[2] != 0x33333333u || regsB.Canary[3] != 0x44444444u) {
                *detail = 20u; goto nameExecDone;
            }
        }
        // Every assertion above held: the stub delivered the handler's answer to the resume, carried
        // the Player as its argument, and gave the engine's frame and registers back unchanged.
        *detail = 3u;
    nameExecDone:
        VirtualFree(page3, 0, MEM_RELEASE);
        RestoreNameGiSeam();
        if (*detail != 3u) return 0;
    }
    // --- THE SPAWN-IDENTITY SEAM'S STUB, executed on the real CPU (section 8e) --------------------
    // THE THIRD EXECUTED STUB, and the only one whose answer goes back into ENGINE code: its final
    // `jmp` lands on `0x008D1CBC`, the engine's own `add eax,edi`, so the EAX it leaves IS the draw's
    // offset. Three things are asserted as VALUES, none of which a byte check can see:
    //   * the ARGUMENT ORDER - three pushes, and a swapped pair would steer the wrong hero;
    //   * the REPLAY - the handler's third argument is the value the ENGINE'S OWN `cvttss2si`
    //     produced from the two floats the driver planted (5.5f -> 5), so a stub that stopped
    //     replaying the stolen pair cannot produce it;
    //   * the STACK AND REGISTER CONTRACT - ESP exactly back, EDI (MIN) and ESI (RANGE) intact for
    //     the engine's own `add` and pops, the frame words above the entry ESP untouched.
    {
        unsigned char* page4 = (unsigned char*)VirtualAlloc(0, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                                           PAGE_EXECUTE_READWRITE);
        if (!page4) { *detail = 21u; return 0; }
        const unsigned page4Va = (unsigned)(ULONG_PTR)page4;
        unsigned char grStub[kGetRandStubLen];
        EmitGetRandStub(grStub, page4Va, page4Va + kGetRandStubOff,
                        (unsigned)(ULONG_PTR)&scn_getrand_exec_continue, 0);
        memcpy(page4 + kGetRandStubOff, grStub, kGetRandStubLen);
        PutU32(page4 + kGetRandHandlerSlot, (unsigned)(ULONG_PTR)&scn_getrand_exec_probe);
        FlushInstructionCache(GetCurrentProcess(), page4 + kGetRandStubOff, kGetRandStubLen);

        ExecRegs g;
        memset(&g, 0, sizeof(g));
        g_grExecArgs[0] = g_grExecArgs[1] = g_grExecArgs[2] = 0u;
        const int ansA = scn_getrand_exec_driver(page4 + kGetRandStubOff, 1u, 7u, &g);
        Log("SCN getrand_exec run=A arg1=%u arg2=%u arg3=%u answer_ret=0x%08X answer_at_resume=0x%08X "
            "want=0x%08X esp=0x%08X enter_esp=0x%08X ebx=0x%08X esi=%u edi=%u resume_word=0x%08X "
            "flags=0x%08X flags_before=0x%08X",
            g_grExecArgs[0], g_grExecArgs[1], g_grExecArgs[2], (unsigned)ansA, g.Answer, 0x010705u,
            g.Esp, g.EnterEsp, g.Ebx, g.Esi, g.Edi, g.ResumeWord, g.Flags, g.FlagsBefore);
        // 21. THE THREE ARGUMENTS, IN ORDER: arg1 = MIN (EDI), arg2 = RANGE (ESI), arg3 = the
        //     ENGINE'S OWN offset from the replayed `cvttss2si` on the planted 5.5f.
        if (g_grExecArgs[0] != 1u || g_grExecArgs[1] != 7u || g_grExecArgs[2] != 5u) {
            Log("SCN getrand_exec FAIL detail=21 arg1=%u (want MIN 1) arg2=%u (want RANGE 7) arg3=%u "
                "(want the replayed offset 5)", g_grExecArgs[0], g_grExecArgs[1], g_grExecArgs[2]);
            *detail = 21u; goto grExecDone;
        }
        // 22. THE ANSWER REACHED THE CONTINUATION: the probe's positional encoding of all three
        //     arguments, returned in EAX by the driver's own `ret` - i.e. the value `add eax,edi`
        //     would consume.
        if ((unsigned)ansA != 0x010705u || g.Answer != 0x010705u) {
            Log("SCN getrand_exec FAIL detail=22 answer_ret=0x%08X answer_at_resume=0x%08X want="
                "0x010705 (min 1 << 16 | range 7 << 8 | offset 5)", (unsigned)ansA, g.Answer);
            *detail = 22u; goto grExecDone;
        }
        // 23. THE STACK CONTRACT AND THE ENGINE'S FRAME WORDS.
        if (g.Esp != g.EnterEsp || g.ResumeWord != 0xCAFEBABEu ||
            g.Canary[0] != 0xA1A1A1A1u || g.Canary[1] != 0xA2A2A2A2u ||
            g.Canary[2] != 0xA3A3A3A3u || g.Canary[3] != 0xA4A4A4A4u) {
            Log("SCN getrand_exec FAIL detail=23 esp=0x%08X enter=0x%08X resume_word=0x%08X "
                "canaries=%08X/%08X/%08X/%08X", g.Esp, g.EnterEsp, g.ResumeWord, g.Canary[0],
                g.Canary[1], g.Canary[2], g.Canary[3]);
            *detail = 23u; goto grExecDone;
        }
        // 24. THE REGISTERS THE ENGINE'S OWN EPILOGUE KEEPS USING: EBX whatever the caller had, ESI
        //     = RANGE and EDI = MIN for the `add`/`pop` pair that runs after the stub's jump.
        if (g.Ebx != 0x11112222u || g.Esi != 7u || g.Edi != 1u) {
            Log("SCN getrand_exec FAIL detail=24 ebx=0x%08X (want 0x11112222) esi=%u (want RANGE 7) "
                "edi=%u (want MIN 1)", g.Ebx, g.Esi, g.Edi);
            *detail = 24u; goto grExecDone;
        }
        // 25. THE FLAGS the caller had (bit 1 masked, as everywhere in this host).
        if ((g.Flags & ~0x2u) != (g.FlagsBefore & ~0x2u)) {
            Log("SCN getrand_exec FAIL detail=25 flags=0x%08X before=0x%08X", g.Flags, g.FlagsBefore);
            *detail = 25u; goto grExecDone;
        }
        // (B) THE REAL HANDLER, ARMED - the whole feature on the real CPU. The fixture carries the
        //     committed index 6 (Tau) in the row the LOADING screen drew, 6 is ORDINAL 7, and MIN is
        //     1 - so the answer must be 6, and the engine's own `add eax,edi` then yields 7.
        {
            PutU32(page4 + kGetRandHandlerSlot, (unsigned)(ULONG_PTR)GetRandHandlerAddress());
            FlushInstructionCache(GetCurrentProcess(), page4 + kGetRandHandlerSlot, 4u);
            unsigned char* const blk = MapNameGiFixture(0x2000u);
            if (blk == 0) { *detail = 26u; goto grExecDone; }
            const unsigned blkSlots = (unsigned)(ULONG_PTR)blk + kGiInContainer + 0x100u;
            if (!SetNameGiForTest(blkSlots, 3u)) { *detail = 26u; goto grExecDone; }
            SetNameSlotForTest(blkSlots + 1u * kSlotStride, 0x3E9u, L"AI Companion 1");
            SetNameSlotForTest(blkSlots + 2u * kSlotStride, 0x3EAu, L"AI Companion 2");
            *(unsigned*)(ULONG_PTR)(blkSlots + 1u * kSlotStride + kSlotHeroId) = 6u;
            *(unsigned*)(ULONG_PTR)(blkSlots + 2u * kSlotStride + kSlotHeroId) = 1u;
            SetAiHeroForTestRow(0u, 6u, true, true);
            SetAiHeroForTestRow(1u, 1u, true, true);
            SetGetRandForTest(8u, 6u, 1u);
            SetGetRandRowForTest(0u, false);
            ExecRegs h;
            memset(&h, 0, sizeof(h));
            const int ansB = scn_getrand_exec_driver(page4 + kGetRandStubOff, 1u, 7u, &h);
            Log("SCN getrand_exec run=B index=6 ordinal=7 answer_ret=%d answer_at_resume=0x%08X "
                "want=6 steered=%u esp=0x%08X enter_esp=0x%08X", ansB, h.Answer,
                GetRandSteeredCount(), h.Esp, h.EnterEsp);
            RestoreNameGiSeam();
            if (ansB != 6 || h.Answer != 6u || GetRandSteeredCount() != 1u ||
                h.Esp != h.EnterEsp || h.ResumeWord != 0xCAFEBABEu) {
                *detail = 27u; goto grExecDone;
            }
            // (C) ...and DISARMED the same frame yields the engine's own offset (5) untouched.
            SetGetRandDisarmedForTest();
            ExecRegs k2;
            memset(&k2, 0, sizeof(k2));
            const int ansC = scn_getrand_exec_driver(page4 + kGetRandStubOff, 1u, 7u, &k2);
            Log("SCN getrand_exec run=C disarmed answer_ret=%d answer_at_resume=0x%08X want=5", ansC,
                k2.Answer);
            RestoreNameGiSeam();
            if (ansC != 5 || k2.Answer != 5u) { *detail = 28u; goto grExecDone; }
        }
        // Product mode installs this callback before the user freezes a selection. When the
        // provider says VANILLA, or reports a malformed fresh generation, the real emitted stub
        // must return the engine's replayed offset unchanged with its frame and flags restored.
        {
            const unsigned savedRequired = g_productSessionRequired;
            const bool savedOverride = g_productSessionTestOverride;
            const bool savedCaptured = g_matchRuntime.CapturedForTest();
            const unsigned savedGeneration = g_matchRuntime.GenerationForTest();
            const LssSessionStateV1 savedSnapshot = g_matchRuntime.SnapshotForTest();
            const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
            const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
            const unsigned savedHeld = g_productSessionHeld;
            const bool savedArmed = g_grArmed, savedInstalled = g_grInstalled;
            const unsigned savedCalls = g_grCalls, savedDraws = g_grHeroDraws;
            const unsigned savedDrawsTotal = g_grHeroDrawsTotal, savedSteered = g_grSteered;
            const unsigned savedMatchSteered = g_productMatchSteered;
            LssSessionStateV1 cached;
            memset(&cached, 0, sizeof(cached));
            cached.abi_version = LSS_SESSION_STATE_ABI_V1;
            cached.struct_size = sizeof(cached);
            cached.phase = LSS_SESSION_FROZEN; cached.start_kind = LSS_START_LOCAL;
            cached.global_mode = LSS_MODE_AI; cached.generation = cached.freeze_generation = 30u;
            cached.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
            cached.slots[0].kind = LSS_SLOT_AI_RANDOM;
            cached.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
            cached.slots[0].level = 10u;
            cached.slots[1].kind = LSS_SLOT_EMPTY; cached.slots[1].fields = LSS_SLOT_HAS_KIND;
            g_matchRuntime.SnapshotForTest() = cached;
            g_matchRuntime.GenerationForTest() = 30u; g_matchRuntime.CapturedForTest() = true;
            g_productSessionRequired = 1u; g_productSessionTestOverride = true;
            g_lssProductSessionTestQueryAnswersV1 = 1;
            g_grArmed = true; g_grInstalled = true;
            PutU32(page4 + kGetRandHandlerSlot, (unsigned)(ULONG_PTR)GetRandHandlerAddress());
            FlushInstructionCache(GetCurrentProcess(), page4 + kGetRandHandlerSlot, 4u);
            for (unsigned test = 0u; test < 2u && *detail == 0u; ++test) {
                LssSessionStateV1* product = &g_lssProductSessionTestStateV1;
                memset(product, 0, sizeof(*product));
                product->abi_version = LSS_SESSION_STATE_ABI_V1;
                product->struct_size = sizeof(*product);
                product->phase = LSS_SESSION_FROZEN;
                product->start_kind = test == 0u ? LSS_START_VANILLA_SEARCH : LSS_START_LOCAL;
                product->global_mode = test == 0u ? LSS_MODE_VANILLA : LSS_MODE_AI;
                product->generation = 31u;
                product->freeze_generation = test == 0u ? 31u : 30u;
                product->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
                product->slots[0].kind = test == 0u ? LSS_SLOT_EMPTY : LSS_SLOT_AI_RANDOM;
                product->slots[0].fields = test == 0u ? LSS_SLOT_HAS_KIND :
                    (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL);
                product->slots[0].level = test == 0u ? 0u : 10u;
                product->slots[1].kind = LSS_SLOT_EMPTY;
                product->slots[1].fields = LSS_SLOT_HAS_KIND;
                ExecRegs denied;
                memset(&denied, 0, sizeof(denied));
                const unsigned heldBefore = g_productSessionHeld;
                const int answer = scn_getrand_exec_driver(page4 + kGetRandStubOff, 1u, 7u, &denied);
                if (answer != 5 || denied.Answer != 5u || denied.Edi != 1u || denied.Esi != 7u ||
                    denied.Ebx != 0x11112222u || denied.Esp != denied.EnterEsp ||
                    denied.ResumeWord != 0xCAFEBABEu ||
                    ((denied.Flags ^ denied.FlagsBefore) & ~0x2u) != 0u ||
                    g_productSessionHeld != heldBefore + 1u || g_grCalls != savedCalls ||
                    g_grHeroDraws != savedDraws || g_grHeroDrawsTotal != savedDrawsTotal ||
                    g_grSteered != savedSteered || g_productMatchSteered != savedMatchSteered) {
                    *detail = 40u + test;
                }
            }
            g_productSessionRequired = savedRequired;
            g_productSessionTestOverride = savedOverride;
            g_matchRuntime.CapturedForTest() = savedCaptured;
            g_matchRuntime.GenerationForTest() = savedGeneration;
            g_matchRuntime.SnapshotForTest() = savedSnapshot;
            g_lssProductSessionTestStateV1 = savedProvider;
            g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
            g_productSessionHeld = savedHeld;
            g_grArmed = savedArmed; g_grInstalled = savedInstalled;
            g_grCalls = savedCalls; g_grHeroDraws = savedDraws;
            g_grHeroDrawsTotal = savedDrawsTotal; g_grSteered = savedSteered;
            g_productMatchSteered = savedMatchSteered;
            PutU32(page4 + kGetRandHandlerSlot, (unsigned)(ULONG_PTR)&scn_getrand_exec_probe);
        }
        if (*detail >= 40u) goto grExecDone;
        *detail = 3u;
    grExecDone:
        VirtualFree(page4, 0, MEM_RELEASE);
        RestoreNameGiSeam();
        if (*detail != 3u) return 0;
    }
    {
        const unsigned savedNativeArg = g_productNameNativeArg;
        unsigned productNameDetail = 0u;
        if (!ProductNameStubExecSelfTest(&productNameDetail)) {
            g_productNameNativeArg = savedNativeArg;
            *detail = 29u + productNameDetail;
            return 0;
        }
        g_productNameNativeArg = savedNativeArg;
    }
    *detail = 3u;
    return 1;
}

unsigned Constants(char* out, unsigned cap) {
    struct W { const char* name; unsigned va; const unsigned char* bytes; unsigned len; };
    const W ws[] = {
        { "site",          kSiteVa,        kSiteBytes,        5u  },
        { "prolog",        kContVa,        kPrologBytes,      5u  },
        { "count_read",    kCountReadVa,   kCountReadBytes,   6u  },
        { "name_read",     kNameReadVa,    kNameReadBytes,    4u  },
        { "race_read",     kRaceReadVa,    kRaceReadBytes,    3u  },
        { "accessor",      kAccessorVa,    kAccessorBytes,    10u },
        { "wide_assign",   kWideAssignVa,  kWideAssignBytes,  6u  },
        { "narrow_assign", kNarrowAssignVa,kNarrowAssignBytes,6u  },
        { "local_human",   kLocalHumanVa,  kLocalHumanBytes,  24u },
        { "ai_literal",    kAiLiteralVa,   kAiLiteralBytes,   6u  },
        { "unknown_race",  kUnknownRaceVa, kUnknownRaceBytes, 13u },
        { "descriptor_build_site", kDescriptorBuildSiteVa, kDescriptorBuildSiteBytes, 5u },
        { "descriptor_count_route", kDescriptorCountRouteVa, kDescriptorCountRouteBytes, 3u },
        { "descriptor_count_bound", kDescriptorCountBoundVa, kDescriptorCountBoundBytes, 3u },
        { "descriptor_fixed_route", kDescriptorFixedRouteVa, kDescriptorFixedRouteBytes, 3u },
        { "descriptor_fixed_bound", kDescriptorFixedBoundVa, kDescriptorFixedBoundBytes, 3u },
        { "descriptor_builder_return", kDescriptorBuilderReturnVa, kDescriptorBuilderReturnBytes, 3u },
        { "name_fetch",    kNameFetchVa,        kNameFetchBytes,       kNameFetchLen },
        { "name_empty",    kNameEmptyVa,        kNameEmptyBytes,       2u },
        { "name_resume",   kNameResumeVa,       kNameResumeBytes,      2u },
        { "name_setter",   kPlayerNameSetterVa, kPlayerNameSetterBytes,6u },
        { "rec_site",      kRecSiteVa,          kRecSiteBytes,         kRecSiteLen },
        { "rec_cont",      kRecContVa,          kRecContBytes,         2u },
        { "mem_getter",    kMemGetterVa,        kMemGetterBytes,       kMemGetterLen },
        { "mem_site",      kMemSiteVa,          kMemSiteBytes,         kMemSiteLen },
        { "type_select",   kTypeSelectVa,       kTypeSelectBytes,      8u },
        { "count_code",    kCountCodeVa,        kCountCodeBytes,       11u },
        { "hero_writer",   kHeroWriterVa,       kHeroWriterBytes,      6u },
        { "hero_writer_call", kHeroWriterCallVa, kHeroWriterCallBytes, 5u },
        { "hero_row_build", kHeroRowBuildVa,    kHeroRowBuildBytes,    8u },
        { "hero_range",    kHeroRangeVa,        kHeroRangeBytes,       2u },
        { "hero_neutral",  kHeroNeutralVa,      kHeroNeutralBytes,     5u },
        { "hero_group",    kHeroGroupVa,        kHeroGroupBytes,       6u },
        { "hero_group_ret", kHeroGroupRetVa,    kHeroGroupRetBytes,    1u },
        { "hero_builder_human", kHeroBuilderHumanVa, kHeroBuilderHumanBytes, 5u },
        { "hero_builder_other", kHeroBuilderOtherVa, kHeroBuilderOtherBytes, 5u },
        { "hero_pristine", kHeroPristineVa,     kHeroPristineBytes,    6u },
        { "load_art_prefix", kLoadArtPrefixVa,  kLoadArtPrefixBytes,   18u },
        { "random_key",    kRandomKeyVa,        kRandomKeyBytes,       16u },
        { "seed_store",    0x00447496u,         kSeedStoreBytes,       6u },
        { "slot_scan",     kSlotScanVa,         kSlotScanBytes,        20u },
        { "slot_scan_cmp", kSlotScanCmpVa,      kSlotScanCmpBytes,     6u },
        { "slot_accessor", kSlotAccessorVa,     kSlotAccessorBytes,    6u },
        { "player_getid",  kPlayerGetIdCallVa,  kPlayerGetIdCallBytes, 15u },
        // the SPAWN-IDENTITY seam's three evidence windows (section 8e): the two instructions the
        // seam displaces, the engine's own epilogue it hands control to, and the entry whose
        // register discipline the `min`/`range` roles rest on.
        { "getrand_site",  kGetRandSiteVa,      kGetRandSiteBytes,     kGetRandSiteLen },
        { "getrand_cont",  kGetRandContVa,      kGetRandContBytes,     7u },
        { "getrand_entry", kGetRandEntryVa,     kGetRandEntryBytes,    10u },
        { "getrand_zerorange", kGetRandZeroRangeVa, kGetRandZeroRangeBytes, 7u },
    };
    unsigned n = 0;
    out[0] = '\0';
    for (unsigned i = 0; i < sizeof(ws) / sizeof(ws[0]); ++i) {
        char hex[3 * 32];
        HexOf(ws[i].bytes, ws[i].len, hex, sizeof(hex));
        char line[256];
        wsprintfA(line, "%s : va=0x%08X bytes=%s\r\n", ws[i].name, ws[i].va, hex);
        for (const char* p = line; *p && n + 1u < cap; ++p) out[n++] = *p;
        out[n] = '\0';
        if (n + 1u >= cap) break;
    }
    // The AI hero-id commit's own three constants the build cross-checks numerically (they are
    // offsets, not byte windows): the slot field, the group stride and the art token's offset.
    char tail[384];
    wsprintfA(tail, "hero_slot : off=0x%X\r\nhero_stride : stride=0x%X\r\nhero_art : off=0x%X\r\n"
                    "name_slot : off=0x%X\r\nname_id : off=0x%X\r\nname_gi_global : va=0x%08X\r\n"
                    "name_gi_off : off=0x%X\r\nname_default : per_player=%u\r\n"
                    "hero_ordinal_min : min=%u\r\nhero_table_count : count=%u\r\n"
                    "hero_ordinal_range : range=%u\r\n"
                    "hero_ordinal : table=%u,%u,%u,%u,%u,%u,%u,%u\r\n",
              kSlotHeroId, kHeroStride, kHeroArtOff, kSlotWideName, kPlayerIdOff, kGiGlobalVa,
              kGiInContainer, kNamesConfigDefault, kHeroOrdinalMin, kHeroTableCount,
              kHeroOrdinalRange,
              kHeroOrdinalOfRosterIndex[0], kHeroOrdinalOfRosterIndex[1], kHeroOrdinalOfRosterIndex[2],
              kHeroOrdinalOfRosterIndex[3], kHeroOrdinalOfRosterIndex[4], kHeroOrdinalOfRosterIndex[5],
              kHeroOrdinalOfRosterIndex[6], kHeroOrdinalOfRosterIndex[7]);
    for (const char* p = tail; *p && n + 1u < cap; ++p) out[n++] = *p;
    out[n] = '\0';
    return n;
}

// The designed (a0) patch, printed for the build-time cross-check exactly like the stub block.
unsigned NamePatchBlock(char* out, unsigned cap) {
    unsigned char patch[kNameFetchLen];
    EmitNamePatch(patch, NameStringVa());
    char hex[3 * 12];
    HexOf(patch, kNameFetchLen, hex, sizeof(hex));
    unsigned n = 0;
    char line[256];
    wsprintfA(line, "name_patch : len=%u bytes=%s name_va=0x%08X\r\n", kNameFetchLen, hex,
              NameStringVa());
    for (const char* p = line; *p && n + 1u < cap; ++p) out[n++] = *p;
    out[n] = '\0';
    return n;
}

unsigned StubBlock(char* out, unsigned cap) {
    unsigned char stub[kStubLen];
    EmitStub(stub, 0x10000000u, kContVa, 0);
    char hex[3 * 40];
    HexOf(stub, kStubLen, hex, sizeof(hex));
    unsigned n = 0;
    char line[256];
    wsprintfA(line, "stub : len=%u bytes=%s handler_slot_off=0x%X\r\n", kStubLen, hex,
              kStubHandlerSlot);
    for (const char* p = line; *p && n + 1u < cap; ++p) out[n++] = *p;
    out[n] = '\0';
    // the site-4 latch stub: a TAIL hook, so its five displaced bytes end in `ret 8` and it needs no
    // continuation jump; the argument it pushes is the getter's own second argument, from the stack.
    unsigned char mem[kMemStubLen];
    EmitMemStub(mem, 0x10000000u, 0x10000000u + kMemStubOff);
    char memHex[3 * 32];
    HexOf(mem, kMemStubLen, memHex, sizeof(memHex));
    char line2[320];
    wsprintfA(line2, "mem_stub : len=%u bytes=%s handler_slot_off=0x%X push_disp=0x%X "
                    "stolen=%u\r\n", kMemStubLen, memHex, kMemHandlerSlot, kMemStubPushDisp,
              kMemSiteLen);
    if (n + 1u < cap) {
        for (const char* p = line2; *p && n + 1u < cap; ++p) out[n++] = *p;
        out[n] = '\0';
    }
    // Emit the name stub's handler-slot arithmetic and instruction offsets for
    // the build-time byte cross-check.
    unsigned char name[kNameStubLen];
    EmitNameStub(name, 0x10000000u, 0x10000000u + kNameStubOff, kNameResumeVa, 0);
    char nameHex[3 * 32];
    HexOf(name, kNameStubLen, nameHex, sizeof(nameHex));
    char line3[384];
    wsprintfA(line3, "name_stub : len=%u bytes=%s handler_slot_off=0x%X slot_va=0x%08X "
                     "stub_off=0x%X push_off=0x%X push_op=0x%02X push_len=%u call_off=0x%X "
                     "add_off=0x%X store_off=0x%X store_len=%u store_disp=0x%X popfd_off=0x%X "
                     "popad_off=0x%X jmp_off=0x%X page_base=1 resume=0x%08X\r\n",
              kNameStubLen, nameHex, kNameHandlerSlot, 0x10000000u + kNameHandlerSlot, kNameStubOff,
              kNameStubPushOff, (unsigned)name[kNameStubPushOff], kNameStubPushLen, kNameStubCallOff,
              kNameStubAddOff, kNameStubStoreOff, kNameStubStoreLen, kNameStubStoreDisp,
              kNameStubPopfdOff, kNameStubPopadOff, kNameStubJmpOff, kNameResumeVa);
    if (n + 1u < cap) {
        for (const char* p = line3; *p && n + 1u < cap; ++p) out[n++] = *p;
        out[n] = '\0';
    }
    // The spawn stub replays the native instructions, passes three cdecl arguments,
    // calls its page-based handler, restores the answer in EAX and jumps to 0x008D1CBC.
    unsigned char gr[kGetRandStubLen];
    EmitGetRandStub(gr, 0x10000000u, 0x10000000u + kGetRandStubOff, kGetRandContVa, 0);
    char grHex[3 * 48];
    HexOf(gr, kGetRandStubLen, grHex, sizeof(grHex));
    char line4[384];
    wsprintfA(line4, "getrand_stub : len=%u bytes=%s handler_slot_off=0x%X slot_va=0x%08X "
                     "stub_off=0x%X rep_off=0x%X rep_len=%u push_off=0x%X push2_off=0x%X "
                     "push3_off=0x%X call_off=0x%X add_off=0x%X store_off=0x%X store_disp=0x%X "
                     "popfd_off=0x%X popad_off=0x%X jmp_off=0x%X cont=0x%08X\r\n",
              kGetRandStubLen, grHex, kGetRandHandlerSlot, 0x10000000u + kGetRandHandlerSlot,
              kGetRandStubOff, kGetRandStubRepOff, kGetRandSiteLen, kGetRandStubPushOff,
              kGetRandStubPush2Off, kGetRandStubPush3Off, kGetRandStubCallOff, kGetRandStubAddOff,
              kGetRandStubStoreOff, 4u + 7u * 4u, kGetRandStubPopfdOff, kGetRandStubPopadOff,
              kGetRandStubJmpOff, kGetRandContVa);
    if (n + 1u < cap) {
        for (const char* p = line4; *p && n + 1u < cap; ++p) out[n++] = *p;
        out[n] = '\0';
    }
    unsigned char descriptor[kDescriptorWrapperLen];
    int nativeRel = 0;
    int siteRel = 0;
    EmitDescriptorBuilderWrapper(descriptor, 0x10000000u,
        0x10000000u + kDescriptorWrapperOff, kDescriptorBuilderVa, &nativeRel);
    unsigned char descriptorHook[5];
    EmitDescriptorBuilderCallHook(descriptorHook, kDescriptorBuildSiteVa,
        0x10000000u + kDescriptorWrapperOff, &siteRel);
    char descriptorHex[3 * 72];
    HexOf(descriptor, kDescriptorWrapperLen, descriptorHex, sizeof(descriptorHex));
    char descriptorHookHex[3 * 8];
    HexOf(descriptorHook, sizeof(descriptorHook), descriptorHookHex, sizeof(descriptorHookHex));
    char line5[512];
    wsprintfA(line5, "descriptor_wrapper : len=%u bytes=%s wrapper_off=0x%X "
                     "handler_slot_off=0x%X handler_slot_va=0x%08X handler_call_off=0x%X "
                     "native_call_off=0x%X native_va=0x%08X native_rel=0x%X "
                     "site_va=0x%08X site_hook=[%s] site_rel=0x%X ret_cleanup=0x14 "
                     "manager_arg_only=1\r\n",
              kDescriptorWrapperLen, descriptorHex, kDescriptorWrapperOff,
              kDescriptorHandlerSlot, 0x10000000u + kDescriptorHandlerSlot,
              kDescriptorHandlerCallOff, kDescriptorNativeCallOff, kDescriptorBuilderVa,
              (unsigned)nativeRel, kDescriptorBuildSiteVa, descriptorHookHex, (unsigned)siteRel);
    if (n + 1u < cap) {
        for (const char* p = line5; *p && n + 1u < cap; ++p) out[n++] = *p;
        out[n] = '\0';
    }
    return n;
}

unsigned PageReach(char* out, unsigned cap) {
    char detail[256];
    detail[0] = '\0';
    unsigned char* p = AllocStubPage(detail, sizeof(detail));
    unsigned n = 0;
    char line[512];
    if (p) {
        wsprintfA(line, "page : va=0x%08X ok=1 regions=%u free=%u candidates=%u rejects=%u\r\n",
                  g_pageVa, g_pageRegions, g_pageFree, g_pageCandidates, g_pageRejects);
        FreeStubPage();
    } else {
        wsprintfA(line, "page : ok=0 regions=%u free=%u candidates=%u rejects=%u detail=%s\r\n",
                  g_pageRegions, g_pageFree, g_pageCandidates, g_pageRejects, detail);
    }
    for (const char* q = line; *q && n + 1u < cap; ++q) out[n++] = *q;
    out[n] = '\0';
    return n;
}

} // namespace scn

// ===========================================================================
// 11. exports and DllMain
// ===========================================================================
extern "C" __declspec(dllexport) int ScnSelfTest(char* detail, unsigned cap) {
    return scn::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int ScnGuardSelfTest(unsigned* detail) {
    return scn::GuardSelfTest(detail);
}
extern "C" __declspec(dllexport) int ScnExecSelfTest(unsigned* detail) {
    return scn::ExecSelfTest(detail);
}
extern "C" __declspec(dllexport) int ScnDescriptorBuilderSelfTest(unsigned* detail) {
    return scn::DescriptorBuilderExecSelfTest(detail);
}
extern "C" __declspec(dllexport) unsigned ScnProductSessionGateSelfTest() {
    return scn::ProductSessionGateSelfTest();
}
extern "C" __declspec(dllexport) int ScnLoadImage(const char* path) { return scn::LoadImageFile(path); }
extern "C" __declspec(dllexport) unsigned ScnConstants(char* out, unsigned cap) {
    return scn::Constants(out, cap);
}
extern "C" __declspec(dllexport) unsigned ScnStubBlock(char* out, unsigned cap) {
    return scn::StubBlock(out, cap);
}
extern "C" __declspec(dllexport) unsigned ScnNamePatchBlock(char* out, unsigned cap) {
    return scn::NamePatchBlock(out, cap);
}
extern "C" __declspec(dllexport) unsigned ScnPageReach(char* out, unsigned cap) {
    return scn::PageReach(out, cap);
}
extern "C" __declspec(dllexport) int ScnInstall() { return scn::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void ScnUninstall() { scn::Uninstall(); }
extern "C" __declspec(dllexport) int ScnInstalled() { return scn::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned ScnRows() { return scn::g_rows; }
extern "C" __declspec(dllexport) unsigned ScnHooks() { return scn::g_hooks; }
extern "C" __declspec(dllexport) unsigned ScnStubs() { return scn::g_stubs; }
extern "C" __declspec(dllexport) unsigned ScnNamePatches() { return scn::g_namePatches; }
extern "C" __declspec(dllexport) unsigned ScnRecWrites() { return scn::g_recWrites; }
extern "C" __declspec(dllexport) unsigned ScnNameFetchVa() { return scn::kNameFetchVa; }
extern "C" __declspec(dllexport) unsigned ScnRefusals() { return scn::g_refused; }
extern "C" __declspec(dllexport) unsigned ScnRuntimeRefusals() { return scn::g_runtimeRefusals; }
extern "C" __declspec(dllexport) unsigned ScnInertSkips() { return scn::g_inertSkips; }
extern "C" __declspec(dllexport) unsigned ScnReverts() { return scn::g_reverts; }
extern "C" __declspec(dllexport) unsigned ScnSiteVa() { return scn::kSiteVa; }
extern "C" __declspec(dllexport) unsigned ScnContVa() { return scn::kContVa; }
extern "C" __declspec(dllexport) unsigned ScnRefuseReason(char* out, unsigned cap) {
    unsigned n = 0;
    out[0] = '\0';
    for (const char* p = scn::g_refuseReason; p && *p && n + 1u < cap; ++p) out[n++] = *p;
    out[n] = '\0';
    return n;
}
extern "C" __declspec(dllexport) unsigned ScnRuntimeRefuseReason(char* out, unsigned cap) {
    unsigned n = 0;
    out[0] = '\0';
    for (const char* p = scn::g_runtimeRefuse; p && *p && n + 1u < cap; ++p) out[n++] = *p;
    out[n] = '\0';
    return n;
}
extern "C" __declspec(dllexport) unsigned ScnLogPath(char* out, unsigned cap) {
    scn::LogInit();
    unsigned n = 0;
    out[0] = '\0';
    for (const char* p = scn::g_logPath; *p && n + 1u < cap; ++p) out[n++] = *p;
    out[n] = '\0';
    return n;
}
extern "C" __declspec(dllexport) void ScnResetSessionForTest() { scn::ResetSession(); }
extern "C" __declspec(dllexport) void ScnSetWriteTargets(unsigned narrow, unsigned wide) {
    if (narrow) scn::g_narrowTarget = narrow;
    if (wide) scn::g_wideTarget = wide;
}
// The AI hero-id commit's seams (section 8c): the host is not the engine and does not own the
// operator's file, so a case sets the parsed choice, the live roster's count and the match seed.
extern "C" __declspec(dllexport) void ScnSetAiHeroForTest(unsigned row1, unsigned row2,
                                                          unsigned row1Seen, unsigned row2Seen,
                                                          unsigned row1Parsed, unsigned row2Parsed) {
    scn::SetAiHeroForTest(row1, row2, row1Seen != 0u, row2Seen != 0u, row1Parsed != 0u,
                          row2Parsed != 0u);
}
extern "C" __declspec(dllexport) void ScnSetAiRosterForTest(unsigned count, unsigned on) {
    scn::SetAiRosterForTest(count, on != 0u);
}
extern "C" __declspec(dllexport) void ScnSetAiSeedForTest(unsigned seed, unsigned on) {
    scn::SetAiSeedForTest(seed, on != 0u);
}
extern "C" __declspec(dllexport) unsigned ScnAiHeroWrittenId(unsigned row) {
    return scn::AiHeroWrittenId(row);
}
extern "C" __declspec(dllexport) unsigned ScnAiHeroWriteCount() { return scn::AiHeroWriteCount(); }
extern "C" __declspec(dllexport) unsigned ScnAiHeroRefusalCount() {
    return scn::AiHeroRefusalCount();
}
extern "C" __declspec(dllexport) unsigned ScnAiHeroAutoDrawCount() {
    return scn::AiHeroAutoDrawCount();
}

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartMatchParticipantIdentity(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "match_participant_identity_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartMatchParticipantIdentity, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "match_participant_identity_module_mismatch"};
    if (scn::Install()) return {ComponentState::Ready, "match_participant_identity_ready"};
    return {ComponentState::Failed, scn::g_refuseReason && scn::g_refuseReason[0]
        ? scn::g_refuseReason : "match_participant_identity_install_refused"};
}
ComponentStatus StopMatchParticipantIdentity() {
    if (scn::g_installed || scn::g_page || scn::g_runtimeSiteAttempted)
        return {ComponentState::Failed, "match_participant_identity_quiescence_unproven"};
    return {ComponentState::Stopped, "match_participant_identity_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        scn::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        scn::Uninstall();
    }
    return TRUE;
}
#endif
