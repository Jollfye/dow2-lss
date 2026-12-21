// Last Stand mission bridge for frozen local match composition.
//
// After a valid frozen LOCAL SOLO/AI snapshot, the bridge publishes the requested
// host-only and per-row declarations to the mission's SCAR Lua state before the
// original Scar::StartScript runs. VANILLA, unavailable-provider and unfrozen
// paths leave the mission state alone. The bridge does not invent hero, race or
// companion identity and does not write GameInfo slots or player files.
//
// Scar owns a LuaConfig distinct from GlobalLua. Resolve the state through
// scar -> holder -> LuaConfig -> lua_State and validate every pointer before use.
// Scar::StartScript is called through the pinned SimEngine import slot at
// 0x00F8816C; the bridge replaces that four-byte slot, checks its identity and
// restores it under the runtime's lifetime rules. No executable stub is needed.
//
// LuaConfig::SetBoolean writes into the table on the stack. Before calling the
// engine's PushTableGlobals / SetBoolean / PopTable sequence, validate stack
// bounds and the global table. If the top is not a table, push LUA_GLOBALSINDEX,
// verify the result, then invoke the sequence. Refuse invalid state or type and
// read back from the actual globals table; a scratch table would not affect SCAR.
//
// The host-only flag requires the local SOLO composition. Per-row declarations
// describe each known world-player row independently, including mixed AI/OPEN
// compositions; unknown rows publish nothing and retain the mission fallback.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "../runtime/game_image/product_session_gate.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include <charconv>
#include "../runtime/services/diagnostics_sink.h"
#include "../../../variants/lss/results/native_local_debrief.h"
#endif
#include "../../../core/session/profiles/frozen_paint.h"
#include "custom_paint_payload.h"
#include "../../../core/session/profiles/frozen_random_paint.h"
#include "../../../core/session/profiles/frozen_host_profile.h"
#include "../../../core/model/heroes/hero_identity.h"
#include "../../../core/model/rules/last_stand_settings.h"
#include "ai_companion_tactics_scar.h"
#include "configured_loadout_scar.h"

namespace ss {

#if defined(LSS_UNIFIED_RUNTIME)
bool RuntimeStopRequested();
#endif

// ===========================================================================
// 1. GAME AND IMPORT IDENTITY PINS
// ===========================================================================

// --- DOW2.exe (the analysed build) -----------------------------------------
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kPeMachine     = 0x014Cu;

// --- the hook: one IAT slot, one call site ---------------------------------
const unsigned kSlotVa = 0x00F8816Cu;             // DOW2.exe's IAT slot for Scar::StartScript
const unsigned kSiteVa = 0x00427ABEu;             // `call dword ptr [0x00F8816C]`, the ONE caller
const unsigned char kSiteBytes[6] = { 0xFF, 0x15, 0x6C, 0x81, 0xF8, 0x00 };
const unsigned kSiteScanLo = 0x00401000u;         // DOW2.exe's .text, for the funnel claim
const unsigned kSiteScanHi = 0x00F8623Bu;         // 0x401000 + 0x0B8523B (`.text`'s own size)
const unsigned kSlotOnDiskRva = 0x00E34DD0u;      // the hint/name entry the image's slot points at

// --- SimEngine.dll ---------------------------------------------------------
const unsigned kSimTimeDateStamp = 0x5707FFB4u;
const unsigned kSimSizeOfImage   = 0x00093000u;
const unsigned kSimStartScriptRva = 0x3FA50u;     // ?StartScript@Scar@@QAE_NXZ
const unsigned char kSimStartScriptBytes[8] = {
    0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF
};

// --- LuaConfig.dll ---------------------------------------------------------
const unsigned kLuaTimeDateStamp = 0x5707FF8Au;
const unsigned kLuaSizeOfImage   = 0x00027000u;
const unsigned kRvaPushTableGlobals = 0x3410u;    // ?PushTableGlobals@LuaConfig@@QAEXXZ
const unsigned kRvaLCSetBool        = 0x44F0u;    // ?LCSetBool@@YGXAAVLuaConfig@@PBD_N@Z
const unsigned kRvaLCSetString      = 0x4B40u;    // ?LCSetString@@YGXAAVLuaConfig@@PBD1@Z
const unsigned kRvaPopTable         = 0x3690u;    // ?PopTable@LuaConfig@@QAEXXZ
const unsigned kRvaGetState         = 0x5240u;    // ?GetState@LuaConfig@@QAEPAUlua_State@@XZ
const unsigned kRvaLuaPushValue     = 0xA888u;    // _lua_pushvalue@8 - the engine's OWN push
const unsigned kRvaLuaGetField      = 0xAE21u;    // _lua_getfield@12
const unsigned kRvaLuaToLString     = 0xAAD0u;    // _lua_tolstring@12
const unsigned kRvaLuaLLoadBuffer   = 0xF35Eu;    // _luaL_loadbuffer@16
const unsigned kRvaLuaPCall          = 0xB242u;    // _lua_pcall@16
const unsigned kRvaLuaType          = 0xA8B3u;    // _lua_type@8
const unsigned kRvaLuaToBoolean     = 0xAAA8u;    // _lua_toboolean@8
const unsigned kRvaLuaSetTop        = 0xA711u;    // _lua_settop@8
const unsigned kRvaLuaGetTop        = 0xA701u;    // _lua_gettop@4
const unsigned kRvaLuaInsert        = 0xA78Bu;    // _lua_insert@8
const unsigned kRvaLuaSetHook       = 0xF98Au;    // _lua_sethook@16
const unsigned kRvaLuaGetHook       = 0xF9B8u;    // _lua_gethook@4
const unsigned kRvaLuaGetHookMask   = 0xF9C2u;    // _lua_gethookmask@4
const unsigned kRvaLuaGetHookCount  = 0xF9CDu;    // _lua_gethookcount@4
const unsigned kRvaLuaGetInfo       = 0x10484u;   // _lua_getinfo@12
const unsigned kRvaLuaRawEqual      = 0xA982u;    // _lua_rawequal@12
const unsigned kRvaLuaPushCClosure  = 0xAD1Du;    // _lua_pushcclosure@12
const unsigned kRvaLuaPushBoolean   = 0xAD9Fu;    // _lua_pushboolean@8
const unsigned kRvaLuaSetField      = 0xAFEDu;    // _lua_setfield@12
const unsigned kRvaLuaCall          = 0xB1F7u;    // _lua_call@12
const unsigned kRvaLuaObjLen        = 0xAB33u;    // _lua_objlen@8
const unsigned kRvaLuaRawGetI       = 0xAEABu;    // _lua_rawgeti@12
const unsigned kRvaLuaRawSetI       = 0xB0A2u;    // _lua_rawseti@12
const unsigned kRvaLuaPushNil       = 0xAC1Au;    // _lua_pushnil@4
const int      kLuaGlobalsIndex     = -10002;     // LUA_GLOBALSINDEX (`push 0xffffd8ee`)
const int      kLuaTableType        = 5;          // LUA_TTABLE - the invariant's own type
const int      kLuaTypeNone         = -1;
const int      kLuaTypeNil          = 0;
const int      kLuaTypeBoolean      = 1;
const int      kLuaTypeString       = 4;

// --- Lua state layout from the engine accessors ----------------------------
// These offsets describe the fields used by LuaConfig.dll accessors:
//   `_lua_gettop@4` (0xA701): `mov eax,[ecx+8]; sub eax,[ecx+0xc]; sar eax,4`
//                             -> top at +0x08, base at +0x0C, one TValue = 0x10 bytes;
//   `index2adr`     (0xA559): the LUA_GLOBALSINDEX arm ends `lea eax,[edx+0x48]`
//                             -> the globals TValue IS THE STATE'S OWN CELL at +0x48;
//   `_lua_type@8`   (0xA8B3): `mov eax,[eax+8]` -> a TValue's type tag is at +0x08.
// `state_globals_not_table` reads the globals cell's tag through THIS map, so a pointer that
// is not a `lua_State` is refused before its stack is accessed.
const unsigned kStateTopOff     = 0x08u;
const unsigned kStateBaseOff    = 0x0Cu;
const unsigned kStateGlobalsOff = 0x48u;
const unsigned kTValueTagOff    = 0x08u;
const unsigned kTValueBytes     = 0x10u;
// Bound the plausible stack depth in TValue slots; invalid depth refuses.
const unsigned kStackSlotsMax   = 0x10000u;

// The entry-byte signatures. Every symbol this module CALLS is pinned by its first bytes as
// well as by its RVA, so a symbol resolved by name can never be "some other function with
// the same name in a different build": the RVA check alone would pass for a rebuild that
// kept the export table and moved the code.
struct EntrySig {
    const char*    name;   // the export name resolved through GetProcAddress
    unsigned       rva;    // the RVA the symbol must sit at
    const unsigned char* bytes;
    unsigned       len;
};
const unsigned char kSigPushTableGlobals[9]  = { 0x56, 0x8B, 0xF1, 0x8B, 0x06, 0x6A, 0xFF, 0x50, 0xE8 };
const unsigned char kSigLCSetBool[12]        = { 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x4C, 0x24, 0x08, 0x50, 0x51, 0x8B, 0x4C };
const unsigned char kSigLCSetString[22]      = {
    0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x4C, 0x24, 0x08, 0x50,
    0x51, 0x8B, 0x4C, 0x24, 0x0C, 0xE8, 0xBD, 0xEF, 0xFF,
    0xFF, 0xC2, 0x0C, 0x00
};
const unsigned char kSigPopTable[11]         = { 0x53, 0x56, 0x57, 0x8B, 0xF1, 0x8B, 0x06, 0x6A, 0xFF, 0x50, 0xE8 };
const unsigned char kSigGetState[3]          = { 0x8B, 0x01, 0xC3 };
const unsigned char kSigLuaPushValue[12]     = { 0x8B, 0x44, 0x24, 0x08, 0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0xD6, 0xE8 };
const unsigned char kSigLuaGetField[14]      = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x83, 0xEC, 0x10, 0x56, 0x8B, 0x75, 0x08, 0x57 };
const unsigned char kSigLuaToLString[12]     = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x56, 0x8B, 0x75, 0x08, 0x8B, 0xD6 };
const unsigned char kSigLuaLLoadBuffer[16]   = {
    0x55, 0x8B, 0xEC, 0x51, 0x51, 0x8B, 0x45, 0x0C,
    0xFF, 0x75, 0x14, 0x89, 0x45, 0xF8, 0x8B, 0x45
};
const unsigned char kSigLuaPCall[16]          = {
    0x55, 0x8B, 0xEC, 0x51, 0x51, 0x8B, 0x45, 0x14,
    0x85, 0xC0, 0x56, 0x8B, 0x75, 0x08, 0x75, 0x04
};
const unsigned char kSigLuaType[12]          = { 0x8B, 0x44, 0x24, 0x08, 0x8B, 0x54, 0x24, 0x04, 0xE8, 0x99, 0xFC, 0xFF };
const unsigned char kSigLuaToBoolean[12]     = { 0x8B, 0x44, 0x24, 0x08, 0x8B, 0x54, 0x24, 0x04, 0xE8, 0xA4, 0xFA, 0xFF };
const unsigned char kSigLuaSetTop[12]        = { 0x8B, 0x4C, 0x24, 0x08, 0x85, 0xC9, 0x8B, 0x44, 0x24, 0x04, 0x7C, 0x24 };
const unsigned char kSigLuaGetTop[12]        = { 0x8B, 0x4C, 0x24, 0x04, 0x8B, 0x41, 0x08, 0x2B, 0x41, 0x0C, 0xC1, 0xF8 };
const unsigned char kSigLuaInsert[12]        = { 0x8B, 0x44, 0x24, 0x08, 0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0xD6, 0xE8 };
const unsigned char kSigLuaSetHook[12]       = { 0x8B, 0x4C, 0x24, 0x08, 0x85, 0xC9, 0x74, 0x08, 0x8B, 0x54, 0x24, 0x0C };
const unsigned char kSigLuaGetHook[8]        = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x40, 0x40, 0xC2 };
const unsigned char kSigLuaGetHookMask[8]    = { 0x8B, 0x44, 0x24, 0x04, 0x0F, 0xB6, 0x40, 0x36 };
const unsigned char kSigLuaGetHookCount[8]   = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x40, 0x38, 0xC2 };
const unsigned char kSigLuaGetInfo[12]       = { 0x55, 0x8B, 0xEC, 0x8B, 0x4D, 0x0C, 0x53, 0x56, 0x8B, 0x75, 0x08, 0x33 };
const unsigned char kSigLuaRawEqual[12]      = { 0x8B, 0x44, 0x24, 0x08, 0x8B, 0x54, 0x24, 0x04, 0x56, 0xE8, 0xC9, 0xFB };
const unsigned char kSigLuaPushCClosure[14]  = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75, 0x08, 0x8B, 0x46, 0x10, 0x8B, 0x48, 0x44, 0x3B };
const unsigned char kSigLuaPushBoolean[12]   = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x48, 0x08, 0x33, 0xD2, 0x39, 0x54, 0x24 };
const unsigned char kSigLuaSetField[14]      = { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x0C, 0x83, 0xEC, 0x10, 0x56, 0x8B, 0x75, 0x08, 0x57 };
const unsigned char kSigLuaCall[12]          = { 0x8B, 0x44, 0x24, 0x08, 0x56, 0x8B, 0x74, 0x24, 0x08, 0xFF, 0x74, 0x24 };
const unsigned char kSigLuaObjLen[12]        = { 0x8B, 0x44, 0x24, 0x08, 0x8B, 0x54, 0x24, 0x04, 0x56, 0xE8, 0x18, 0xFA };
const unsigned char kSigLuaRawGetI[14]       = { 0x8B, 0x44, 0x24, 0x08, 0x56, 0x8B, 0x74, 0x24, 0x08, 0x8B, 0xD6, 0xE8, 0x9E, 0xF6 };
const unsigned char kSigLuaRawSetI[14]       = { 0x8B, 0x44, 0x24, 0x08, 0x53, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x10, 0x8B, 0xD7, 0xE8 };
const unsigned char kSigLuaPushNil[12]       = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x48, 0x08, 0x83, 0x61, 0x08, 0x00, 0x83 };

const char* const kExeName       = "DOW2.exe";
const char* const kSimModuleName = "SimEngine.dll";
const char* const kLuaModuleName = "LuaConfig.dll";
const char* const kSimStartScriptName = "?StartScript@Scar@@QAE_NXZ";
const char* const kLuaPushTableGlobalsName = "?PushTableGlobals@LuaConfig@@QAEXXZ";
const char* const kLuaLCSetBoolName        = "?LCSetBool@@YGXAAVLuaConfig@@PBD_N@Z";
const char* const kLuaLCSetStringName      = "?LCSetString@@YGXAAVLuaConfig@@PBD1@Z";
const char* const kLuaPopTableName         = "?PopTable@LuaConfig@@QAEXXZ";
const char* const kLuaGetStateName         = "?GetState@LuaConfig@@QAEPAUlua_State@@XZ";
const char* const kLuaPushValueName         = "_lua_pushvalue@8";
const char* const kLuaGetFieldName         = "_lua_getfield@12";
const char* const kLuaToLStringName        = "_lua_tolstring@12";
const char* const kLuaLLoadBufferName      = "_luaL_loadbuffer@16";
const char* const kLuaPCallName            = "_lua_pcall@16";
const char* const kLuaTypeName             = "_lua_type@8";
const char* const kLuaToBooleanName        = "_lua_toboolean@8";
const char* const kLuaSetTopName           = "_lua_settop@8";
const char* const kLuaGetTopName           = "_lua_gettop@4";
const char* const kLuaInsertName           = "_lua_insert@8";
const char* const kLuaSetHookName          = "_lua_sethook@16";
const char* const kLuaGetHookName          = "_lua_gethook@4";
const char* const kLuaGetHookMaskName      = "_lua_gethookmask@4";
const char* const kLuaGetHookCountName     = "_lua_gethookcount@4";
const char* const kLuaGetInfoName          = "_lua_getinfo@12";
const char* const kLuaRawEqualName         = "_lua_rawequal@12";
const char* const kLuaPushCClosureName     = "_lua_pushcclosure@12";
const char* const kLuaPushBooleanName      = "_lua_pushboolean@8";
const char* const kLuaSetFieldName         = "_lua_setfield@12";
const char* const kLuaCallName             = "_lua_call@12";
const char* const kLuaObjLenName           = "_lua_objlen@8";
const char* const kLuaRawGetIName          = "_lua_rawgeti@12";
const char* const kLuaRawSetIName          = "_lua_rawseti@12";
const char* const kLuaPushNilName          = "_lua_pushnil@4";

// --- mission globals published by mission bridge -------------------------------
const char* const kGlobalName = "SURVIVE_SOLO_HOST_ONLY";
const int         kGlobalValue = 1;
const int         kLuaFunctionType = 6;
const int         kLuaMaskCall = 1;
const int         kLuaMultRet = -1;
const int         kLuaUpvalue1 = kLuaGlobalsIndex - 1;
const int         kLuaUpvalue2 = kLuaGlobalsIndex - 2;
const int         kLuaUpvalue3 = kLuaGlobalsIndex - 3;
const char* const kSurviveTableName = "Survive";
const char* const kSurviveInitializeName = "Initialize";
const char* const kSurviveSetupPlayersName = "SetupPlayers";
const char* const kSurvivePlayersName = "players";
const char* const kSurviveRowSignalName = "RowSignal";

// --- the PER-ROW signals, published in the same bracket, NOT gated on `DecideWrite` --------
// TWO globals per declared row and NO MORE: presence, and "the kind is an AI kind". The names
// carry the row index as a ONE-DIGIT DECIMAL SUFFIX with no separator, so `RowGlobal` parses
// them by their EXACT LENGTH - `SURVIVE_ROW_DECL_11` is NOT row 1, and refusing that shape is
// a self-test fixture rather than a comment.
const char* const kRowDeclPrefix = "SURVIVE_ROW_DECL_";
const char* const kRowAiPrefix   = "SURVIVE_ROW_AI_";
const int         kRowDeclValue  = 1;
const int         kRowAiValue    = 1;
// The number of per-row globals the bracket makes: two names for each companion row. (The row
// COUNT is `kCompanionRows` below; the two are tied together in the self-test, not here.)
const unsigned    kRowGlobalsPerRow = 2u;
// THE WORLD-PLAYER OFFSET - and it is TWO, not ONE. `g_kind[c]` is the companion at the 0-BASED
// index `c` (`kKindKeys[c] = ai<c+1>.kind`), its GameInfo row is `c + 1`, and the index the MISSION
// reads is the 1-BASED WORLD PLAYER of `World_GetPlayerAt(i)` - the SAME index
// `Survive.admission[]` is keyed by - which is `c + 2`, because world player 1 is the HOST and no
// `ai<n>.kind` describes it.
//
const unsigned    kRowWorldPlayerBase = 2u;

// --- legacy companion settings store, read only ---------------------------
const char* const kStoreRelPath   = "lss\\ai_identity_config.ini";
const char* const kStoreSection   = "ai";
const unsigned    kStoreReadMax   = 4095u;
const unsigned    kStoreLineMax   = 256u;
const unsigned    kStoreKeyMax    = 63u;
const unsigned    kStoreTokenMax  = 31u;
const unsigned    kStoreRawMax    = 32u;
const unsigned    kCompanionRows  = 2u;
const char* const kKindKeys[kCompanionRows] = { "ai1.kind", "ai2.kind" };
const char* const kKindOpenToken  = "OPEN";
const char* const kKindSoloToken  = "SOLO";
// ... and the per-row publication's own count, which is derived HERE so the two constants
// cannot drift apart: two globals for each companion row.
const unsigned    kRowGlobalsMax  = kCompanionRows * kRowGlobalsPerRow;

// Frozen custom-gear snapshots travel as one bounded, versioned string per companion world slot.
// The names are deliberately reserved and the payload never describes the human or AI_RANDOM.
const char* const kCustomLoadoutName[kCompanionRows] = {
    "LSS_CustomLoadoutV1_2", "LSS_CustomLoadoutV1_3"
};
const unsigned    kCustomLoadoutMax = 192u;
const char* const kRandomGearLevelName[kCompanionRows] = {
    "LSS_RandomGearLevelV1_2", "LSS_RandomGearLevelV1_3"
};

void RandomGearLevelText(const LssSessionSlotV1& slot, char (&out)[4]) {
    out[0] = '\0';
    if (slot.kind == LSS_SLOT_AI_RANDOM && (slot.fields & LSS_SLOT_HAS_LEVEL) &&
        slot.level >= 1u && slot.level <= 20u)
        wsprintfA(out, "%u", slot.level);
}
const char* const kHostPaintChapterName = "LSS_LocalHostPaintChapter";
const char* const kHostWorldSlotName = "LSS_HostWorldSlotV1";
const unsigned kGuestCount = 2u;
const char* const kGuestPaintChapterName[kGuestCount] = {
    "LSS_GuestPaintChapterV1", "LSS_Guest2PaintChapterV1"
};
const char* const kGuestWorldSlotName[kGuestCount] = {
    "LSS_GuestWorldSlotV1", "LSS_Guest2WorldSlotV1"
};
// Pages are the same canonical hero IDs used by the generated receiver roster.
void HostLoadoutGlobalName(unsigned hero, char* out) {
    wsprintfA(out, "LSS_HostLoadoutV1_%u", hero);
}
void GuestLoadoutGlobalName(unsigned guestIndex, unsigned hero, char* out) {
    wsprintfA(out, guestIndex == 0u ? "LSS_GuestLoadoutV1_%u" : "LSS_Guest2LoadoutV1_%u", hero);
}
const unsigned kCustomPaintMax = 1280u;
const char* const kCustomPaintName[kCompanionRows] = {
    "LSS_CustomPaintV1_2", "LSS_CustomPaintV1_3"
};
const unsigned kCustomPaintDiagnosticMax = 2048u;
const char* const kCustomPaintResultName[kCompanionRows] = {
    "LSS_CustomPaintResultV1_2", "LSS_CustomPaintResultV1_3"
};
const char* const kConfiguredLoadoutReportName = "LSSConfiguredLoadoutReportV1";
const char* const kConfiguredLoadoutAllowedName = "LSSConfiguredLoadoutAllowedV1";
const char* const kRandomPaintAllowedName = "LSSRandomPaintAllowedV1";
const unsigned    kConfiguredLoadoutReportLineMax = 2047u;

// --- this module's own carrier (compiled default OFF) ----------------------
const char* const kConfigRelPath  = "lss\\mission_bridge_config.ini";
const char* const kConfigSection  = "mission_bridge";
const char* const kConfigKey      = "enable";
const unsigned    kConfigReadMax  = 4095u;

// --- the path rule: <workspace>\... from the LOADED MODULE's own file name --
const char* const kWorkspaceMarker = "\\dow2-last-stand\\";
const char* const kLogDirLeaf      = "mission_bridge_logs";
const char* const kLogLeaf         = "mission_bridge";

// --- bounds ----------------------------------------------------------------
const unsigned kHookBudget      = 8u;      // local Scar::StartScript entries per frozen generation
const unsigned kInstallAttempts = 60u;     // only the "engine not up yet" reasons are retried
const unsigned kInstallWaitMs   = 1000u;

// ===========================================================================
// 2. THE NAMES. Every refusal and every outcome this module can report is a
//    constant here, so the log, the self-test, the README and the verifier
//    cannot drift apart.
// ===========================================================================
const char* const kRefDisabled         = "disabled";
const char* const kRefConfigUnresolved = "config_unresolved";
const char* const kRefIdentity         = "identity";
const char* const kRefPeFields         = "pe_fields";
const char* const kRefEngineModules    = "engine_modules";
const char* const kRefSetterSymbols    = "setter_symbols";
const char* const kRefStartScriptBinding = "sim_startscript_binding";
const char* const kRefSiteBytes        = "site_bytes";
const char* const kRefSlotValue        = "slot_value_foreign";
const char* const kRefSlotProtect      = "slot_protect";
const char* const kRefSlotReadback     = "slot_readback";
const char* const kRefStateAbsent      = "state_absent";
const char* const kRefHookBudget       = "hook_budget";
// Refuse a missing globals table, invalid stack shape, unwritable top cell or
// failed globals push before invoking LuaConfig's fatal table operations.
const char* const kRefStateGlobals     = "state_globals_not_table";
const char* const kRefStateStack       = "state_stack_shape";
const char* const kRefTopUnwritable    = "state_top_unwritable";
const char* const kRefPushNotTable     = "globals_push_not_table";
// A failed per-row globals push refuses before the engine's table operations
// and restores the validated stack depth.
const char* const kRefRowPushNotTable  = "row_decl_push_not_table";

// Store failures distinguish an unreadable store from absent, unknown and
// non-SOLO slot kinds.
const char* const kRefStoreUnreadable = "store_unreadable";
const char* const kRefStoreAbsent     = "store_kind_absent";
const char* const kRefStoreUnknown    = "store_kind_unknown";
const char* const kRefStoreNotSolo    = "store_kind_not_solo";

// Report successful, refused, missing and mismatched write outcomes separately.
const char* const kOutWritten       = "written";
const char* const kOutRefusedByType = "refused_by_type";
const char* const kOutNotLanded     = "write_not_landed";
const char* const kOutMismatch      = "readback_mismatch";

// ===========================================================================
// 3. LOGGING - the module's OWN directory is the one Steam path it may use
// ===========================================================================
char        g_logPath[MAX_PATH * 2] = { 0 };
bool        g_logReady = false;
const char* g_logSrc   = "unresolved";
unsigned    g_logRefused = 0u;
unsigned    g_logOwnDirSteam = 0u;   // the ONE acceptance in `LogOpenCandidate` fired for the armed path
char        g_modulePath[MAX_PATH * 2] = { 0 };
char        g_exePath[MAX_PATH * 2] = { 0 };

bool ModuleFileOf(const void* addr, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &self)) return false;
    if (!GetModuleFileNameA(self, out, cap)) { out[0] = '\0'; return false; }
    return out[0] != '\0';
}

bool ExeFileOf(char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetModuleFileNameA(0, out, cap);
    if (n == 0u || n >= cap) { out[0] = '\0'; return false; }
    return true;
}

// "<dir>\<leaf>" -> "<dir>\" (the trailing separator is KEPT).
bool DirOf(const char* path, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!path || !path[0]) return false;
    const char* end = path + lstrlenA(path);
    while (end > path && (end[-1] == '\\' || end[-1] == '/')) end--;
    const char* slash = 0;
    for (const char* p = path; p < end; ++p) if (*p == '\\' || *p == '/') slash = p;
    if (!slash) return false;
    const unsigned n = (unsigned)(slash - path) + 1u;
    if (n + 1u > cap) return false;
    for (unsigned i = 0; i < n; ++i) out[i] = path[i];
    out[n] = '\0';
    return true;
}

// Resolve the workspace root from the module path and its root marker.
bool WorkspaceRootOf(const char* path, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!path || !path[0]) return false;
    const unsigned mlen = (unsigned)lstrlenA(kWorkspaceMarker);
    for (const char* p = path; *p; ++p) {
        bool match = true;
        for (unsigned i = 0; i < mlen; ++i) if (p[i] != kWorkspaceMarker[i]) { match = false; break; }
        if (!match) continue;
        const unsigned n = (unsigned)(p - path) + mlen;
        if (n + 1u > cap) return false;
        for (unsigned i = 0; i < n; ++i) out[i] = path[i];
        out[n] = '\0';
        return true;
    }
    return false;
}

// Test whether the candidate is the module directory or a descendant.
// Match whole path components case-insensitively; keep SteamPath a pure query.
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

// Use one path walk for classification and opening so refusal precedes every
// write and the query and write paths cannot disagree.
bool LogOpenCandidate(const char* dll, bool create, bool allowSelfDir) {
    if (!dll || !dll[0]) return false;
    for (const char* p = dll; *p; ++p) {
        if (p[0] != '\\') continue;
        char comp[32];
        unsigned n = 1u;
        comp[0] = '\\';
        while (p[n] && p[n] != '\\' && n < sizeof(comp) - 2u) { comp[n] = p[n]; ++n; }
        comp[n] = '\\';
        comp[n + 1u] = '\0';
        if (lstrcmpiA(comp, "\\steamapps\\") == 0 || lstrcmpiA(comp, "\\steam\\") == 0) {
            // REFUSED - unless this IS the module's own directory, which is the ONE acceptance:
            // nothing is opened, nothing is armed, and the refusal is counted and named.
            if (!allowSelfDir || !UnderSelfDir(dll, dll)) {
                ++g_logRefused;
                g_logSrc = "steam_path";
                g_logPath[0] = '\0';
                g_logReady = false;
                return false;
            }
            g_logOwnDirSteam = 1u;   // NAMED, never silent: a reader can see WHY it was accepted
        }
    }
    if (!create) return true;                 // the seam's question, answered with no file I/O
    wsprintfA(g_logPath, "%s\\%s", dll, kLogDirLeaf);
    if (!CreateDirectoryA(g_logPath, 0) && GetLastError() != ERROR_ALREADY_EXISTS) {
        // A record this module cannot place is a silent failure, so fall back to the module's
        // own directory before giving up - and name which one was used.
        lstrcpynA(g_logPath, dll, sizeof(g_logPath));
        g_logSrc = "module_dir";
    } else {
        g_logSrc = "module_dir_sub";
    }
    char file[MAX_PATH * 2];
    wsprintfA(file, "%s\\%s-%lu.log", g_logPath, kLogLeaf, (unsigned long)GetCurrentProcessId());
    lstrcpynA(g_logPath, file, sizeof(g_logPath));
    g_logReady = true;
    return true;
}

// Classify path components without applying the module-directory exception.
// The write path uses the same walk with that exception enabled.
bool SteamPath(const char* dll) { return !LogOpenCandidate(dll, false, false); }

void LogInit() {
#if defined(LSS_UNIFIED_RUNTIME)
    // The unified diagnostics owner will provide the optional sink. No legacy
    // per-module path or file is opened by the runtime image.
    return;
#else
    if (g_logReady) return;
    g_logPath[0] = '\0';
    ModuleFileOf((const void*)&LogInit, g_modulePath, sizeof(g_modulePath));
    ExeFileOf(g_exePath, sizeof(g_exePath));
    if (!g_modulePath[0]) { g_logSrc = "no_module_path"; return; }
    char dll[MAX_PATH * 2];
    lstrcpynA(dll, g_modulePath, sizeof(dll));
    char* slash = dll;
    for (char* p = dll; *p; ++p) if (*p == '\\' || *p == '/') slash = p;
    *slash = '\0';
    LogOpenCandidate(dll, true, true);
#endif
}

// `_vsnprintf` truncates and the terminator is written explicitly, because msvcrt's
// `_vsnprintf` does not when it truncates.
#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[2304u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::MatchMissionBridge,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logReady || !g_logPath[0]) return;
    // One full bounded mission-owned line (2047 bytes) plus its log prefix fits intact.
    char line[2304];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 1] = '\0';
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
#if defined(LSS_UNIFIED_RUNTIME)
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#endif

// ===========================================================================
// 4. COUNTERS
// ===========================================================================
unsigned g_installs = 0, g_uninstalls = 0, g_refusals = 0, g_guards = 0;
unsigned g_hookEntries = 0, g_writes = 0, g_setterCalls = 0;
unsigned g_sessionHookEntries = 0, g_sessionBudgetRefused = 0;
unsigned g_outWritten = 0, g_outRefusedByType = 0, g_outNotLanded = 0, g_outMismatch = 0;
// Count this module's Lua stack pushes and pops; they must balance so the
// mission does not retain a leaked value. Engine-owned pairs are not counted.
unsigned g_stackPushes = 0, g_stackPops = 0;
// The per-row bracket counts its own stack operations separately.
unsigned g_rowDeclCalls = 0;      // every ENGINE call the row bracket makes
unsigned g_rowDeclBools = 0;      // ... of which the `LCSetBool` calls (2 per published row)
unsigned g_rowDeclLanded = 0;     // ... and the globals whose readback found the value written
unsigned g_rowPushes = 0, g_rowPops = 0;
unsigned g_rowOwnPush = 0;        // ... one push per publication: the bracket's OWN invariant push
unsigned g_rowRuns = 0;           // ... and the number of times the bracket RAN at all
unsigned g_rowRefusals = 0;
unsigned g_storeReads = 0, g_storeUnreadable = 0;
const char* g_lastRefusal = "";
char        g_lastDetail[192] = { 0 };
bool        g_installed = false;
bool        g_hooked = false;
unsigned    g_thunkSeen = 0;
unsigned    g_slotBefore = 0, g_slotAfter = 0;
unsigned    g_lastSlotSeen = 0;
unsigned    g_moduleBase = 0, g_simBase = 0, g_luaBase = 0;

// A refusal: one function, so a guard cannot be written without its name.
void Refuse(const char* name, const char* detail) {
    ++g_refusals;
    g_lastRefusal = name;
    lstrcpynA(g_lastDetail, detail ? detail : "", sizeof(g_lastDetail));
    Log("REFUSED name=%s detail=%s", name, detail ? detail : "");
}

void GuardFail(const char* name, const char* detail) {
    ++g_guards;
    Refuse(name, detail);
}

// ===========================================================================
// 5. GUARDED MEMORY ACCESS (no __try/__except under this GCC)
// ===========================================================================
bool PageCovers(unsigned va, unsigned len) {
    if (!va) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    return ((const unsigned char*)va + len) <= ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

bool ReadU32(unsigned va, unsigned* out) {
    if (!out || !PageCovers(va, 4)) return false;
    *out = *(const unsigned*)va;
    return true;
}

bool ReadBytes(unsigned va, void* out, unsigned len) {
    if (!out || !PageCovers(va, len)) return false;
    const unsigned char* p = (const unsigned char*)va;
    unsigned char* q = (unsigned char*)out;
    for (unsigned i = 0; i < len; ++i) q[i] = p[i];
    return true;
}

// ===========================================================================
// 6. LEGACY SETTINGS STORE - section [ai], keys ai1/ai2.kind
// Read-only parser: 256-byte accumulator, whole-line ;/# comments, section
// truncation at ], case-insensitive key matching and last usable value wins.
// ===========================================================================
enum Kind {
    kKindOpen = 0, kKindHuman = 1, kKindCustom = 2, kKindRandom = 3,
    kKindAbsent = -1, kKindUnknown = -2, kKindMalformed = -3, kKindSolo = -4
};

struct StoreKind {
    int  kind;
    bool saw;
    bool parsed;
    char raw[kStoreRawMax];
    const char* src;
};
StoreKind   g_kind[kCompanionRows];
const char* g_storeSrc = "unset";
char        g_storePath[MAX_PATH * 2] = { 0 };
char        g_storeTested[MAX_PATH * 2] = { 0 };
bool        g_storeResolved = false;
unsigned    g_storeSize = 0, g_storeTimeLo = 0, g_storeTimeHi = 0;
// THE SELF-TEST'S TWO SEAMS (never set in a game): a store BODY parsed exactly as a file's
// would be, and two PATHS so the real readers can be driven against fixtures. The
// operator's own store and carrier are only ever READ by this module.
const char* g_storeSeamText = 0;
char        g_storeSeamPath[MAX_PATH * 2] = { 0 };
char        g_configSeamPath[MAX_PATH * 2] = { 0 };
char        g_switchPath[MAX_PATH * 2] = { 0 };
bool        g_switchOn = false;
bool        g_switchResolved = false;

const char* KindToken(int kind) {
    if (kind == kKindOpen)   return "OPEN";
    if (kind == kKindHuman)  return "HUMAN";
    if (kind == kKindCustom) return "AI_CUSTOM";
    if (kind == kKindRandom) return "AI_RANDOM";
    if (kind == kKindSolo)   return "SOLO";
    if (kind == kKindAbsent) return "(absent)";
    if (kind == kKindMalformed) return "(malformed)";
    return "(unknown)";
}

// The mission receives only a frozen, local LSS session snapshot. This is a pure shape check: it
// does not read the identity file, touch Lua, or infer an AI identity from a missing value.
bool MissionSnapshotShapeValid(const LssSessionStateV1* s) {
    return LssSessionAllowsLocalWritesV1(s) &&
           s->start_kind == LSS_START_LOCAL &&
           LssProductSessionSnapshotShapeValidV1(s);
}

bool SessionNeedsHostOnly(const LssSessionStateV1* s) {
    return MissionSnapshotShapeValid(s) && s->global_mode == LSS_MODE_SOLO;
}

bool FillKindsFromSession(const LssSessionStateV1* s) {
    if (!MissionSnapshotShapeValid(s)) return false;
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        StoreKind* kind = &g_kind[c];
        const unsigned slotKind = s->slots[c].kind;
        if (slotKind == LSS_SLOT_EMPTY || slotKind == LSS_SLOT_OPEN) kind->kind = kKindOpen;
        else if (slotKind == LSS_SLOT_HUMAN) kind->kind = kKindHuman;
        else if (slotKind == LSS_SLOT_AI_RANDOM) kind->kind = kKindRandom;
        else if (slotKind == LSS_SLOT_AI_CUSTOM) kind->kind = kKindCustom;
        else return false;
        kind->saw = true;
        kind->parsed = true;
        lstrcpynA(kind->raw, KindToken(kind->kind), sizeof(kind->raw));
        kind->src = "session_snapshot";
    }
    g_storeSrc = "session_snapshot";
    g_storeSize = 0u;
    g_storeTimeLo = g_storeTimeHi = 0u;
    g_storePath[0] = '\0';
    g_storeTested[0] = '\0';
    return true;
}

bool SessionOwnerMatches(bool bound, void* ownerState, unsigned ownerGeneration,
                        unsigned ownerFreezeGeneration, void* state,
                        const LssSessionStateV1* snapshot) {
    return bound && state && ownerState == state && snapshot &&
           ownerGeneration == snapshot->generation &&
           ownerFreezeGeneration == snapshot->freeze_generation;
}

bool ReadFrozenLocalSession(LssSessionStateV1* out, const char** reasonOut) {
    if (reasonOut) *reasonOut = "provider_missing";
    if (!out) return false;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    if (!provider.available()) return false;
    LssQuerySessionStateV1Fn query = provider.providers().query_session;
#else
    HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    if (!provider) return false;
    LssQuerySessionStateV1Fn query = (LssQuerySessionStateV1Fn)
        GetProcAddress(provider, "LssQuerySessionStateV1");
#endif
    if (!query) { if (reasonOut) *reasonOut = "provider_export_missing"; return false; }
    ZeroMemory(out, sizeof(*out));
    if (!query(out, (LssU32)sizeof(*out))) {
        if (reasonOut) *reasonOut = "provider_query_failed";
        return false;
    }
    if (out->phase != LSS_SESSION_FROZEN || out->start_kind != LSS_START_LOCAL ||
        (out->global_mode != LSS_MODE_SOLO && out->global_mode != LSS_MODE_AI)) {
        if (reasonOut) *reasonOut = "session_not_local_frozen";
        return false;
    }
    if (!MissionSnapshotShapeValid(out)) {
        if (reasonOut) *reasonOut = "session_shape_invalid";
        return false;
    }
    if (reasonOut) *reasonOut = "none";
    return true;
}

// ===========================================================================
// 7. LEGACY CONFIGURATION - `[mission_bridge] enable=<0|1>`.
//    Compiled default 0: at the default this module installs nothing at all.
// ===========================================================================
void SwitchRead() {
    // This is a required product component, not a per-feature user switch.
    g_switchOn = true;
    return;
}

// ===========================================================================
// 8. THE SETTER SEAM - the engine's own three calls, resolved by name and
//    pinned by RVA and by entry bytes.
// ===========================================================================
typedef void (__fastcall *PfnTableOp)(void* self);                       // thiscall, no args
typedef void (__stdcall  *PfnLCSetBool)(void* lc, const char* name, int value);
typedef void (__stdcall  *PfnLCSetString)(void* lc, const char* name, const char* value);
typedef int  (__stdcall  *PfnLuaGetTop)(void* L);
typedef int  (__stdcall  *PfnLuaType)(void* L, int idx);
typedef int  (__stdcall  *PfnLuaToBoolean)(void* L, int idx);
typedef const char* (__stdcall *PfnLuaToLString)(void* L, int idx, unsigned* len);
typedef int  (__stdcall  *PfnLuaLLoadBuffer)(void* L, const char* buffer, unsigned len,
                                             const char* name);
typedef int  (__stdcall  *PfnLuaPCall)(void* L, int nargs, int nresults, int errfunc);
typedef void (__stdcall  *PfnLuaSetTop)(void* L, int idx);
typedef void (__stdcall  *PfnLuaGetField)(void* L, int idx, const char* k);
typedef void (__stdcall  *PfnLuaInsert)(void* L, int idx);
typedef void (__stdcall  *PfnLuaPushValue)(void* L, int idx);
typedef void (__stdcall  *PfnLuaSetField)(void* L, int idx, const char* k);
typedef void (__stdcall  *PfnLuaPushBoolean)(void* L, int value);
typedef void (__stdcall  *PfnLuaPushNil)(void* L);
typedef void (__stdcall  *PfnLuaPushCClosure)(void* L, int (__stdcall *fn)(void*), int nup);
typedef int  (__stdcall  *PfnLuaRawEqual)(void* L, int idx1, int idx2);
typedef int  (__stdcall  *PfnLuaGetInfo)(void* L, const char* what, void* ar);
typedef void (__stdcall  *PfnLuaHook)(void* L, void* ar);
typedef int  (__stdcall  *PfnLuaSetHook)(void* L, PfnLuaHook hook, int mask, int count);
typedef PfnLuaHook (__stdcall *PfnLuaGetHook)(void* L);
typedef int  (__stdcall  *PfnLuaGetHookInt)(void* L);
typedef void (__stdcall  *PfnLuaCall)(void* L, int nargs, int nresults);
typedef unsigned (__stdcall *PfnLuaObjLen)(void* L, int idx);
typedef void (__stdcall  *PfnLuaRawGetI)(void* L, int idx, int n);
typedef void (__stdcall  *PfnLuaRawSetI)(void* L, int idx, int n);
typedef void* (__fastcall *PfnLuaGetState)(void* lc);                    // thiscall, no args

PfnTableOp       g_pushTableGlobals = 0;
PfnLCSetBool     g_lcSetBool = 0;
PfnLCSetString   g_lcSetString = 0;
PfnTableOp       g_popTable = 0;
PfnLuaGetTop     g_luaGetTop = 0;
PfnLuaType       g_luaType = 0;
PfnLuaToBoolean  g_luaToBoolean = 0;
PfnLuaToLString  g_luaToLString = 0;
PfnLuaLLoadBuffer g_luaLLoadBuffer = 0;
PfnLuaPCall       g_luaPCall = 0;
PfnLuaSetTop     g_luaSetTop = 0;
PfnLuaGetField   g_luaGetField = 0;
PfnLuaInsert     g_luaInsert = 0;
PfnLuaPushValue  g_luaPushValue = 0;
PfnLuaGetState   g_luaGetState = 0;
PfnLuaSetHook    g_luaSetHook = 0;
PfnLuaGetHook    g_luaGetHook = 0;
PfnLuaGetHookInt g_luaGetHookMask = 0;
PfnLuaGetHookInt g_luaGetHookCount = 0;
PfnLuaGetInfo    g_luaGetInfo = 0;
PfnLuaRawEqual   g_luaRawEqual = 0;
PfnLuaPushCClosure g_luaPushCClosure = 0;
PfnLuaPushBoolean g_luaPushBoolean = 0;
PfnLuaSetField   g_luaSetField = 0;
PfnLuaCall       g_luaCall = 0;
PfnLuaObjLen     g_luaObjLen = 0;
PfnLuaRawGetI    g_luaRawGetI = 0;
PfnLuaRawSetI    g_luaRawSetI = 0;
PfnLuaPushNil    g_luaPushNil = 0;

LssSessionStateV1 g_activeSession;
LssFrozenHostProfileBankV1 g_activeHostBank;
unsigned g_activeHostQuery = LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
unsigned g_hostPayloadReadyMask = 0u;
bool g_hostPaintReady = false;
LssFrozenHostProfileBankV1 g_activeGuestBank[kGuestCount];
unsigned g_activeGuestQuery[kGuestCount] = {
    LSS_FROZEN_HOST_QUERY_UNAVAILABLE, LSS_FROZEN_HOST_QUERY_UNAVAILABLE
};
unsigned g_guestPayloadReadyMask[kGuestCount] = { 0u, 0u };
bool g_guestPaintReady[kGuestCount] = { false, false };
unsigned g_customPayloadReady = 0u;
unsigned g_randomPaintReadyMask = 0u;
volatile LONG g_loadoutReportStopped = 1;
volatile LONG g_loadoutReportRegistered = 0;
void* g_loadoutReportOwnerState = 0;
unsigned g_loadoutReportGeneration = 0u, g_loadoutReportFreezeGeneration = 0u;
DWORD g_loadoutReportThreadId = 0u;
unsigned g_loadoutReportExpectedMask = 0u, g_loadoutReportSeenMask = 0u;
unsigned g_paintReportAttempt[kCompanionRows] = { 0u, 0u };
volatile LONG g_loadoutAllowedStopped = 1;
volatile LONG g_loadoutAllowedRegistered = 0;
void* g_loadoutAllowedOwnerState = 0;
unsigned g_loadoutAllowedGeneration = 0u, g_loadoutAllowedFreezeGeneration = 0u;
DWORD g_loadoutAllowedThreadId = 0u;
unsigned g_loadoutAllowedCustomMask = 0u;
HMODULE g_loadoutReportModuleReference = 0;
bool g_loadoutReportModuleRetained = false;

void* g_runtimeHookState = 0;
void* g_sessionOwnerState = 0;
unsigned g_sessionOwnerGeneration = 0, g_sessionOwnerFreezeGeneration = 0;
unsigned g_sessionOwnerBound = 0, g_sessionHookConsumed = 0;
unsigned g_runtimeHooksArmed = 0, g_runtimeHooksInstalled = 0;
unsigned g_runtimeWrappersInstalled = 0, g_runtimeRowsPruned = 0;
const char* g_lastSessionGate = "";

void __stdcall OnLuaCallHook(void* L, void* ar);
int __stdcall WrappedSetupPlayers(void* L);
int __stdcall ReportConfiguredLoadoutV1(void* L);
int __stdcall ConfiguredLoadoutAllowedV1(void* L);
bool RegisterConfiguredLoadoutCallbacks(void* L, unsigned entryTop,
                                        const LssSessionStateV1* snapshot);
void ClearConfiguredLoadoutCallbacks(void* L, unsigned entryTop, const char* reason);
bool HasCustomCompanion(const LssSessionStateV1* snapshot) {
    if (!snapshot) return false;
    for (unsigned c = 0u; c < kCompanionRows; ++c)
        if (snapshot->slots[c].kind == LSS_SLOT_AI_CUSTOM) return true;
    return false;
}

bool HasRandomCompanion(const LssSessionStateV1* snapshot) {
    if (!snapshot) return false;
    for (unsigned c = 0u; c < kCompanionRows; ++c)
        if (snapshot->slots[c].kind == LSS_SLOT_AI_RANDOM) return true;
    return false;
}
bool HasConfiguredReceiverCompanion(const LssSessionStateV1* snapshot) {
    return HasCustomCompanion(snapshot) || HasRandomCompanion(snapshot);
}
bool HasConfiguredReceiver(const LssSessionStateV1* snapshot) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (snapshot && (snapshot->slots[0].kind == LSS_SLOT_HUMAN ||
                     snapshot->slots[1].kind == LSS_SLOT_HUMAN)) return true;
#endif
    if (HasConfiguredReceiverCompanion(snapshot) || g_hostPaintReady ||
        (g_activeHostQuery == LSS_FROZEN_HOST_QUERY_AVAILABLE &&
         g_hostPayloadReadyMask != 0u)) {
        return true;
    }
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        if (g_guestPaintReady[g] ||
            (g_activeGuestQuery[g] == LSS_FROZEN_HOST_QUERY_AVAILABLE &&
             g_guestPayloadReadyMask[g] != 0u)) {
            return true;
        }
    }
    return false;
}

bool ReadFrozenHostPaintForSession(const LssSessionStateV1& session, lss::LocalHostPaint* out) {
    *out = {};
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    const auto readPaint = provider.available() ? provider.providers().read_frozen_host_paint : nullptr;
    return readPaint && readPaint(session, out);
#else
    (void)session;
    return false;
#endif
}

// Bind the copied bank to the same frozen session and provider lease as the VM.
// It contains no native player identity and never rereads editable settings.
int ReadFrozenHostBankForSession(const LssSessionStateV1* session, LssFrozenHostProfileBankV1* out) {
    if (!session || !out || !MissionSnapshotShapeValid(session)) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    memset(out, 0, sizeof(*out));
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    LssQueryFrozenHostProfileBankV1Fn query = provider.available() ?
        provider.providers().query_frozen_host_profile_bank : 0;
#else
    HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    LssQueryFrozenHostProfileBankV1Fn query = provider ? (LssQueryFrozenHostProfileBankV1Fn)
        GetProcAddress(provider, "LssQueryFrozenHostProfileBankV1") : 0;
#endif
    if (!query) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    const int result = query(out, sizeof(*out));
    if (result == LSS_FROZEN_HOST_QUERY_UNBOUND) return result;
    if (result != LSS_FROZEN_HOST_QUERY_AVAILABLE ||
        out->abi_version != LSS_FROZEN_HOST_BANK_ABI_V1 || out->struct_size != sizeof(*out) ||
        out->generation != session->generation || out->freeze_generation != session->freeze_generation ||
        out->global_mode != session->global_mode ||
        LssFrozenHostBankModeIndexV1(out->global_mode) < 0) {
        memset(out, 0, sizeof(*out));
        return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    }
    return result;
}

bool GuestSlotActiveForSession(const LssSessionStateV1& session, unsigned guestIndex) {
    if (guestIndex >= kGuestCount || session.global_mode != LSS_MODE_AI) return false;
    if (session.slots[0].kind != LSS_SLOT_HUMAN) return false;
    return guestIndex == 0u || session.slots[1].kind == LSS_SLOT_HUMAN;
}

bool ReadFrozenGuestPaintForSessionAt(unsigned guestIndex, const LssSessionStateV1& session,
                                      lss::LocalHostPaint* out) {
    *out = {};
    if (!GuestSlotActiveForSession(session, guestIndex)) {
        return false;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    if (!provider.available()) return false;
    const auto readAt = provider.providers().read_frozen_guest_paint_at;
    if (readAt) return readAt(guestIndex, session, out);
    if (guestIndex != 0u) return false;
    const auto readPaint = provider.providers().read_frozen_guest_paint;
    return readPaint && readPaint(session, out);
#else
    (void)session;
    return false;
#endif
}

bool ReadHumanPaintPayload(const LssSessionStateV1& session, unsigned seat,
                          char (&payload)[kCustomPaintMax], lss::LocalHostPaint* appearance = nullptr) {
    payload[0] = '\0';
    lss::LocalHostPaint paint = {};
    const bool available = seat == 0u ? ReadFrozenHostPaintForSession(session, &paint) :
        ReadFrozenGuestPaintForSessionAt(seat - 1u, session, &paint);
    if (!available || !lss::dow2::EncodeHumanPaint(paint, payload, sizeof(payload))) return false;
    if (appearance) *appearance = paint;
    return true;
}

int ReadFrozenGuestBankForSessionAt(unsigned guestIndex, const LssSessionStateV1* session,
                                    LssFrozenHostProfileBankV1* out) {
    if (!session || !out || !MissionSnapshotShapeValid(session)) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    memset(out, 0, sizeof(*out));
    if (!GuestSlotActiveForSession(*session, guestIndex)) {
        return LSS_FROZEN_HOST_QUERY_UNBOUND;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    int result = LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    if (provider.available() && provider.providers().query_frozen_guest_profile_bank_at) {
        result = provider.providers().query_frozen_guest_profile_bank_at(guestIndex, out, sizeof(*out));
    } else if (guestIndex == 0u && provider.available() && provider.providers().query_frozen_guest_profile_bank) {
        result = provider.providers().query_frozen_guest_profile_bank(out, sizeof(*out));
    } else {
        return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    }
#else
    typedef int (__cdecl *QueryGuestBankAtFn)(unsigned, LssFrozenHostProfileBankV1*, LssU32);
    HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    QueryGuestBankAtFn queryAt = provider ? (QueryGuestBankAtFn)(void*)
        GetProcAddress(provider, "LssQueryFrozenGuestProfileBankAtV1") : 0;
    LssQueryFrozenHostProfileBankV1Fn query = (!queryAt && guestIndex == 0u && provider)
        ? (LssQueryFrozenHostProfileBankV1Fn)(void*)GetProcAddress(provider, "LssQueryFrozenGuestProfileBankV1")
        : 0;
    if (!queryAt && !query) return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    const int result = queryAt ? queryAt(guestIndex, out, sizeof(*out)) : query(out, sizeof(*out));
#endif
    if (result == LSS_FROZEN_HOST_QUERY_UNBOUND) {
        memset(out, 0, sizeof(*out));
        return LSS_FROZEN_HOST_QUERY_UNBOUND;
    }
    if (result != LSS_FROZEN_HOST_QUERY_AVAILABLE ||
        out->abi_version != LSS_FROZEN_HOST_BANK_ABI_V1 || out->struct_size != sizeof(*out) ||
        out->generation != session->generation || out->freeze_generation != session->freeze_generation ||
        out->global_mode != LSS_MODE_AI ||
        LssFrozenHostBankModeIndexV1(out->global_mode) < 0) {
        memset(out, 0, sizeof(*out));
        return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
    }
    return result;
}

struct PeFacts { unsigned base; unsigned machine; unsigned timeDateStamp; unsigned sizeOfImage; bool ok; };

bool PeFactsOf(HMODULE m, PeFacts* out) {
    if (out) { out->base = 0; out->machine = 0; out->timeDateStamp = 0; out->sizeOfImage = 0; out->ok = false; }
    if (!m || !out) return false;
    const unsigned base = (unsigned)(ULONG_PTR)m;
    out->base = base;
    if (!PageCovers(base, 0x40)) return false;
    const unsigned char* p = (const unsigned char*)base;
    const unsigned ntOff = *(const unsigned*)(p + 0x3C);
    if (ntOff < 0x40u || ntOff > 0x400u) return false;
    if (!PageCovers(base + ntOff, 0x60)) return false;
    const unsigned char* nt = p + ntOff;
    if (*(const unsigned*)nt != 0x00004550u) return false;
    out->machine = *(const unsigned short*)(nt + 4);
    out->timeDateStamp = *(const unsigned*)(nt + 8);
    out->sizeOfImage = *(const unsigned*)(nt + 0x50);
    out->ok = true;
    return true;
}

// Resolve one exported symbol by name and prove it is the frame the pins describe.
bool ResolveLua(const char* name, unsigned wantRva, const unsigned char* sig, unsigned sigLen,
                void** out) {
    *out = 0;
    HMODULE lua = GetModuleHandleA(kLuaModuleName);
    if (!lua) { Log("GUARD lua module absent"); return false; }
    void* p = (void*)GetProcAddress(lua, name);
    if (!p) { Log("GUARD symbol absent: %s", name); return false; }
    const unsigned rva = (unsigned)(ULONG_PTR)p - g_luaBase;
    if (rva != wantRva) {
        Log("GUARD symbol %s at RVA 0x%05X, want 0x%05X", name, rva, wantRva);
        return false;
    }
    unsigned char got[16];
    if (!ReadBytes((unsigned)(ULONG_PTR)p, got, sigLen)) {
        Log("GUARD symbol %s entry unreadable", name);
        return false;
    }
    for (unsigned i = 0; i < sigLen; ++i) {
        if (got[i] != sig[i]) {
            Log("GUARD symbol %s entry byte %u is 0x%02X, want 0x%02X", name, i, got[i], sig[i]);
            return false;
        }
    }
    *out = p;
    return true;
}

bool ResolveMissionLuaSymbols() {
    void* p[15] = { 0 };
#define RESOLVE_MISSION_API(ix, name, rva, sig) \
    if (!ResolveLua((name), (rva), (sig), sizeof(sig), &p[(ix)])) return false
    RESOLVE_MISSION_API(0, kLuaSetHookName, kRvaLuaSetHook, kSigLuaSetHook);
    RESOLVE_MISSION_API(1, kLuaGetHookName, kRvaLuaGetHook, kSigLuaGetHook);
    RESOLVE_MISSION_API(2, kLuaGetHookMaskName, kRvaLuaGetHookMask, kSigLuaGetHookMask);
    RESOLVE_MISSION_API(3, kLuaGetHookCountName, kRvaLuaGetHookCount, kSigLuaGetHookCount);
    RESOLVE_MISSION_API(4, kLuaGetInfoName, kRvaLuaGetInfo, kSigLuaGetInfo);
    RESOLVE_MISSION_API(5, kLuaRawEqualName, kRvaLuaRawEqual, kSigLuaRawEqual);
    RESOLVE_MISSION_API(6, kLuaPushCClosureName, kRvaLuaPushCClosure, kSigLuaPushCClosure);
    RESOLVE_MISSION_API(7, kLuaPushBooleanName, kRvaLuaPushBoolean, kSigLuaPushBoolean);
    RESOLVE_MISSION_API(8, kLuaSetFieldName, kRvaLuaSetField, kSigLuaSetField);
    RESOLVE_MISSION_API(9, kLuaCallName, kRvaLuaCall, kSigLuaCall);
    RESOLVE_MISSION_API(10, kLuaObjLenName, kRvaLuaObjLen, kSigLuaObjLen);
    RESOLVE_MISSION_API(11, kLuaRawGetIName, kRvaLuaRawGetI, kSigLuaRawGetI);
    RESOLVE_MISSION_API(12, kLuaRawSetIName, kRvaLuaRawSetI, kSigLuaRawSetI);
    RESOLVE_MISSION_API(13, kLuaPushNilName, kRvaLuaPushNil, kSigLuaPushNil);
    RESOLVE_MISSION_API(14, kLuaInsertName, kRvaLuaInsert, kSigLuaInsert);
#undef RESOLVE_MISSION_API
    g_luaSetHook = (PfnLuaSetHook)p[0];
    g_luaGetHook = (PfnLuaGetHook)p[1];
    g_luaGetHookMask = (PfnLuaGetHookInt)p[2];
    g_luaGetHookCount = (PfnLuaGetHookInt)p[3];
    g_luaGetInfo = (PfnLuaGetInfo)p[4];
    g_luaRawEqual = (PfnLuaRawEqual)p[5];
    g_luaPushCClosure = (PfnLuaPushCClosure)p[6];
    g_luaPushBoolean = (PfnLuaPushBoolean)p[7];
    g_luaSetField = (PfnLuaSetField)p[8];
    g_luaCall = (PfnLuaCall)p[9];
    g_luaObjLen = (PfnLuaObjLen)p[10];
    g_luaRawGetI = (PfnLuaRawGetI)p[11];
    g_luaRawSetI = (PfnLuaRawSetI)p[12];
    g_luaPushNil = (PfnLuaPushNil)p[13];
    g_luaInsert = (PfnLuaInsert)p[14];
    return true;
}

// ===========================================================================
// 9. THE HOOK - one IAT slot
// ===========================================================================
typedef bool (__fastcall *PfnStartScript)(void* self);
PfnStartScript g_origStartScript = 0;

// The scratch table this module must NEVER push to satisfy a guard: the write would land in
// it, read back perfectly and be invisible to SCAR. Named here so the reason is unmissable.
const bool kNoScratchTable = true;

// THE PRE-CHECK, in ONE predicate, so the guard that prevents a hard fatal cannot be
// re-spelled differently in two places. `top >= 1 && lua_type(L,-1) == 5` is the invariant
// `PushTableGlobals`, `PopTable` and `SetBoolean` all require; when it fails they call
// `Debug.dll!Fatalf` and the game dies. The `top >= 1` half is not decoration: an EMPTY stack
// makes `lua_type(L,-1)` read the TValue BELOW the stack (`index2adr` computes `top + idx*16`
// with no bound check at all).
bool TopIsTable(int top, int topType) {
    return top >= 1 && topType == kLuaTableType;
}

// Require a non-null base, top at or above it, whole 16-byte TValues and a
// bounded depth before trusting the engine's stack accessor.
bool StackShapeOk(unsigned base, unsigned top, unsigned slotsMax) {
    if (!base || !top || top < base) return false;
    const unsigned bytes = top - base;
    if (bytes % kTValueBytes) return false;
    return (bytes / kTValueBytes) <= slotsMax;
}

// Is the TValue the engine's next push would land on committed WRITABLE memory? This is the
// only thing standing between the module and a wild write inside the mission's own state: the
// state's `top` field is a pointer the module read, not one it derived, so the 16 bytes it
// points at are measured before anything is pushed onto them.
bool TopCellWritable(unsigned top) {
    if (!top) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)top, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY))) return false;
    return ((const unsigned char*)top + kTValueBytes) <=
           ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

bool StackCellsWritable(unsigned top, unsigned count) {
    if (!top || count == 0u || count > 16u ||
        top > 0xFFFFFFFFu - count * kTValueBytes) return false;
    for (unsigned i = 0u; i < count; ++i)
        if (!TopCellWritable(top + i * kTValueBytes)) return false;
    return true;
}

// Pop one value relative to the current top and account for this bracket.
void PopOwn(void* L) {
    g_luaSetTop(L, -2);
    ++g_stackPops;
}

// Pop one value relative to the current top; row declarations have their own
// push/pop accounting, separate from the host-only bracket.
void PopRow(void* L) {
    g_luaSetTop(L, -2);
    ++g_rowPops;
}

// THE READBACK CLASSIFIER, pure: the four outcomes by name, in ONE place.
const char* ClassifyReadback(int readType, int readBoolean) {
    if (readType == kLuaTableType || readType == 6 || readType == 7) return kOutRefusedByType;
    if (readType == kLuaTypeNil || readType == kLuaTypeNone) return kOutNotLanded;
    if (readType == kLuaTypeBoolean && readBoolean) return kOutWritten;
    return kOutMismatch;
}

// The pinned site predicate, pure: the ONE call site's own bytes.
bool SiteBytesOk(const unsigned char* got, unsigned len) {
    if (!got || len < sizeof(kSiteBytes)) return false;
    for (unsigned i = 0; i < sizeof(kSiteBytes); ++i) if (got[i] != kSiteBytes[i]) return false;
    return true;
}

// SimEngine's exported StartScript begins with this verified 8-byte SEH prologue.
bool StartScriptBytesOk(const unsigned char* got, unsigned len) {
    if (!got || len < sizeof(kSimStartScriptBytes)) return false;
    for (unsigned i = 0; i < sizeof(kSimStartScriptBytes); ++i)
        if (got[i] != kSimStartScriptBytes[i]) return false;
    return true;
}

// The slot's value predicate, pure: the loader must have written the imported function's
// own address - `SimEngine.base + 0x3FA50`.
bool SlotValueOk(unsigned simBase, unsigned value) {
    return simBase != 0u && value == simBase + kSimStartScriptRva;
}

// The write, as ONE function so the sequence cannot be reordered by accident. Returns the
// number of engine calls made (3 on the full sequence, 0 when nothing was called), and the
// counter counts THE CALLS, not the invocations, so the record's `setter_calls=3` is a fact
// about the engine rather than a literal in a format string. THE PRECONDITION IS NOT OPTIONAL:
// all three functions begin with `lua_type(L,-1)==5` and reach `Debug.dll!Fatalf` without it,
// and the caller has already made that invariant true (see the hook body).
int CallSetter(void* lc) {
    g_pushTableGlobals(lc);                                   // push LUA_GLOBALSINDEX
    g_lcSetBool(lc, kGlobalName, kGlobalValue);                // SetBoolean(name, value)
    g_popTable(lc);                                           // pop it again
    g_setterCalls += 3;
    return 3;
}

// ===========================================================================
// 9b. THE PER-ROW PUBLICATION - the second bracket
// ===========================================================================

// The parsed per-slot kind decides AI publication: AI_RANDOM and AI_CUSTOM
// are AI kinds; OPEN, HUMAN and SOLO are not.
bool KindHoldsAi(int kind) {
    return kind == kKindCustom || kind == kKindRandom;
}

// THE NAME PARSER, pure: `SURVIVE_ROW_DECL_<n>` / `SURVIVE_ROW_AI_<n>` -> (row, which).
// The suffix is ONE decimal digit and the length test is EXACT, so a name that merely starts
// like one of ours is not one of ours (`SURVIVE_ROW_DECL_11` is row 11, not row 1).
bool RowGlobalName(const char* name, unsigned* rowOut, int* whichOut) {
    if (!name || !rowOut || !whichOut) return false;
    const char* prefix = 0;
    int which = 0;
    const unsigned lenDecl = (unsigned)lstrlenA(kRowDeclPrefix);
    const unsigned lenAi   = (unsigned)lstrlenA(kRowAiPrefix);
    if (_strnicmp(name, kRowDeclPrefix, (int)lenDecl) == 0 && name[lenDecl] != '\0' &&
        name[lenDecl + 1u] == '\0') {
        prefix = kRowDeclPrefix; which = 0;
    } else if (_strnicmp(name, kRowAiPrefix, (int)lenAi) == 0 && name[lenAi] != '\0' &&
               name[lenAi + 1u] == '\0') {
        prefix = kRowAiPrefix; which = 1;
    } else {
        return false;
    }
    const char digit = name[lstrlenA(prefix)];
    if (digit < '1' || digit > '9') return false;             // no row 0: world players are 1-based
    *rowOut = (unsigned)(digit - '0');
    *whichOut = which;
    return true;
}

// THE ROW BRACKET, as ONE function so the sequence cannot be reordered by accident: the SAME
// three engine functions the boolean uses, in the SAME order, over the SAME globals table -
// and it is NOT gated on `DecideWrite`, because the whole point is the MIXED composition the
// boolean cannot describe.
//
// IT RETURNS TWO COUNTS, and they are different facts: `*engineOut` is the number of ENGINE
// CALLS of the bracket (one `PushTableGlobals`, one `LCSetBool` per published global, one
// `PopTable` - so 3 for a single declared row and 6 for two), and `*boolOut` is the number of
// `LCSetBool` calls alone (2 per declared row). The boolean bracket reports `setter_calls=3`
// for the same reason: a call is a call, whatever function it reaches.
//
// THE PRECONDITION IS NOT OPTIONAL: all three engine functions begin with `lua_type(L,-1)==5`
// and reach `Debug.dll!Fatalf` without it, so this function CREATES that invariant with the
// engine's own unguarded primitive and requires its own push to have landed
// (`row_decl_push_not_table`) before any guarded call.
//
// THE VALUE IS READ BACK, ONE GLOBAL AT A TIME, through `lua_getfield(L, LUA_GLOBALSINDEX, ...)`
// - the same table the mission's script reads - and the stack is put back by COUNTED RELATIVE
// POPS, then restored to the entry depth the hook body's shape guard validated. `published`
// counts the globals whose readback found the value this function wrote, so a write that landed
// nowhere (the INERT WRITE shape) cannot pass as a publication.
unsigned CallRowDecls(void* lc, void* L, unsigned savedTop, unsigned* pushedOut,
                      unsigned* publishedOut, unsigned* boolOut) {
    if (pushedOut) *pushedOut = 0u;
    if (publishedOut) *publishedOut = 0u;
    if (boolOut) *boolOut = 0u;
    unsigned pushes = 0u, pops = 0u, published = 0u, calls = 0u, bools = 0u;

    // GUARD-BEGIN row_decl_push_not_table
    g_luaPushValue(L, kLuaGlobalsIndex);
    ++pushes;
    const int pushedTop = g_luaGetTop(L);
    const int pushedType = (pushedTop >= 1) ? g_luaType(L, -1) : kLuaTypeNone;
    if (!TopIsTable(pushedTop, pushedType)) {
        char d[192];
        wsprintfA(d, "state=0x%08X top=%d type=%d want_type=%d pushed=%u",
                  (unsigned)(ULONG_PTR)L, pushedTop, pushedType, kLuaTableType, pushes);
        g_luaSetTop(L, (int)savedTop);
        Refuse(kRefRowPushNotTable, d);
        ++g_rowRefusals;
        return 0u;
    }
    if (pushedOut) *pushedOut = 1u;
    ++g_rowOwnPush;
    ++g_rowRuns;
    // GUARD-END row_decl_push_not_table

    g_pushTableGlobals(lc); ++calls;
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        const unsigned row = c + kRowWorldPlayerBase;   // the 1-BASED WORLD PLAYER, the member's index
        if (!g_kind[c].saw || !g_kind[c].parsed) continue;   // NOT SEEN OR NOT PARSED -> NOTHING
        char name[32];
        wsprintfA(name, "%s%u", kRowDeclPrefix, row);
        g_lcSetBool(lc, name, kRowDeclValue); ++calls; ++bools;
        g_luaGetField(L, kLuaGlobalsIndex, name); ++pushes;
        const int t1 = g_luaType(L, -1);
        const int v1 = g_luaToBoolean(L, -1);
        if (t1 == kLuaTypeBoolean && v1) ++published;
        PopRow(L); ++pops;
        wsprintfA(name, "%s%u", kRowAiPrefix, row);
        g_lcSetBool(lc, name, KindHoldsAi(g_kind[c].kind) ? kRowAiValue : 0); ++calls; ++bools;
        g_luaGetField(L, kLuaGlobalsIndex, name); ++pushes;
        const int t2 = g_luaType(L, -1);
        const int v2 = g_luaToBoolean(L, -1);
        if (t2 == kLuaTypeBoolean && (v2 != 0) == KindHoldsAi(g_kind[c].kind)) ++published;
        PopRow(L); ++pops;
    }
    g_popTable(lc); ++calls;
    g_luaSetTop(L, (int)savedTop);                 // the depth the hook body validated
    g_rowDeclCalls += calls;
    g_rowDeclBools += bools;
    // THE BRACKET'S OWN PAIR, and the two halves mean different things - which is why they
    // are counted where they happen and not derived from one another: `g_rowPushes` counts
    // the values the bracket PUT on the mission's stack (its own invariant push plus the
    // readback `lua_getfield` per published global, the `pushes` tally) and `g_rowPops`
    // counts the values `PopRow` took back off (the `pops` tally). The depth is restored
    // ABSOLUTELY at the end from the value the hook body's shape guard validated, so the
    // net is zero on every path; the pair is a DIFFERENT one from the boolean bracket's
    // `g_stackPushes`/`g_stackPops`, so neither of those records changes.
    g_rowPushes += pushes + pops;
    if (publishedOut) *publishedOut = published;
    if (boolOut) *boolOut = bools;
    return calls;
}

// THE PUBLICATION, as ONE call site so the hook body reads the same in both worlds: it runs
// `CallRowDecls` (which creates its own invariant, requires its own push to have landed and
// puts the depth back), counts what landed, and logs one line either way. The decision to call
// it is NOT `DecideWrite`: every path that reached a validated `lua_State` publishes the rows
// it could classify, which is what makes a mixed composition visible to the mission. A row
// whose key was absent (`saw=0`) or unreadable (`parsed=0`) is published by NEITHER call, and
// the log says which by printing the parser's own source tokens.
void PublishRows(void* lc, void* L, unsigned savedTop) {
    unsigned ownPush = 0u, published = 0u, bools = 0u;
    const unsigned calls = CallRowDecls(lc, L, savedTop, &ownPush, &published, &bools);
    g_rowDeclLanded += published;
    Log("ROWDECL setter_calls=%u engine_calls=%u own_push=%u published=%u rows=%u "
        "ai1=%s(%s) ai2=%s(%s)",
        bools, calls, ownPush, published, kCompanionRows,
        KindToken(g_kind[0].kind), g_kind[0].src,
        KindToken(g_kind[1].kind), g_kind[1].src);
    if (calls == 0u) {
        Log("ROWDECLNOTHING state=0x%08X own_push=%u - no row was declared, so the mission's own "
            "table and its hostOnly fallback are untouched", (unsigned)(ULONG_PTR)L, ownPush);
    }
    Log("HOOKDONE rows_published=%u row_calls=%u row_bools=%u row_own_push=%u "
        "order=write_before_original=1", published, calls, bools, ownPush);
}

bool HeroTokenSafeForPayload(const char* token) {
    if (!token || !token[0]) return false;
    unsigned n = 0u;
    for (; n < 32u && token[n]; ++n) {
        const unsigned char c = (unsigned char)token[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return n > 0u && n < 32u;
}

bool BuildCustomLoadoutPayload(const LssSessionStateV1* snapshot, unsigned companion,
                               char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!MissionSnapshotShapeValid(snapshot) || companion >= kCompanionRows) return false;
    const LssSessionSlotV1* slot = &snapshot->slots[companion];
    if (slot->kind != LSS_SLOT_AI_CUSTOM) return true; // empty publication clears old state
    const unsigned required = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                              LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    if (slot->fields != required || slot->level < 1u || slot->level > 20u ||
        slot->gear_count > 7u || !HeroTokenSafeForPayload(slot->hero)) return false;

    int n = _snprintf(out, cap, "v1|%u|%u|%u|%s|%u|%u|",
                      snapshot->generation, snapshot->freeze_generation,
                      companion + kRowWorldPlayerBase, slot->hero, slot->level,
                      slot->gear_count);
    if (n < 0 || (unsigned)n >= cap) { out[0] = '\0'; return false; }
    unsigned used = (unsigned)n;
    for (unsigned i = 0u; i < slot->gear_count; ++i) {
        n = _snprintf(out + used, cap - used, "%s%u", i ? "," : "", slot->gear[i]);
        if (n < 0 || (unsigned)n >= cap - used) { out[0] = '\0'; return false; }
        used += (unsigned)n;
    }
    return used < cap && out[used] == '\0' && used < kCustomLoadoutMax;
}

bool BuildHostLoadoutPayload(const LssSessionStateV1* session,
                             const LssFrozenHostProfileV1* host, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!MissionSnapshotShapeValid(session) || !host ||
        host->abi_version != LSS_FROZEN_HOST_PROFILE_ABI_V1 || host->struct_size != sizeof(*host) ||
        host->generation != session->generation || host->freeze_generation != session->freeze_generation ||
        host->global_mode != session->global_mode || host->target != LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1 ||
        host->hero_id >= lss::kHeroCount || host->profile_present > 1u || host->has_cells > 1u) return false;
    if (!host->profile_present) return host->level == 0u && host->gear_count == 0u;
    const char* hero = lss::HeroToken(host->hero_id);
    if (!HeroTokenSafeForPayload(hero) || host->level < 1u || host->level > 20u ||
        host->gear_count > LSS_FROZEN_HOST_GEAR_MAX) return false;
    int n = _snprintf(out, cap, "h1|%u|%u|%u|%s|%u|%u|", host->generation,
                      host->freeze_generation, host->global_mode, hero, host->level, host->gear_count);
    if (n < 0 || (unsigned)n >= cap) { out[0] = '\0'; return false; }
    unsigned used = (unsigned)n;
    for (unsigned i = 0u; i < host->gear_count; ++i) {
        n = _snprintf(out + used, cap - used, "%s%u", i ? "," : "", host->gear[i]);
        if (n < 0 || (unsigned)n >= cap - used) { out[0] = '\0'; return false; }
        used += (unsigned)n;
    }
    return used < cap && out[used] == '\0' && used < kCustomLoadoutMax;
}

// A bad entry never invalidates its neighbours. A bank does not identify a
// player: only the later SCAR consumer can join a page to the actual clone.
bool BuildHostBankPayload(const LssSessionStateV1* session,
                          const LssFrozenHostProfileBankV1* bank, unsigned hero,
                          char* out, unsigned cap) {
    if (!out || !cap) return false;
    out[0] = '\0';
    if (!MissionSnapshotShapeValid(session) || !bank || hero >= lss::kHeroCount ||
        bank->abi_version != LSS_FROZEN_HOST_BANK_ABI_V1 || bank->struct_size != sizeof(*bank) ||
        bank->generation != session->generation || bank->freeze_generation != session->freeze_generation ||
        bank->global_mode != session->global_mode) return false;
    const int mode = LssFrozenHostBankModeIndexV1(session->global_mode);
    if (mode < 0) return false;
    const LssFrozenHostProfileEntryV1& entry = bank->profiles[mode][hero];
    const LssFrozenHostProfileV1& profile = entry.profile;
    if (entry.state != LSS_FROZEN_HOST_ENTRY_VALID || entry.origin != lss::CONFIG_ORIGIN_VALID ||
        profile.hero_id != hero || profile.profile_present != 1u ||
        profile.configuration_revision != bank->configuration_revision) return false;
    return BuildHostLoadoutPayload(session, &profile, out, cap) && out[0] != '\0';
}


const unsigned kRandomPaintMax = 640u;
void RandomPaintGlobalName(unsigned companion, unsigned hero, char* out) {
    wsprintfA(out, "LSS_RandomPaintV1_%u_%u", companion + kRowWorldPlayerBase, hero);
}
bool BuildRandomPaintPayload(const LssSessionStateV1* snapshot, unsigned companion,
                             unsigned hero, char* out, unsigned cap) {
    if (!snapshot || !out || cap < kRandomPaintMax || companion >= kCompanionRows ||
        hero >= LSS_FROZEN_RANDOM_HERO_COUNT) return false;
    out[0] = '\0';
    if (snapshot->slots[companion].kind != LSS_SLOT_AI_RANDOM) return true;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    LssQueryFrozenRandomPaintV1Fn query = provider.available() ?
        provider.providers().query_frozen_random_paint : 0;
#else
    HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    LssQueryFrozenRandomPaintV1Fn query = provider ? (LssQueryFrozenRandomPaintV1Fn)
        GetProcAddress(provider, "LssQueryFrozenRandomPaintV1") : 0;
#endif
    if (!query) {
        Log("RANDOM_PAINT_PUBLISH slot=%u hero=%u outcome=provider_unavailable", companion + kRowWorldPlayerBase, hero);
        return true;
    }
    LssFrozenRandomPaintV1 paint = {};
    if (!query(companion + kRowWorldPlayerBase, hero, &paint, sizeof(paint)) ||
        paint.abi_version != LSS_FROZEN_RANDOM_PAINT_ABI_V1 || paint.struct_size != sizeof(paint) ||
        paint.generation != snapshot->generation || paint.freeze_generation != snapshot->freeze_generation ||
        paint.world_slot != companion + kRowWorldPlayerBase || paint.hero_index != hero || paint.valid > 1u) {
        Log("RANDOM_PAINT_PUBLISH slot=%u hero=%u outcome=frozen_query_refused", companion + kRowWorldPlayerBase, hero);
        return true;
    }
    if (!paint.valid) return true;
    if (paint.race >= 0xFFu || paint.ordinal > 0x10000u || paint.definition > 0x10000u ||
        !LssFrozenAiPaintKeySafeV1(paint.chapter_key)) {
        Log("RANDOM_PAINT_PUBLISH slot=%u hero=%u outcome=invalid_candidate", companion + kRowWorldPlayerBase, hero);
        return true;
    }
    char hex[2u * LSS_FROZEN_AI_PAINT_KEY_CAP];
    static const char digits[] = "0123456789ABCDEF";
    unsigned bytes = 0u;
    while (paint.chapter_key[bytes]) {
        const unsigned char ch = (unsigned char)paint.chapter_key[bytes];
        hex[2u * bytes] = digits[ch >> 4]; hex[2u * bytes + 1u] = digits[ch & 15u]; ++bytes;
    }
    hex[2u * bytes] = '\0';
    const int n = _snprintf(out, cap, "r1|%u|%u|%u|%u|%u|%u|%u|%s",
        paint.generation, paint.freeze_generation, paint.world_slot, paint.hero_index,
        paint.race, paint.ordinal, paint.definition, hex);
    return n > 0 && (unsigned)n < cap;
}

bool BuildCustomPaintPayload(const LssSessionStateV1* snapshot, unsigned companion,
                             char* out, unsigned cap) {
    if (!out || !cap) return false;
    out[0] = '\0';
    if (!MissionSnapshotShapeValid(snapshot) || companion >= kCompanionRows) return false;
    const LssSessionSlotV1* slot = &snapshot->slots[companion];
    if (slot->kind != LSS_SLOT_AI_CUSTOM) return true;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease provider;
    LssQueryFrozenAiPaintV1Fn query = provider.available() ?
        provider.providers().query_frozen_ai_paint : 0;
#else
    HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    LssQueryFrozenAiPaintV1Fn query = provider ? (LssQueryFrozenAiPaintV1Fn)
        GetProcAddress(provider, "LssQueryFrozenAiPaintV1") : 0;
#endif
    if (!query) return false;
    LssFrozenAiPaintV1 paint = {};
    if (!query(companion + kRowWorldPlayerBase, &paint, sizeof(paint)) ||
        paint.abi_version != LSS_FROZEN_AI_PAINT_ABI_V1 || paint.struct_size != sizeof(paint) ||
        paint.generation != snapshot->generation || paint.freeze_generation != snapshot->freeze_generation ||
        paint.world_slot != companion + kRowWorldPlayerBase || paint.kind != LSS_SLOT_AI_CUSTOM ||
        paint.has_paint > 1u || memcmp(paint.hero, slot->hero, sizeof(paint.hero)) != 0) return false;
    if (!LssArmyPainterPaletteValid(paint.palette)) return false;
    if (!paint.has_paint) return paint.chapter_key[0] == '\0' && !paint.palette.present;
    if (paint.race >= 0xFFu || paint.ordinal > 0x10000u || paint.definition > 0x10000u ||
        !HeroTokenSafeForPayload(paint.hero) || !LssFrozenAiPaintKeySafeV1(paint.chapter_key)) return false;
    return lss::dow2::EncodeCustomPaint(paint, out, cap);
}

bool CurrentStackMatches(void* L, unsigned expectedTop, unsigned* topRawOut) {
    if (topRawOut) *topRawOut = 0u;
    if (!L || !g_luaGetTop || !g_luaType || !g_luaSetTop) return false;
    unsigned topRaw = 0u, baseRaw = 0u;
    if (!ReadU32((unsigned)(ULONG_PTR)L + kStateTopOff, &topRaw) ||
        !ReadU32((unsigned)(ULONG_PTR)L + kStateBaseOff, &baseRaw) ||
        !StackShapeOk(baseRaw, topRaw, kStackSlotsMax)) return false;
    const int top = g_luaGetTop(L);
    if (top < 0 || (unsigned)top != (topRaw - baseRaw) / kTValueBytes ||
        (unsigned)top != expectedTop || !StackCellsWritable(topRaw, 4u)) return false;
    if (topRawOut) *topRawOut = topRaw;
    return true;
}

bool ReadGlobalStringAtTop(void* L, const char* name, unsigned expectedTop,
                           const char* expected, unsigned expectedLen,
                           unsigned maximumLen = kCustomLoadoutMax,
                           char* copied = 0, unsigned copiedCap = 0u) {
    if (copied && copiedCap) copied[0] = '\0';
    if (!L || !name || (!expected && (!copied || !copiedCap)) || !g_luaGetField || !g_luaType || !g_luaToLString ||
        !g_luaSetTop || !CurrentStackMatches(L, expectedTop, 0)) return false;
    g_luaGetField(L, kLuaGlobalsIndex, name);
    const int type = g_luaType(L, -1);
    unsigned len = 0u;
    const char* value = (type == kLuaTypeString) ? g_luaToLString(L, -1, &len) : 0;
    bool matches = value && (!expected || len == expectedLen) && len <= maximumLen &&
                   (!copied || len < copiedCap) &&
                   (!len || PageCovers((unsigned)(ULONG_PTR)value, len));
    if (matches && expected) {
        for (unsigned i = 0u; i < len; ++i) {
            if (value[i] != expected[i]) { matches = false; break; }
        }
    }
    if (matches && copied) {
        for (unsigned i = 0u; i < len; ++i) {
            const unsigned char byte = (unsigned char)value[i];
            if (byte < 0x20u || byte > 0x7Eu) { matches = false; break; }
        }
    }
    if (matches && copied) { memcpy(copied, value, len); copied[len] = '\0'; }
    g_luaSetTop(L, (int)expectedTop);
    const int restored = g_luaGetTop(L);
    return matches && restored >= 0 && (unsigned)restored == expectedTop;
}

bool ReadLuaErrorAtTop(void* L, unsigned expectedTop, char* out, unsigned cap,
                       int* errorTypeOut) {
    if (out && cap) out[0] = '\0';
    if (errorTypeOut) *errorTypeOut = kLuaTypeNone;
    if (!out || cap < 2u || !CurrentStackMatches(L, expectedTop, 0) ||
        !g_luaToLString) return false;
    const int type = g_luaType(L, -1);
    if (errorTypeOut) *errorTypeOut = type;
    if (type != kLuaTypeString) return false;
    unsigned len = 0u;
    const char* value = g_luaToLString(L, -1, &len);
    if (!value || len >= cap ||
        (len && !PageCovers((unsigned)(ULONG_PTR)value, len))) return false;
    const unsigned copy = (len < cap - 1u) ? len : cap - 1u;
    for (unsigned i = 0u; i < copy; ++i) {
        const unsigned char c = (unsigned char)value[i];
        out[i] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : '?';
    }
    out[copy] = '\0';
    return true;
}

bool EnsureLoadoutReportModuleReference() {
    if (g_loadoutReportModuleRetained && g_loadoutReportModuleReference) return true;
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCSTR)(void*)&ReportConfiguredLoadoutV1, &self) || !self) {
        Log("LUA_REPORT_MODULE outcome=refused reason=self_reference_unavailable err=%lu",
            (unsigned long)GetLastError());
        return false;
    }
    // This single ordinary module reference is intentionally kept until process exit. It is
    // acquired once, never once per mission, so a Lua closure cannot outlive this callback.
    g_loadoutReportModuleReference = self;
    g_loadoutReportModuleRetained = true;
    Log("LUA_REPORT_MODULE retained=1 module=0x%08X lifetime=process",
        (unsigned)(ULONG_PTR)self);
    return true;
}

bool CopyLoadoutReportString(void* L, int index, char* out, unsigned cap,
                             unsigned* lengthOut) {
    if (lengthOut) *lengthOut = 0u;
    if (!out || cap < 2u || !g_luaType || !g_luaToLString ||
        g_luaType(L, index) != kLuaTypeString) return false;
    unsigned len = 0u;
    const char* value = g_luaToLString(L, index, &len);
    if (!value || len == 0u || len > kConfiguredLoadoutReportLineMax || len >= cap ||
        !PageCovers((unsigned)(ULONG_PTR)value, len)) return false;
    for (unsigned i = 0u; i < len; ++i) {
        const unsigned char c = (unsigned char)value[i];
        if (c < 0x20u || c > 0x7Eu) return false;
        out[i] = value[i];
    }
    out[len] = '\0';
    if (lengthOut) *lengthOut = len;
    return true;
}

void RestoreReportStack(void* L, unsigned entryTop, const char* context) {
    int top = g_luaGetTop ? g_luaGetTop(L) : -1;
    if (top < 0 || (unsigned)top != entryTop) {
        if (g_luaSetTop) g_luaSetTop(L, (int)entryTop);
        top = g_luaGetTop ? g_luaGetTop(L) : -1;
    }
    Log("LUA_REPORT_STACK context=%s expected=%u after=%d restored=%u",
        context ? context : "unknown", entryTop, top,
        top >= 0 && (unsigned)top == entryTop ? 1u : 0u);
}


// Optional diagnostic only. The caller has already validated the unchanged five report fields.
void LogConfiguredPaintResultV1(void* L, unsigned slot) {
    if (slot < kRowWorldPlayerBase || slot >= kRowWorldPlayerBase + kCompanionRows ||
        g_activeSession.slots[slot - kRowWorldPlayerBase].kind != LSS_SLOT_AI_CUSTOM) return;
    const unsigned companion = slot - kRowWorldPlayerBase;
    const char* hero = g_activeSession.slots[companion].hero;
    char expected[kCustomPaintMax] = { 0 };
    char diagnostic[kCustomPaintDiagnosticMax] = { 0 };
    char* fields[13] = { 0 };
    const bool expectedValid = BuildCustomPaintPayload(&g_activeSession, companion, expected, sizeof(expected));
    const char* reason = "diagnostic_getter_unavailable";
    do {
        if (!g_luaGetField || !g_luaPushNil || !g_luaSetField ||
            !CurrentStackMatches(L, 5u, 0)) break;
        const bool copied = ReadGlobalStringAtTop(L, kCustomPaintResultName[companion],
            5u, 0, 0u, kCustomPaintDiagnosticMax - 1u, diagnostic, sizeof(diagnostic));
        // Consume even an invalid/missing field. A later report cannot reuse this squad/result.
        g_luaPushNil(L);
        g_luaSetField(L, kLuaGlobalsIndex, kCustomPaintResultName[companion]);
        if (!CurrentStackMatches(L, 5u, 0)) {
            if (g_luaSetTop) g_luaSetTop(L, 5);
            reason = "diagnostic_stack_restore"; break;
        }
        if (!expectedValid) { reason = "expected_payload_unavailable"; break; }
        if (!ReadGlobalStringAtTop(L, kCustomPaintName[companion], 5u, expected,
                                  (unsigned)lstrlenA(expected), kCustomPaintMax)) {
            reason = "current_paint_payload_mismatch"; break;
        }
        if (!copied || !diagnostic[0]) { reason = "diagnostic_missing_or_invalid"; break; }
        // r1 has thirteen bounded atoms; the remaining suffix is the exact existing p1 payload.
        char* cursor = diagnostic;
        bool shape = true;
        static const unsigned caps[13] = { 2u, 10u, 10u, 32u, 7u, 32u, 64u,
                                           16u, 16u, 16u, 256u, 96u, 96u };
        for (unsigned i = 0u; i < 13u; ++i) {
            fields[i] = cursor;
            char* separator = strchr(cursor, '|');
            if (!separator) { shape = false; break; }
            *separator = '\0';
            const unsigned length = (unsigned)(separator - cursor);
            if (!length || length > caps[i]) { shape = false; break; }
            for (unsigned j = 0u; j < length; ++j)
                if ((unsigned char)cursor[j] < 0x20u || (unsigned char)cursor[j] > 0x7Eu)
                    shape = false;
            cursor = separator + 1;
        }
        if (!shape || strcmp(fields[0], "r1") != 0) { reason = "diagnostic_shape"; break; }
        if (strcmp(cursor, expected) != 0) { reason = "diagnostic_paint_payload_mismatch"; break; }
        if (fields[2][0] != (char)('0' + slot) || fields[2][1]) {
            reason = "diagnostic_actual_slot_mismatch"; break;
        }
        unsigned attempt = 0u;
        for (const char* p = fields[1]; *p; ++p) {
            if (*p < '0' || *p > '9' || attempt > (0xFFFFFFFFu - (unsigned)(*p - '0')) / 10u) {
                shape = false; break;
            }
            attempt = attempt * 10u + (unsigned)(*p - '0');
        }
        if (!shape || !attempt || attempt <= g_paintReportAttempt[companion]) {
            reason = "diagnostic_attempt_stale_or_invalid"; break;
        }
        const bool called0 = strcmp(fields[4], "0") == 0;
        const bool called1 = strcmp(fields[4], "1") == 0;
        const bool calledUnknown = strcmp(fields[4], "unknown") == 0;
        const bool returned = strcmp(fields[5], "native_call_returned") == 0;
        const bool callError = strcmp(fields[5], "native_call_error") == 0;
        const bool noCall = strcmp(fields[5], "native_default") == 0 || strcmp(fields[5], "refused") == 0;
        const bool receiverError = strcmp(fields[5], "receiver_error") == 0;
        if ((!called0 && !called1 && !calledUnknown) ||
            (!returned && !callError && !noCall && !receiverError) ||
            ((returned || callError) && (!called1 || strcmp(fields[12], "nil") == 0 ||
                                       strcmp(fields[12], "unknown") == 0)) || (noCall && !called0)) {
            reason = "diagnostic_outcome_inconsistent"; break;
        }
        g_paintReportAttempt[companion] = attempt;
        Log("NATIVE_PAINT_RESULT collection=PASS slot=%u generation=%u freeze_generation=%u hero=%s "
            "attempt=%u stage=%s called=%s outcome=%s reason=%s unit_type=%s data_type=%s squad_type=%s "
            "actual_sbp=%s actual_sgroup=%s actual_squad=%s payload=%s",
            slot, g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, hero,
            attempt, fields[3], fields[4], fields[5], fields[6], fields[7], fields[8], fields[9],
            fields[10], fields[11], fields[12], expected[0] ? expected : "(native_default)");
        return; // collection PASS is never a rendering verdict
    } while (false);
    Log("NATIVE_PAINT_RESULT collection=UNKNOWN slot=%u generation=%u freeze_generation=%u hero=%s "
        "called=unknown outcome=unknown reason=%s payload=%s",
        slot, g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, hero, reason,
        expectedValid ? (expected[0] ? expected : "(native_default)") : "(unavailable)");
}

int __stdcall ReportConfiguredLoadoutV1(void* L) {
    // This guard is deliberately all native metadata and Win32 only. A stale closure, an
    // uninstalled module, or a foreign-thread call returns before touching the Lua API.
    const DWORD currentThread = GetCurrentThreadId();
    if (!L || InterlockedCompareExchange(&g_loadoutReportStopped, 0, 0) != 0 ||
        InterlockedCompareExchange(&g_loadoutReportRegistered, 0, 0) == 0 ||
        !g_sessionOwnerBound || L != g_loadoutReportOwnerState ||
        L != g_sessionOwnerState || g_sessionOwnerGeneration != g_loadoutReportGeneration ||
        g_sessionOwnerFreezeGeneration != g_loadoutReportFreezeGeneration ||
        g_activeSession.generation != g_loadoutReportGeneration ||
        g_activeSession.freeze_generation != g_loadoutReportFreezeGeneration ||
        !g_customPayloadReady || !g_loadoutReportThreadId ||
        currentThread != g_loadoutReportThreadId) return 0;
    if (!g_luaGetTop || !g_luaType || !g_luaToLString || !g_luaSetTop ||
        !g_luaPushNil || !g_luaSetField) return 0;

    const int top = g_luaGetTop(L);
    if (top < 0 || top != 5 || !CurrentStackMatches(L, 5u, 0)) {
        Log("NATIVE_REPORT_REFUSED reason=argument_stack_shape top=%d generation=%u "
            "freeze_generation=%u", top, g_loadoutReportGeneration,
            g_loadoutReportFreezeGeneration);
        return 0;
    }

    char slotText[8], stock[kConfiguredLoadoutReportLineMax + 1u];
    char requested[kConfiguredLoadoutReportLineMax + 1u];
    char equipped[kConfiguredLoadoutReportLineMax + 1u];
    char baseline[kConfiguredLoadoutReportLineMax + 1u];
    unsigned slotLength = 0u, stockLength = 0u, requestedLength = 0u;
    unsigned equippedLength = 0u, baselineLength = 0u;
    if (!CopyLoadoutReportString(L, 1, slotText, sizeof(slotText), &slotLength) ||
        slotLength != 1u || slotText[0] < '1' || slotText[0] > '3') {
        Log("NATIVE_REPORT_REFUSED reason=slot_not_decimal_1_to_3 generation=%u "
            "freeze_generation=%u", g_loadoutReportGeneration,
            g_loadoutReportFreezeGeneration);
        RestoreReportStack(L, 5u, "slot_invalid");
        return 0;
    }
    const unsigned slot = (unsigned)(slotText[0] - '0');
    if (!CopyLoadoutReportString(L, 2, stock, sizeof(stock), &stockLength) ||
        !CopyLoadoutReportString(L, 3, requested, sizeof(requested), &requestedLength) ||
        !CopyLoadoutReportString(L, 4, equipped, sizeof(equipped), &equippedLength) ||
        !CopyLoadoutReportString(L, 5, baseline, sizeof(baseline), &baselineLength)) {
        Log("NATIVE_REPORT_REFUSED reason=report_argument_not_bounded_ascii_string slot=%u "
            "generation=%u freeze_generation=%u", slot, g_loadoutReportGeneration,
            g_loadoutReportFreezeGeneration);
        RestoreReportStack(L, 5u, "report_argument_invalid");
        return 0;
    }
    const char* baselineCompare = 0;
    if (slot == 1u) {
        static const char kBaselineAvailablePrefix[] =
            "SURVIVE_LOADOUT_BASELINE slot=1 state=available equipped=";
        static const char kBaselineUnavailablePrefix[] =
            "SURVIVE_LOADOUT_BASELINE slot=1 state=unavailable_";
        char* compareAt = 0;
        for (char* scan = baseline; (scan = strstr(scan, " compare=")) != 0; ++scan)
            compareAt = scan;
        const bool available = strncmp(baseline, kBaselineAvailablePrefix,
                                       sizeof(kBaselineAvailablePrefix) - 1u) == 0;
        const bool unavailable = strncmp(baseline, kBaselineUnavailablePrefix,
                                         sizeof(kBaselineUnavailablePrefix) - 1u) == 0;
        if (!compareAt || (available == unavailable)) {
            Log("NATIVE_REPORT_REFUSED reason=human_baseline_shape_invalid generation=%u "
                "freeze_generation=%u", g_loadoutReportGeneration,
                g_loadoutReportFreezeGeneration);
            RestoreReportStack(L, 5u, "baseline_invalid");
            return 0;
        }
        if (unavailable) {
            const char* reason = baseline + sizeof(kBaselineUnavailablePrefix) - 1u;
            const unsigned reasonLength = (unsigned)(compareAt - reason);
            static const char* const kHumanBaselineReasons[] = {
                "unit_unavailable", "sgroup_unavailable", "spawned_squad_unavailable",
                "count_out_of_range", "item_invalid_or_over_bound", "item_not_printable_ascii",
                "items_over_bound", "line_over_bound", "native_query_error",
                "slot_query_error", "capture_missing"
            };
            bool reasonKnown = false;
            for (unsigned i = 0u; i < sizeof(kHumanBaselineReasons) / sizeof(kHumanBaselineReasons[0]); ++i) {
                if (strlen(kHumanBaselineReasons[i]) == reasonLength &&
                    strncmp(reason, kHumanBaselineReasons[i], reasonLength) == 0) {
                    reasonKnown = true;
                    break;
                }
            }
            if (!reasonKnown) {
                Log("NATIVE_REPORT_REFUSED reason=human_baseline_reason_invalid generation=%u "
                    "freeze_generation=%u", g_loadoutReportGeneration,
                    g_loadoutReportFreezeGeneration);
                RestoreReportStack(L, 5u, "baseline_reason_invalid");
                return 0;
            }
        } else {
            const char* countText = baseline + sizeof(kBaselineAvailablePrefix) - 1u;
            const char* p = countText;
            unsigned parsedCount = 0u;
            while (*p >= '0' && *p <= '9') {
                parsedCount = parsedCount * 10u + (unsigned)(*p - '0');
                ++p;
                if (parsedCount > 7u) break;
            }
            if (p == countText || parsedCount > 7u || p > compareAt ||
                (unsigned)(compareAt - p) < 7u || strncmp(p, " items=", 7u) != 0) {
                Log("NATIVE_REPORT_REFUSED reason=human_baseline_available_shape_invalid generation=%u "
                    "freeze_generation=%u", g_loadoutReportGeneration,
                    g_loadoutReportFreezeGeneration);
                RestoreReportStack(L, 5u, "baseline_available_shape_invalid");
                return 0;
            }
        }
        *compareAt = '\0';
        baselineCompare = compareAt + 9;
        const bool compareEqual = strcmp(baselineCompare, "equal") == 0;
        const bool compareDifferent = strcmp(baselineCompare, "different") == 0;
        const bool compareUnavailable = strcmp(baselineCompare, "unavailable") == 0;
        if ((available && !compareEqual && !compareDifferent && !compareUnavailable) ||
            (unavailable && !compareUnavailable)) {
            Log("NATIVE_REPORT_REFUSED reason=human_baseline_compare_invalid generation=%u "
                "freeze_generation=%u", g_loadoutReportGeneration,
                g_loadoutReportFreezeGeneration);
            RestoreReportStack(L, 5u, "baseline_compare_invalid");
            return 0;
        }
    } else if (strcmp(baseline, "not_applicable") != 0) {
        Log("NATIVE_REPORT_REFUSED reason=nonhuman_baseline_not_empty slot=%u generation=%u "
            "freeze_generation=%u", slot, g_loadoutReportGeneration,
            g_loadoutReportFreezeGeneration);
        RestoreReportStack(L, 5u, "nonhuman_baseline_invalid");
        return 0;
    }
    const unsigned bit = 1u << (slot - 1u);
    if (!(g_loadoutReportExpectedMask & bit)) {
        Log("NATIVE_REPORT_REFUSED reason=slot_not_in_expected_mask slot=%u expected_mask=0x%X "
            "generation=%u freeze_generation=%u", slot, g_loadoutReportExpectedMask,
            g_loadoutReportGeneration, g_loadoutReportFreezeGeneration);
        RestoreReportStack(L, 5u, "slot_unexpected");
        return 0;
    }
    if (g_loadoutReportSeenMask & bit) {
        RestoreReportStack(L, 5u, "duplicate_slot");
        return 0;
    }

    Log("NATIVE_LOADOUT table=stock slot=%u generation=%u freeze_generation=%u line=%s",
        slot, g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, stock);
    Log("NATIVE_LOADOUT table=requested slot=%u generation=%u freeze_generation=%u line=%s",
        slot, g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, requested);
    Log("NATIVE_LOADOUT table=equipped slot=%u generation=%u freeze_generation=%u line=%s",
        slot, g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, equipped);
    if (slot == 1u) {
        Log("NATIVE_LOADOUT table=human_baseline slot=1 generation=%u freeze_generation=%u "
            "line=%s", g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, baseline);
        Log("NATIVE_LOADOUT_COMPARE slot=1 generation=%u freeze_generation=%u result=%s",
            g_loadoutReportGeneration, g_loadoutReportFreezeGeneration, baselineCompare);
    }
    LogConfiguredPaintResultV1(L, slot); // optional paint evidence never refuses gear
    (void)stockLength;
    (void)requestedLength;
    (void)equippedLength;
    (void)baselineLength;
    g_loadoutReportSeenMask |= bit;

    const bool allExpected = g_loadoutReportExpectedMask != 0u &&
        (g_loadoutReportSeenMask & g_loadoutReportExpectedMask) == g_loadoutReportExpectedMask;
    if (allExpected) {
        // Set stopped before removing the global. Any unexpectedly retained Lua reference
        // becomes an inert no-op, while the process-lifetime module reference protects code.
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        g_luaPushNil(L);
        g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutReportName);
        Log("NATIVE_REPORT_COMPLETE generation=%u freeze_generation=%u expected_mask=0x%X "
            "seen_mask=0x%X callback_global=cleared",
            g_loadoutReportGeneration, g_loadoutReportFreezeGeneration,
            g_loadoutReportExpectedMask, g_loadoutReportSeenMask);
    }
    RestoreReportStack(L, 5u, allExpected ? "complete" : "accepted");
    return 0;
}

int __stdcall ConfiguredLoadoutAllowedV1(void* L) {
    // A stale or off-thread closure returns before touching the mission Lua API.
    const DWORD currentThread = GetCurrentThreadId();
    if (!L || InterlockedCompareExchange(&g_loadoutAllowedStopped, 0, 0) != 0 ||
        InterlockedCompareExchange(&g_loadoutAllowedRegistered, 0, 0) == 0 ||
        !g_sessionOwnerBound || L != g_loadoutAllowedOwnerState ||
        L != g_sessionOwnerState || g_sessionOwnerGeneration != g_loadoutAllowedGeneration ||
        g_sessionOwnerFreezeGeneration != g_loadoutAllowedFreezeGeneration ||
        g_activeSession.generation != g_loadoutAllowedGeneration ||
        g_activeSession.freeze_generation != g_loadoutAllowedFreezeGeneration ||
        !g_customPayloadReady || !g_loadoutAllowedThreadId ||
        currentThread != g_loadoutAllowedThreadId) return 0;
    if (!g_luaGetTop || !g_luaType || !g_luaToLString || !g_luaPushBoolean) return 0;

    const int top = g_luaGetTop(L);
    if ((top != 1 && top != 2 && top != 3) || !CurrentStackMatches(L, (unsigned)top, 0)) return 0;
    char slotText[16];
    unsigned slotLength = 0u;
    if (!CopyLoadoutReportString(L, 1, slotText, sizeof(slotText), &slotLength)) return 0;
    static const char* const chapterTargets[] = { "paint", "guest_paint", "guest2_paint" };
    static const char* const paletteTargets[] = { "palette", "guest_palette", "guest2_palette" };
    for (unsigned seat = 0u; seat <= kGuestCount; ++seat) {
        const bool authored = strcmp(slotText, paletteTargets[seat]) == 0;
        if (!authored && strcmp(slotText, chapterTargets[seat]) != 0) continue;
        const bool ready = seat == 0u ? g_hostPaintReady : g_guestPaintReady[seat - 1u];
        const char* name = seat == 0u ? kHostPaintChapterName : kGuestPaintChapterName[seat - 1u];
        if (top != 3 || !ready || g_luaType(L, 3) != kLuaTypeString) return 0;
        char heroText[8], expected[kCustomPaintMax];
        unsigned heroLength = 0u, length = 0u;
        const char* supplied = g_luaToLString(L, 3, &length);
        lss::LocalHostPaint paint = {};
        if (!CopyLoadoutReportString(L, 2, heroText, sizeof(heroText), &heroLength) ||
            heroLength != 1u || heroText[0] < '0' || heroText[0] > '9' ||
            !ReadHumanPaintPayload(g_activeSession, seat, expected, &paint) ||
            static_cast<unsigned>(heroText[0] - '0') != paint.hero_id || authored != (paint.palette.present != 0u) ||
            !supplied || length != strlen(expected) || !PageCovers((unsigned)(ULONG_PTR)supplied, length) ||
            memcmp(supplied, expected, length) != 0 ||
            !ReadGlobalStringAtTop(L, name, 3u, expected, length, sizeof(expected))) return 0;
        Log("HUMAN_PAINT accepted=1 generation=%u hero=%u seat=%u",
            g_activeSession.generation, paint.hero_id, seat + 1u);
        g_luaPushBoolean(L, 1);
        return 1;
    }
    if (slotLength == 4u && memcmp(slotText, "host", 4u) == 0) {
        if (top != 3) return 0;
        char heroText[8], hostSupplied[kCustomLoadoutMax], hostExpected[kCustomLoadoutMax], name[40];
        unsigned heroLength = 0u, hostLength = 0u;
        if (!CopyLoadoutReportString(L, 2, heroText, sizeof(heroText), &heroLength) ||
            heroLength != 1u || heroText[0] < '0' || heroText[0] > '7') return 0;
        const unsigned hero = (unsigned)(heroText[0] - '0');
        if (hero >= lss::kHeroCount) return 0;
        LssSessionStateV1 current = {};
        LssFrozenHostProfileBankV1 bank = {};
        HostLoadoutGlobalName(hero, name);
        if (!(g_hostPayloadReadyMask & (1u << hero)) ||
            g_activeHostQuery != LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            !CopyLoadoutReportString(L, 3, hostSupplied, sizeof(hostSupplied), &hostLength) ||
            !BuildHostBankPayload(&g_activeSession, &g_activeHostBank, hero,
                                  hostExpected, sizeof(hostExpected)) ||
            hostLength != (unsigned)lstrlenA(hostExpected) ||
            memcmp(hostSupplied, hostExpected, hostLength) != 0 ||
            !ReadGlobalStringAtTop(L, name, 3u, hostExpected, hostLength) ||
            !ReadFrozenLocalSession(&current, 0) ||
            memcmp(&current, &g_activeSession, sizeof(current)) != 0 ||
            ReadFrozenHostBankForSession(&current, &bank) != LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            memcmp(&bank, &g_activeHostBank, sizeof(bank)) != 0 ||
            !SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration, L, &current) ||
            GetCurrentThreadId() != g_loadoutAllowedThreadId) return 0;
        g_luaPushBoolean(L, 1);
        return 1;
    }
    int guestIdx = -1;
    if (slotLength == 5u && memcmp(slotText, "guest", 5u) == 0) guestIdx = 0;
    else if (slotLength == 6u && memcmp(slotText, "guest2", 6u) == 0) guestIdx = 1;
    if (guestIdx >= 0) {
        const unsigned g = static_cast<unsigned>(guestIdx);
        if (top != 3) return 0;
        char heroText[8], guestSupplied[kCustomLoadoutMax], guestExpected[kCustomLoadoutMax], name[40];
        unsigned heroLength = 0u, guestLength = 0u;
        if (!CopyLoadoutReportString(L, 2, heroText, sizeof(heroText), &heroLength) ||
            heroLength != 1u || heroText[0] < '0' || heroText[0] > '7') return 0;
        const unsigned hero = (unsigned)(heroText[0] - '0');
        if (hero >= lss::kHeroCount) return 0;
        LssSessionStateV1 current = {};
        LssFrozenHostProfileBankV1 bank = {};
        GuestLoadoutGlobalName(g, hero, name);
        if (!(g_guestPayloadReadyMask[g] & (1u << hero)) ||
            g_activeGuestQuery[g] != LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            !CopyLoadoutReportString(L, 3, guestSupplied, sizeof(guestSupplied), &guestLength) ||
            !BuildHostBankPayload(&g_activeSession, &g_activeGuestBank[g], hero,
                                  guestExpected, sizeof(guestExpected)) ||
            guestLength != (unsigned)lstrlenA(guestExpected) ||
            memcmp(guestSupplied, guestExpected, guestLength) != 0 ||
            !ReadGlobalStringAtTop(L, name, 3u, guestExpected, guestLength) ||
            !ReadFrozenLocalSession(&current, 0) ||
            memcmp(&current, &g_activeSession, sizeof(current)) != 0 ||
            ReadFrozenGuestBankForSessionAt(g, &current, &bank) != LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            memcmp(&bank, &g_activeGuestBank[g], sizeof(bank)) != 0 ||
            !SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration, L, &current) ||
            GetCurrentThreadId() != g_loadoutAllowedThreadId) return 0;
        g_luaPushBoolean(L, 1);
        return 1;
    }
    if (slotLength != 1u || slotText[0] < '1' || slotText[0] > '3') return 0;
    const unsigned slot = (unsigned)(slotText[0] - '0');
    const unsigned bit = 1u << (slot - 1u);
    // The random-gear repair has its own exact purpose and remains bound to the
    // current frozen RANDOM slot.  It must not depend on random paint readiness.
    if (top >= 2 && slot >= kRowWorldPlayerBase &&
        g_activeSession.slots[slot - kRowWorldPlayerBase].kind == LSS_SLOT_AI_RANDOM) {
        char purpose[24];
        unsigned length = 0u;
        if (!CopyLoadoutReportString(L, 2, purpose, sizeof(purpose), &length)) return 0;
        if (top == 2 && strcmp(purpose, "random_gear_repair_v1") != 0) return 0;
        if (top == 3 && strcmp(purpose, "random_gear_level_v1") != 0) return 0;
        // Cached Lua ownership alone does not prove the provider is still frozen
        // after a return to the lobby.  Re-read its existing coherent snapshot.
        LssSessionStateV1 current = {};
        if (!ReadFrozenLocalSession(&current, 0) ||
            current.generation != g_loadoutAllowedGeneration ||
            current.freeze_generation != g_loadoutAllowedFreezeGeneration ||
            current.slots[slot - kRowWorldPlayerBase].kind != LSS_SLOT_AI_RANDOM) return 0;
        if (top == 3) {
            char expected[4], supplied[4];
            RandomGearLevelText(current.slots[slot - kRowWorldPlayerBase], expected);
            if (!expected[0] || !CopyLoadoutReportString(L, 3, supplied, sizeof(supplied), &length) ||
                strcmp(expected, supplied) != 0) return 0;
        }
        g_luaPushBoolean(L, 1);
        return 1;
    }
    if (top == 3) return 0;
    if (!(g_loadoutAllowedCustomMask & bit) || slot < kRowWorldPlayerBase ||
        g_activeSession.slots[slot - kRowWorldPlayerBase].kind != LSS_SLOT_AI_CUSTOM) return 0;

    if (top == 2) {
        char supplied[kCustomPaintMax], expected[kCustomPaintMax];
        unsigned length = 0u;
        if (!CopyLoadoutReportString(L, 2, supplied, sizeof(supplied), &length) ||
            !BuildCustomPaintPayload(&g_activeSession, slot - kRowWorldPlayerBase,
                                      expected, sizeof(expected)) || !expected[0] ||
            length != (unsigned)lstrlenA(expected) || memcmp(supplied, expected, length) != 0) return 0;
    }
    g_luaPushBoolean(L, 1);
    return 1;
}


int __stdcall RandomPaintAllowedV1(void* L) {
    if (!L || InterlockedCompareExchange(&g_loadoutAllowedStopped, 0, 0) != 0 ||
        InterlockedCompareExchange(&g_loadoutAllowedRegistered, 0, 0) == 0 ||
        !g_sessionOwnerBound || L != g_loadoutAllowedOwnerState || L != g_sessionOwnerState ||
        g_sessionOwnerGeneration != g_loadoutAllowedGeneration ||
        g_sessionOwnerFreezeGeneration != g_loadoutAllowedFreezeGeneration ||
        g_activeSession.generation != g_loadoutAllowedGeneration ||
        g_activeSession.freeze_generation != g_loadoutAllowedFreezeGeneration ||
        !g_customPayloadReady || !g_loadoutAllowedThreadId ||
        GetCurrentThreadId() != g_loadoutAllowedThreadId ||
        !g_luaGetTop || !g_luaType || !g_luaToLString || !g_luaPushBoolean) return 0;
    const int top = g_luaGetTop(L);
    if (top != 3 || !CurrentStackMatches(L, 3u, 0)) return 0;
    char slotText[8], heroText[8], supplied[kRandomPaintMax], expected[kRandomPaintMax];
    unsigned slotLen = 0u, heroLen = 0u, payloadLen = 0u;
    if (!CopyLoadoutReportString(L, 1, slotText, sizeof(slotText), &slotLen) ||
        !CopyLoadoutReportString(L, 2, heroText, sizeof(heroText), &heroLen) ||
        !CopyLoadoutReportString(L, 3, supplied, sizeof(supplied), &payloadLen) ||
        slotLen != 1u || slotText[0] < '2' || slotText[0] > '3' ||
        heroLen != 1u || heroText[0] < '0' || heroText[0] > '7') return 0;
    const unsigned slot = (unsigned)(slotText[0] - '0');
    const unsigned hero = (unsigned)(heroText[0] - '0');
    const unsigned candidateBit = 1u << ((slot - kRowWorldPlayerBase) * LSS_FROZEN_RANDOM_HERO_COUNT + hero);
    if (!(g_randomPaintReadyMask & candidateBit) ||
        g_activeSession.slots[slot - kRowWorldPlayerBase].kind != LSS_SLOT_AI_RANDOM ||
        !BuildRandomPaintPayload(&g_activeSession, slot - kRowWorldPlayerBase, hero,
                                 expected, sizeof(expected)) || !expected[0] ||
        payloadLen != (unsigned)lstrlenA(expected) || memcmp(supplied, expected, payloadLen) != 0) return 0;
    g_luaPushBoolean(L, 1);
    return 1;
}

unsigned ExpectedLoadoutReportMask(const LssSessionStateV1* snapshot) {
    if (!snapshot) return 0u;
    unsigned mask = 1u; // host/world slot 1 is the human reference
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        const int kind = snapshot->slots[c].kind;
        if (kind == LSS_SLOT_AI_RANDOM || kind == LSS_SLOT_AI_CUSTOM)
            mask |= 1u << (c + kRowWorldPlayerBase - 1u);
    }
    return mask;
}

unsigned CustomLoadoutAllowedMask(const LssSessionStateV1* snapshot) {
    if (!snapshot) return 0u;
    unsigned mask = 0u;
    for (unsigned c = 0u; c < kCompanionRows; ++c)
        if (snapshot->slots[c].kind == LSS_SLOT_AI_CUSTOM)
            mask |= 1u << (c + kRowWorldPlayerBase - 1u);
    return mask;
}

#if defined(LSS_UNIFIED_RUNTIME)
constexpr char kDebriefCallback[] = "LSSOpenDebriefV1";

int __stdcall ObserveOpenDebrief(void* L) {
    if (!L || L != g_loadoutAllowedOwnerState || GetCurrentThreadId() != g_loadoutAllowedThreadId ||
        !InterlockedCompareExchange(&g_loadoutAllowedRegistered, 0, 0) ||
        InterlockedCompareExchange(&g_loadoutAllowedStopped, 0, 0) ||
        !SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState, g_sessionOwnerGeneration,
                             g_sessionOwnerFreezeGeneration, L, &g_activeSession)) return 0;
    const int count = g_luaGetTop(L);
    if (count == 0) {
        lss::ui::CaptureOpenDebriefStatistics(g_activeSession.freeze_generation);
        return 0;
    }
    if (count != 3 || !CurrentStackMatches(L, 3u, nullptr)) return 0;
    char slot[3], id[12], token[32];
    unsigned length = 0u, playerId = 0u;
    if (!CopyLoadoutReportString(L, 1, slot, sizeof(slot), nullptr) ||
        slot[0] < '1' || slot[0] > '3' || slot[1] ||
        !CopyLoadoutReportString(L, 2, id, sizeof(id), &length) ||
        !CopyLoadoutReportString(L, 3, token, sizeof(token), nullptr)) return 0;
    const auto parse = std::from_chars(id, id + length, playerId);
    if (parse.ec != std::errc() || parse.ptr != id + length) return 0;
    for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
        if (strcmp(token, lss::HeroToken(hero)) == 0) {
            lss::ui::BindOpenDebriefHero(g_activeSession.freeze_generation, slot[0] - '0', playerId, hero);
            break;
        }
    }
    return 0;
}
#endif

bool RegisterConfiguredLoadoutCallbacks(void* L, unsigned entryTop,
                                       const LssSessionStateV1* snapshot) {
    InterlockedExchange(&g_loadoutReportStopped, 1);
    InterlockedExchange(&g_loadoutReportRegistered, 0);
    InterlockedExchange(&g_loadoutAllowedStopped, 1);
    InterlockedExchange(&g_loadoutAllowedRegistered, 0);
    if (!L || !snapshot || !MissionSnapshotShapeValid(snapshot) ||
        !HasConfiguredReceiver(snapshot) || !g_customPayloadReady ||
        !g_luaPushCClosure || !g_luaSetField || !g_luaGetField || !g_luaType ||
        !g_luaPushBoolean ||
        !g_luaSetTop || !g_luaGetTop || !g_luaPushNil ||
        !SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, snapshot) || !CurrentStackMatches(L, entryTop, 0)) {
        Log("LUA_REPORT_REGISTER outcome=refused reason=owner_api_or_payload_unready fallback=stock");
        return false;
    }
    if (!EnsureLoadoutReportModuleReference()) {
        Log("LUA_REPORT_REGISTER outcome=refused reason=module_residency_unavailable fallback=stock");
        return false;
    }
    const DWORD threadId = GetCurrentThreadId();
    const unsigned expectedMask = ExpectedLoadoutReportMask(snapshot);
    const unsigned customMask = CustomLoadoutAllowedMask(snapshot);
    if (!threadId || expectedMask == 0u || !(expectedMask & 1u)) {
        Log("LUA_REPORT_REGISTER outcome=refused reason=thread_or_expected_mask_invalid "
            "expected_mask=0x%X custom_mask=0x%X fallback=stock", expectedMask, customMask);
        return false;
    }

    g_loadoutReportOwnerState = L;
    g_loadoutReportGeneration = snapshot->generation;
    g_loadoutReportFreezeGeneration = snapshot->freeze_generation;
    g_loadoutReportThreadId = threadId;
    g_loadoutReportExpectedMask = expectedMask;
    g_loadoutReportSeenMask = 0u;
    memset(g_paintReportAttempt, 0, sizeof(g_paintReportAttempt));
    g_loadoutAllowedOwnerState = L;
    g_loadoutAllowedGeneration = snapshot->generation;
    g_loadoutAllowedFreezeGeneration = snapshot->freeze_generation;
    g_loadoutAllowedThreadId = threadId;
    g_loadoutAllowedCustomMask = customMask;

    g_luaPushCClosure(L, &ReportConfiguredLoadoutV1, 0);
    g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutReportName);
    bool reportInstalled = CurrentStackMatches(L, entryTop, 0);
    if (reportInstalled) {
        g_luaGetField(L, kLuaGlobalsIndex, kConfiguredLoadoutReportName);
        reportInstalled = CurrentStackMatches(L, entryTop + 1u, 0) &&
                          g_luaType(L, -1) == kLuaFunctionType;
    }
    g_luaSetTop(L, (int)entryTop);
    g_luaPushCClosure(L, &ConfiguredLoadoutAllowedV1, 0);
    g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutAllowedName);
    bool allowedInstalled = CurrentStackMatches(L, entryTop, 0);
    if (allowedInstalled) {
        g_luaGetField(L, kLuaGlobalsIndex, kConfiguredLoadoutAllowedName);
        allowedInstalled = CurrentStackMatches(L, entryTop + 1u, 0) &&
                           g_luaType(L, -1) == kLuaFunctionType;
    }
    g_luaSetTop(L, (int)entryTop);
    if (g_randomPaintReadyMask != 0u) {
        g_luaPushCClosure(L, &RandomPaintAllowedV1, 0);
        g_luaSetField(L, kLuaGlobalsIndex, kRandomPaintAllowedName);
        bool randomInstalled = CurrentStackMatches(L, entryTop, 0);
        if (randomInstalled) {
            g_luaGetField(L, kLuaGlobalsIndex, kRandomPaintAllowedName);
            randomInstalled = CurrentStackMatches(L, entryTop + 1u, 0) && g_luaType(L, -1) == kLuaFunctionType;
        }
        g_luaSetTop(L, (int)entryTop);
        if (!randomInstalled) {
            g_randomPaintReadyMask = 0u;
            Log("RANDOM_PAINT_REGISTER outcome=refused fallback=stock");
        }
    }
    const int restored = g_luaGetTop(L);
    bool installed = reportInstalled && allowedInstalled && restored >= 0 &&
        (unsigned)restored == entryTop &&
        SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                            g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                            L, snapshot);
    if (!installed) {
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        if (GetCurrentThreadId() == threadId &&
            SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                                L, snapshot) &&
            CurrentStackMatches(L, entryTop, 0)) {
            g_luaPushNil(L);
            g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutAllowedName);
            g_luaPushNil(L);
            g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutReportName);
            g_luaPushNil(L);
            g_luaSetField(L, kLuaGlobalsIndex, kRandomPaintAllowedName);
            g_luaSetTop(L, (int)entryTop);
        }
        Log("LUA_REPORT_REGISTER outcome=refused reason=global_or_owner_readback_mismatch "
            "report_readback=%u allowed_readback=%u stack_restored=%u fallback=stock",
            reportInstalled ? 1u : 0u, allowedInstalled ? 1u : 0u,
            restored >= 0 && (unsigned)restored == entryTop ? 1u : 0u);
        return false;
    }
    InterlockedExchange(&g_loadoutReportRegistered, 1);
    InterlockedExchange(&g_loadoutReportStopped, 0);
    InterlockedExchange(&g_loadoutAllowedRegistered, 1);
    InterlockedExchange(&g_loadoutAllowedStopped, 0);
#if defined(LSS_UNIFIED_RUNTIME)
    if (snapshot->slots[0].kind == LSS_SLOT_HUMAN || snapshot->slots[1].kind == LSS_SLOT_HUMAN) {
        unsigned originalAiSlot = UINT_MAX;
        lss::runtime::LastStandInterfaceProviderLease provider;
        if (provider.available() && provider.providers().query_open_orig_ai_slot)
            provider.providers().query_open_orig_ai_slot(&originalAiSlot);
        if (lss::ui::BeginOpenDebriefParty(*snapshot, originalAiSlot)) {
            g_luaPushCClosure(L, &ObserveOpenDebrief, 0);
            g_luaSetField(L, kLuaGlobalsIndex, kDebriefCallback);
        }
    }
#endif
    Log("LUA_REPORT_REGISTER outcome=installed state=0x%08X generation=%u "
        "freeze_generation=%u thread=%lu expected_mask=0x%X custom_mask=0x%X "
        "module_retained=1",
        (unsigned)(ULONG_PTR)L, snapshot->generation, snapshot->freeze_generation,
        (unsigned long)threadId, expectedMask, customMask);
    return true;
}

void ClearConfiguredLoadoutCallbacks(void* L, unsigned entryTop, const char* reason) {
    InterlockedExchange(&g_loadoutReportStopped, 1);
    InterlockedExchange(&g_loadoutReportRegistered, 0);
    InterlockedExchange(&g_loadoutAllowedStopped, 1);
    InterlockedExchange(&g_loadoutAllowedRegistered, 0);
    if (!L || L != g_loadoutReportOwnerState ||
        GetCurrentThreadId() != g_loadoutReportThreadId ||
        g_sessionOwnerGeneration != g_loadoutReportGeneration ||
        g_sessionOwnerFreezeGeneration != g_loadoutReportFreezeGeneration ||
        L != g_loadoutAllowedOwnerState ||
        g_sessionOwnerGeneration != g_loadoutAllowedGeneration ||
        g_sessionOwnerFreezeGeneration != g_loadoutAllowedFreezeGeneration ||
        !SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, &g_activeSession) || !g_luaPushNil || !g_luaSetField ||
        !CurrentStackMatches(L, entryTop, 0)) {
        Log("LUA_REPORT_CLEAR outcome=skipped reason=owner_or_stack_mismatch trigger=%s",
            reason ? reason : "unspecified");
        return;
    }
    g_luaPushNil(L);
    g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutAllowedName);
    g_luaPushNil(L);
    g_luaSetField(L, kLuaGlobalsIndex, kRandomPaintAllowedName);
    g_luaPushNil(L);
    g_luaSetField(L, kLuaGlobalsIndex, kConfiguredLoadoutReportName);
#if defined(LSS_UNIFIED_RUNTIME)
    g_luaPushNil(L);
    g_luaSetField(L, kLuaGlobalsIndex, kDebriefCallback);
#endif
    RestoreReportStack(L, entryTop, "clear_after_receiver_failure");
    Log("LUA_REPORT_CLEAR outcome=cleared trigger=%s generation=%u freeze_generation=%u "
        "allowed_global=cleared report_global=cleared",
        reason ? reason : "unspecified", g_loadoutReportGeneration,
        g_loadoutReportFreezeGeneration);
}

const char kSummonPaintBridgeScar[] =
    "if (not _G.LSSSummonPaintBridgeV1Installed) then\n"
    "    _G.LSSSummonPaintBridgeV1Installed = true\n"
    "    local chapters = {}\n"
    "    local function heroPlayerId(player)\n"
    "        if (player == nil or type(Player_GetID) ~= \"function\" or\n"
    "            type(World_GetPlayerCount) ~= \"function\" or\n"
    "            type(World_GetPlayerAt) ~= \"function\") then return nil end\n"
    "        local ok, pid = pcall(Player_GetID, player)\n"
    "        if (not ok or type(pid) ~= \"number\") then return nil end\n"
    "        local okCount, count = pcall(World_GetPlayerCount)\n"
    "        if (not okCount or type(count) ~= \"number\") then return nil end\n"
    "        local limit = count > 3 and 3 or count\n"
    "        for i = 1, limit do\n"
    "            local slotPlayer = World_GetPlayerAt(i)\n"
    "            if (slotPlayer ~= nil) then\n"
    "                local okSlot, slotId = pcall(Player_GetID, slotPlayer)\n"
    "                if (okSlot and slotId == pid) then return pid end\n"
    "            end\n"
    "        end\n"
    "        return nil\n"
    "    end\n"
    "    local function recordChapter(player, chapter)\n"
    "        if (type(chapter) ~= \"string\" or chapter == \"\") then return end\n"
    "        local pid = heroPlayerId(player)\n"
    "        if (pid == nil) then return end\n"
    "        chapters[pid] = chapter\n"
    "        if (type(Player_SetTeamColourByChapter) == \"function\") then\n"
    "            pcall(Player_SetTeamColourByChapter, player, chapter)\n"
    "        end\n"
    "    end\n"
    "    if (type(Squad_SetTeamColourByChapter) == \"function\" and\n"
    "        type(Squad_GetPlayerOwner) == \"function\") then\n"
    "        local stockSet = Squad_SetTeamColourByChapter\n"
    "        Squad_SetTeamColourByChapter = function(squad, chapter)\n"
    "            if (squad ~= nil and type(chapter) == \"string\" and chapter ~= \"\") then\n"
    "                local okOwner, owner = pcall(Squad_GetPlayerOwner, squad)\n"
    "                if (okOwner and owner ~= nil) then recordChapter(owner, chapter) end\n"
    "            end\n"
    "            return stockSet(squad, chapter)\n"
    "        end\n"
    "    end\n"
    "    if (type(Player_GetTeamColourName) == \"function\") then\n"
    "        local stockGet = Player_GetTeamColourName\n"
    "        Player_GetTeamColourName = function(player)\n"
    "            local pid = heroPlayerId(player)\n"
    "            local p = pid and Survive and Survive.armyPainterByPlayerID and Survive.armyPainterByPlayerID[pid]\n"
    "            if p then return {primaryColourName=p.primary, secondaryColourName=p.secondary,\n"
    "                tintColourName=p.tint, extraColourName=p.extra, badgeColourPath=p.badge, patternColourName=p.pattern} end\n"
    "            if (pid ~= nil and type(chapters[pid]) == \"string\" and chapters[pid] ~= \"\") then\n"
    "                return chapters[pid]\n"
    "            end\n"
    "            return stockGet(player)\n"
    "        end\n"
    "    end\n"
    "end\n"
    "return true\n";

void InstallSummonPaintBridge(void* L, unsigned entryTop) {
    if (!L || !g_luaLLoadBuffer || !g_luaPCall || !g_luaGetTop || !g_luaType ||
        !g_luaSetTop || !g_luaToBoolean || !CurrentStackMatches(L, entryTop, 0))
        return;
    const unsigned codeLength = static_cast<unsigned>(sizeof(kSummonPaintBridgeScar) - 1u);
    const int loadStatus = g_luaLLoadBuffer(L, kSummonPaintBridgeScar, codeLength,
                                            "@LSS_SummonPaintBridgeV1");
    if (loadStatus != 0 || !CurrentStackMatches(L, entryTop + 1u, 0) ||
        g_luaType(L, -1) != kLuaFunctionType) {
        g_luaSetTop(L, static_cast<int>(entryTop));
        Log("SUMMON_PAINT_BRIDGE outcome=refused reason=load_failed status=%d", loadStatus);
        return;
    }
    const int callStatus = g_luaPCall(L, 0, 1, 0);
    const bool ok = callStatus == 0 && CurrentStackMatches(L, entryTop + 1u, 0) &&
                    g_luaType(L, -1) == kLuaTypeBoolean && g_luaToBoolean(L, -1) != 0;
    g_luaSetTop(L, static_cast<int>(entryTop));
    Log("SUMMON_PAINT_BRIDGE outcome=%s call_status=%d", ok ? "installed" : "refused", callStatus);
}

// Called only by the owner-bound, one-shot call hook after it identifies Survive.Initialize.
// The stock module imports have completed by this point. Compilation and execution stay on the
// live mission Lua state, and every success/error branch restores the exact entry depth.
bool EvaluateConfiguredLoadoutReceiver(void* L, unsigned entryTop,
                                       const LssSessionStateV1* snapshot) {
    if (!L || !snapshot || !MissionSnapshotShapeValid(snapshot) ||
        !HasConfiguredReceiver(snapshot) || !g_customPayloadReady ||
        !g_luaLLoadBuffer || !g_luaPCall || !g_luaGetTop || !g_luaType ||
        !g_luaSetTop || !g_luaGetField || !g_luaToBoolean || !g_luaToLString) {
        Log("LUA_RECEIVER outcome=refused reason=api_snapshot_or_payload_unready fallback=stock");
        return false;
    }
    if (!SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, snapshot) || !CurrentStackMatches(L, entryTop, 0)) {
        Log("LUA_RECEIVER outcome=refused reason=owner_or_entry_stack fallback=stock state=0x%08X",
            (unsigned)(ULONG_PTR)L);
        return false;
    }

    char expectedPayload[kCompanionRows][kCustomLoadoutMax];
    unsigned expectedLength[kCompanionRows] = { 0u, 0u };
    bool payloadValid[kCompanionRows] = { false, false };
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        payloadValid[c] = BuildCustomLoadoutPayload(snapshot, c, expectedPayload[c],
                                                     sizeof(expectedPayload[c]));
        if (!payloadValid[c]) expectedPayload[c][0] = '\0';
        expectedLength[c] = (unsigned)lstrlenA(expectedPayload[c]);
    }
    char expectedPaint[kCompanionRows][kCustomPaintMax];
    bool paintValid[kCompanionRows] = { false, false };
    for (unsigned c = 0u; c < kCompanionRows; ++c)
        paintValid[c] = BuildCustomPaintPayload(snapshot, c, expectedPaint[c], sizeof(expectedPaint[c]));
    const bool paintReadback1 = paintValid[0] &&
        ReadGlobalStringAtTop(L, kCustomPaintName[0], entryTop, expectedPaint[0],
                              (unsigned)lstrlenA(expectedPaint[0]), kCustomPaintMax);
    const bool paintReadback2 = paintValid[1] &&
        ReadGlobalStringAtTop(L, kCustomPaintName[1], entryTop, expectedPaint[1],
                              (unsigned)lstrlenA(expectedPaint[1]), kCustomPaintMax);
    const bool ownerBeforeReadback = SessionOwnerMatches(g_sessionOwnerBound != 0u,
        g_sessionOwnerState, g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
        L, snapshot);
    const bool readback1 = ownerBeforeReadback && payloadValid[0] &&
        ReadGlobalStringAtTop(L, kCustomLoadoutName[0], entryTop,
                              expectedPayload[0], expectedLength[0]);
    const bool readback2 = ownerBeforeReadback && payloadValid[1] &&
        ReadGlobalStringAtTop(L, kCustomLoadoutName[1], entryTop,
                              expectedPayload[1], expectedLength[1]);
    const bool ownerAfterReadback = SessionOwnerMatches(g_sessionOwnerBound != 0u,
        g_sessionOwnerState, g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
        L, snapshot);
    // Recheck every page, including pages deliberately cleared for an absent or
    // refused entry. A mismatch only retires that page's readiness.
    for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
        char expectedHost[kCustomLoadoutMax] = {}, name[40];
        const bool valid = g_activeHostQuery == LSS_FROZEN_HOST_QUERY_AVAILABLE &&
            BuildHostBankPayload(snapshot, &g_activeHostBank, hero, expectedHost, sizeof(expectedHost));
        if (!valid) expectedHost[0] = '\0';
        HostLoadoutGlobalName(hero, name);
        if (!ReadGlobalStringAtTop(L, name, entryTop, expectedHost, (unsigned)lstrlenA(expectedHost))) {
            g_hostPayloadReadyMask &= ~(1u << hero);
            Log("HOST_PROFILE outcome=payload_readback_mismatch generation=%u hero=%u",
                snapshot->generation, hero);
        }
    }
    if (!SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration, L, snapshot))
        g_hostPayloadReadyMask = 0u;
    if (g_hostPaintReady) {
        char paint[kCustomPaintMax];
        g_hostPaintReady = ReadHumanPaintPayload(*snapshot, 0u, paint) &&
            ReadGlobalStringAtTop(L, kHostPaintChapterName, entryTop, paint, strlen(paint), sizeof(paint));
    }
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
            char expectedGuest[kCustomLoadoutMax] = {}, name[40];
            const bool valid = g_activeGuestQuery[g] == LSS_FROZEN_HOST_QUERY_AVAILABLE &&
                BuildHostBankPayload(snapshot, &g_activeGuestBank[g], hero, expectedGuest, sizeof(expectedGuest));
            if (!valid) expectedGuest[0] = '\0';
            GuestLoadoutGlobalName(g, hero, name);
            if (!ReadGlobalStringAtTop(L, name, entryTop, expectedGuest, (unsigned)lstrlenA(expectedGuest))) {
                g_guestPayloadReadyMask[g] &= ~(1u << hero);
                Log(g == 0u ? "GUEST_PROFILE outcome=payload_readback_mismatch generation=%u hero=%u"
                            : "GUEST2_PROFILE outcome=payload_readback_mismatch generation=%u hero=%u",
                    snapshot->generation, hero);
            }
        }
        if (!SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                 g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration, L, snapshot))
            g_guestPayloadReadyMask[g] = 0u;
        if (g_guestPaintReady[g]) {
            char paint[kCustomPaintMax];
            g_guestPaintReady[g] = ReadHumanPaintPayload(*snapshot, g + 1u, paint) &&
                ReadGlobalStringAtTop(L, kGuestPaintChapterName[g], entryTop, paint, strlen(paint), sizeof(paint));
        }
    }
    if (g_randomPaintReadyMask != 0u) {
        for (unsigned c = 0u; c < kCompanionRows; ++c) {
            for (unsigned hero = 0u; hero < LSS_FROZEN_RANDOM_HERO_COUNT; ++hero) {
                const unsigned bit = 1u << (c * LSS_FROZEN_RANDOM_HERO_COUNT + hero);
                if (!(g_randomPaintReadyMask & bit)) continue;
                char name[40], value[kRandomPaintMax];
                RandomPaintGlobalName(c, hero, name);
                const bool valid = BuildRandomPaintPayload(snapshot, c, hero, value, sizeof(value));
                if (!valid || !value[0] || !ReadGlobalStringAtTop(L, name, entryTop, value,
                                                   valid ? (unsigned)lstrlenA(value) : 0u, kRandomPaintMax)) {
                    g_randomPaintReadyMask &= ~bit;
                    Log("RANDOM_PAINT_READBACK slot=%u hero=%u outcome=refused", c + kRowWorldPlayerBase, hero);
                }
            }
        }
        if (!SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                 g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration, L, snapshot))
            g_randomPaintReadyMask = 0u;
    }
    if (!readback1 || !readback2 || !paintReadback1 || !paintReadback2 || !ownerAfterReadback ||
        !HasConfiguredReceiver(snapshot) ||
        !CurrentStackMatches(L, entryTop, 0)) {
        g_customPayloadReady = 0u;
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("LUA_RECEIVER outcome=refused reason=current_payload_readback_mismatch "
            "readback1=%u readback2=%u owner_before=%u owner_after=%u fallback=stock",
            readback1 ? 1u : 0u, readback2 ? 1u : 0u,
            ownerBeforeReadback ? 1u : 0u, ownerAfterReadback ? 1u : 0u);
        return false;
    }

    const unsigned codeLength = (unsigned)(sizeof(kConfiguredLoadoutScar) - 1u);
    const int loadStatus = g_luaLLoadBuffer(L, kConfiguredLoadoutScar, codeLength,
                                            "@LSS_ConfiguredLoadoutV1");
    const int loadTop = g_luaGetTop(L);
    const bool loadedShape = CurrentStackMatches(L, entryTop + 1u, 0);
    const int loadedType = loadedShape ? g_luaType(L, -1) : kLuaTypeNone;
    if (loadStatus != 0 || !loadedShape || loadedType != kLuaFunctionType) {
        char error[768];
        int errorType = kLuaTypeNone;
        error[0] = '\0';
        const bool hasError = loadedShape && ReadLuaErrorAtTop(L, entryTop + 1u,
                                                                error, sizeof(error), &errorType);
        g_luaSetTop(L, (int)entryTop);
        const int restored = g_luaGetTop(L);
        Log("LUA_RECEIVER outcome=refused reason=%s load_status=%d top=%d type=%d "
            "error_type=%d error=%s stack_restored=%u fallback=stock",
            loadStatus != 0 ? "load_error" :
                !loadedShape ? "load_stack_shape" : "load_result_not_function",
            loadStatus, loadTop, loadedType, errorType,
            hasError ? error : "(none)", restored >= 0 && (unsigned)restored == entryTop ? 1u : 0u);
        return false;
    }

    if (!SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, snapshot) || !CurrentStackMatches(L, entryTop + 1u, 0)) {
        g_luaSetTop(L, (int)entryTop);
        const int restored = g_luaGetTop(L);
        Log("LUA_RECEIVER outcome=refused reason=owner_changed_before_pcall stack_restored=%u "
            "fallback=stock", restored >= 0 && (unsigned)restored == entryTop ? 1u : 0u);
        return false;
    }
    const int callStatus = g_luaPCall(L, 0, 1, 0);
    const bool callErrorShape = callStatus != 0 && CurrentStackMatches(L, entryTop + 1u, 0);
    const bool callSuccessShape = callStatus == 0 && CurrentStackMatches(L, entryTop + 1u, 0);
    char error[768];
    int errorType = kLuaTypeNone;
    error[0] = '\0';
    const bool hasError = callErrorShape && ReadLuaErrorAtTop(L, entryTop + 1u,
                                                               error, sizeof(error), &errorType);
    const int resultType = callSuccessShape ? g_luaType(L, -1) : kLuaTypeNone;
    const bool receiverReturnedTrue = callSuccessShape && resultType == kLuaTypeBoolean &&
                                      g_luaToBoolean(L, -1) != 0;

    bool installed = false;
    if (receiverReturnedTrue &&
        SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, snapshot)) {
        g_luaGetField(L, kLuaGlobalsIndex, kSurviveTableName);
        const int surviveType = g_luaType(L, -1);
        if (surviveType == kLuaTableType) {
            g_luaGetField(L, -1, "LSSConfiguredLoadoutV1Installed");
            installed = g_luaType(L, -1) == kLuaTypeBoolean && g_luaToBoolean(L, -1) != 0;
        }
    }
    g_luaSetTop(L, (int)entryTop);
    const int restored = g_luaGetTop(L);
    const bool stackRestored = restored >= 0 && (unsigned)restored == entryTop;
    const bool success = callStatus == 0 && receiverReturnedTrue && installed && stackRestored;
    Log("LUA_RECEIVER outcome=%s load_status=%d pcall_status=%d return_type=%d "
        "return_true=%u installed_readback=%u error_type=%d error=%s stack_restored=%u "
        "generation=%u freeze_generation=%u",
        success ? "installed" : "refused", loadStatus, callStatus, resultType,
        receiverReturnedTrue ? 1u : 0u, installed ? 1u : 0u,
        errorType, hasError ? error : "(none)", stackRestored ? 1u : 0u,
        snapshot->generation, snapshot->freeze_generation);
    if (!success)
        Log("LUA_RECEIVER fallback=stock reason=%s", callStatus != 0 ? "pcall_error" :
            !callSuccessShape ? "pcall_stack_shape" : !receiverReturnedTrue ? "receiver_return_false" :
            !installed ? "install_readback_missing" : "stack_restore_mismatch");
    if (success) InstallSummonPaintBridge(L, entryTop);
    return success;
}

bool InstallAiCompanionTactics(void* L, unsigned entryTop) {
    if (!L || !g_luaLLoadBuffer || !g_luaPCall || !g_luaType || !g_luaGetTop || !g_luaSetTop ||
        !CurrentStackMatches(L, entryTop, 0)) {
        Log("LUA_AI_TACTICS outcome=refused reason=lua_api_or_stack_invalid");
        return false;
    }
    const int loadStatus = g_luaLLoadBuffer(L, reinterpret_cast<const char*>(kAiCompanionTacticsScar),
                                            kAiCompanionTacticsScarSize, "@LSS_AiCompanionTacticsV1");
    const bool loadedShape = CurrentStackMatches(L, entryTop + 1u, 0);
    const int loadedType = loadedShape ? g_luaType(L, -1) : kLuaTypeNone;
    if (loadStatus != 0 || !loadedShape || loadedType != kLuaFunctionType) {
        char error[512];
        int errorType = kLuaTypeNone;
        error[0] = '\0';
        const bool hasError = loadedShape && ReadLuaErrorAtTop(L, entryTop + 1u,
                                                                error, sizeof(error), &errorType);
        g_luaSetTop(L, (int)entryTop);
        Log("LUA_AI_TACTICS outcome=refused reason=load_failed status=%d type=%d error=%s",
            loadStatus, loadedType, hasError ? error : "(none)");
        return false;
    }
    const int callStatus = g_luaPCall(L, 0, 0, 0);
    char error[512];
    int errorType = kLuaTypeNone;
    error[0] = '\0';
    const bool hasError = callStatus != 0 && CurrentStackMatches(L, entryTop + 1u, 0) &&
                          ReadLuaErrorAtTop(L, entryTop + 1u, error, sizeof(error), &errorType);
    g_luaSetTop(L, (int)entryTop);
    const int restored = g_luaGetTop(L);
    const bool ok = (callStatus == 0) && (restored >= 0) && ((unsigned)restored == entryTop);
    Log("LUA_AI_TACTICS outcome=%s pcall_status=%d error=%s stack_restored=%u",
        ok ? "installed" : "refused", callStatus, hasError ? error : "(none)",
        (restored >= 0 && (unsigned)restored == entryTop) ? 1u : 0u);
    return ok;
}

// Publish both companion globals for each valid local frozen session. Non-CUSTOM and malformed
// CUSTOM slots deliberately write an empty string, which prevents a same-VM previous generation
// from being mistaken for this one. The setter call remains inside the existing globals-table
// bracket; readback checks the mission's actual globals and restores the exact entry depth.
bool PublishCustomLoadouts(void* lc, void* L, unsigned savedTop,
                           const LssSessionStateV1* snapshot) {
    g_customPayloadReady = 0u;
    g_hostPayloadReadyMask = 0u;
    g_hostPaintReady = false;
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        g_guestPayloadReadyMask[g] = 0u;
        g_guestPaintReady[g] = false;
    }
    g_randomPaintReadyMask = 0u;
    if (!lc || !L || !snapshot || !g_lcSetString || !g_pushTableGlobals || !g_popTable ||
        !g_luaPushValue || !g_luaGetField || !g_luaType || !g_luaToLString || !g_luaSetTop) {
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("CUSTOM_PUBLISH outcome=refused reason=api_or_snapshot_missing");
        return false;
    }
    const bool ownerBefore = SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                                  g_sessionOwnerGeneration,
                                                  g_sessionOwnerFreezeGeneration, L, snapshot);
    if (!ownerBefore) {
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("CUSTOM_PUBLISH outcome=refused reason=owner_binding_before_write state=0x%08X "
            "generation=%u freeze_generation=%u", (unsigned)(ULONG_PTR)L,
            snapshot->generation, snapshot->freeze_generation);
        return false;
    }
    if (!CurrentStackMatches(L, savedTop, 0)) {
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("CUSTOM_PUBLISH outcome=refused reason=state_stack_shape state=0x%08X top=%u",
            (unsigned)(ULONG_PTR)L, savedTop);
        return false;
    }
    char paintPayload[kCompanionRows][kCustomPaintMax];
    bool paintValid[kCompanionRows] = { false, false };
    char payload[kCompanionRows][kCustomLoadoutMax];
    static_assert(lss::kHeroCount <= 32, "host readiness mask is too small");
    char hostPayload[lss::kHeroCount][kCustomLoadoutMax] = {};
    bool hostValid[lss::kHeroCount] = {};
    char hostPaint[kCustomPaintMax] = {};
    const bool hostPaintAvailable = ReadHumanPaintPayload(*snapshot, 0u, hostPaint);
    for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
        hostValid[hero] = g_activeHostQuery == LSS_FROZEN_HOST_QUERY_AVAILABLE &&
            BuildHostBankPayload(snapshot, &g_activeHostBank, hero,
                                 hostPayload[hero], sizeof(hostPayload[hero]));
        if (!hostValid[hero]) hostPayload[hero][0] = '\0';
    }
    char guestPayload[kGuestCount][lss::kHeroCount][kCustomLoadoutMax] = {};
    bool guestValid[kGuestCount][lss::kHeroCount] = {};
    char guestPaint[kGuestCount][kCustomPaintMax] = {};
    bool guestPaintAvailable[kGuestCount] = {};
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        guestPaintAvailable[g] = ReadHumanPaintPayload(*snapshot, g + 1u, guestPaint[g]);
        for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
            guestValid[g][hero] = g_activeGuestQuery[g] == LSS_FROZEN_HOST_QUERY_AVAILABLE &&
                BuildHostBankPayload(snapshot, &g_activeGuestBank[g], hero,
                                     guestPayload[g][hero], sizeof(guestPayload[g][hero]));
            if (!guestValid[g][hero]) guestPayload[g][hero][0] = '\0';
        }
    }
    unsigned payloadLength[kCompanionRows] = { 0u, 0u };
    bool payloadValid[kCompanionRows] = { false, false };
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        payloadValid[c] = BuildCustomLoadoutPayload(snapshot, c, payload[c], sizeof(payload[c]));
        if (!payloadValid[c]) payload[c][0] = '\0';
        payloadLength[c] = (unsigned)lstrlenA(payload[c]);
        paintValid[c] = BuildCustomPaintPayload(snapshot, c, paintPayload[c], sizeof(paintPayload[c]));
        if (!paintValid[c]) paintPayload[c][0] = '\0';
    }

    g_luaPushValue(L, kLuaGlobalsIndex);
    const int pushedTop = g_luaGetTop(L);
    const int pushedType = pushedTop >= 1 ? g_luaType(L, -1) : kLuaTypeNone;
    if (!TopIsTable(pushedTop, pushedType) ||
        (unsigned)pushedTop != savedTop + 1u ||
        !CurrentStackMatches(L, savedTop + 1u, 0)) {
        g_luaSetTop(L, (int)savedTop);
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("CUSTOM_PUBLISH outcome=refused reason=globals_push_not_table state=0x%08X "
            "top=%d type=%d", (unsigned)(ULONG_PTR)L, pushedTop, pushedType);
        return false;
    }

    g_pushTableGlobals(lc);
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        char randomLevel[4];
        RandomGearLevelText(snapshot->slots[c], randomLevel);
        g_lcSetString(lc, kRandomGearLevelName[c], randomLevel);
        g_lcSetString(lc, kCustomLoadoutName[c], payload[c]);
        g_lcSetString(lc, kCustomPaintName[c], paintPayload[c]);
    }
    for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
        char name[40];
        HostLoadoutGlobalName(hero, name);
        g_lcSetString(lc, name, hostPayload[hero]);
    }
    g_lcSetString(lc, kHostPaintChapterName, hostPaint);
    g_lcSetString(lc, kHostWorldSlotName,
                  (snapshot->global_mode == LSS_MODE_AI && snapshot->slots[0].kind == LSS_SLOT_HUMAN)
                      ? "1"
                      : "");
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
            char name[40];
            GuestLoadoutGlobalName(g, hero, name);
            g_lcSetString(lc, name, guestPayload[g][hero]);
        }
        g_lcSetString(lc, kGuestPaintChapterName[g], guestPaint[g]);
        g_lcSetString(lc, kGuestWorldSlotName[g],
                      GuestSlotActiveForSession(*snapshot, g)
                          ? (g == 0u ? "2" : "3")
                          : "");
    }
    if (HasRandomCompanion(snapshot)) {
        for (unsigned c = 0u; c < kCompanionRows; ++c) {
            for (unsigned hero = 0u; hero < LSS_FROZEN_RANDOM_HERO_COUNT; ++hero) {
                char name[40], value[kRandomPaintMax];
                RandomPaintGlobalName(c, hero, name);
                const bool valid = BuildRandomPaintPayload(snapshot, c, hero, value, sizeof(value));
                if (!valid) value[0] = '\0';
                g_lcSetString(lc, name, value);
            }
        }
    }
    g_popTable(lc);

    unsigned randomReady = 0u;
    if (HasRandomCompanion(snapshot)) {
        for (unsigned c = 0u; c < kCompanionRows; ++c) {
            for (unsigned hero = 0u; hero < LSS_FROZEN_RANDOM_HERO_COUNT; ++hero) {
                char name[40], value[kRandomPaintMax];
                RandomPaintGlobalName(c, hero, name);
                const bool valid = BuildRandomPaintPayload(snapshot, c, hero, value, sizeof(value));
                if (valid && value[0] && ReadGlobalStringAtTop(L, name, savedTop + 1u, value,
                                                               (unsigned)lstrlenA(value), kRandomPaintMax))
                    randomReady |= 1u << (c * LSS_FROZEN_RANDOM_HERO_COUNT + hero);
            }
        }
    }
    const bool paintReadback1 = paintValid[0] &&
        ReadGlobalStringAtTop(L, kCustomPaintName[0], savedTop + 1u, paintPayload[0],
                              (unsigned)lstrlenA(paintPayload[0]), kCustomPaintMax);
    const bool paintReadback2 = paintValid[1] &&
        ReadGlobalStringAtTop(L, kCustomPaintName[1], savedTop + 1u, paintPayload[1],
                              (unsigned)lstrlenA(paintPayload[1]), kCustomPaintMax);
    const bool readbackOwner1 = SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                                      g_sessionOwnerGeneration,
                                                      g_sessionOwnerFreezeGeneration, L, snapshot);
    const bool readback1 = readbackOwner1 &&
        ReadGlobalStringAtTop(L, kCustomLoadoutName[0], savedTop + 1u,
                              payload[0], payloadLength[0]);
    const bool readbackOwner2 = SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                                      g_sessionOwnerGeneration,
                                                      g_sessionOwnerFreezeGeneration, L, snapshot);
    const bool readback2 = readbackOwner2 &&
        ReadGlobalStringAtTop(L, kCustomLoadoutName[1], savedTop + 1u,
                              payload[1], payloadLength[1]);
    unsigned hostReady = 0u;
    for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
        char name[40];
        HostLoadoutGlobalName(hero, name);
        const bool exact = ReadGlobalStringAtTop(L, name, savedTop + 1u, hostPayload[hero],
                                                  (unsigned)lstrlenA(hostPayload[hero]));
        if (hostValid[hero] && exact) hostReady |= 1u << hero;
        if (!exact)
            Log("HOST_PROFILE outcome=payload_readback_mismatch generation=%u hero=%u",
                snapshot->generation, hero);
    }
    const bool hostPaintReadback = hostPaintAvailable &&
        ReadGlobalStringAtTop(L, kHostPaintChapterName, savedTop + 1u, hostPaint, strlen(hostPaint), sizeof(hostPaint));
    unsigned guestReady[kGuestCount] = { 0u, 0u };
    bool guestPaintReadback[kGuestCount] = { false, false };
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
            char name[40];
            GuestLoadoutGlobalName(g, hero, name);
            const bool exact = ReadGlobalStringAtTop(L, name, savedTop + 1u, guestPayload[g][hero],
                                                     (unsigned)lstrlenA(guestPayload[g][hero]));
            if (guestValid[g][hero] && exact) guestReady[g] |= 1u << hero;
            if (!exact)
                Log(g == 0u ? "GUEST_PROFILE outcome=payload_readback_mismatch generation=%u hero=%u"
                            : "GUEST2_PROFILE outcome=payload_readback_mismatch generation=%u hero=%u",
                    snapshot->generation, hero);
        }
        guestPaintReadback[g] = guestPaintAvailable[g] &&
            ReadGlobalStringAtTop(L, kGuestPaintChapterName[g], savedTop + 1u, guestPaint[g],
                                  strlen(guestPaint[g]), sizeof(guestPaint[g]));
    }
    g_luaSetTop(L, (int)savedTop);
    const bool restored = (unsigned)g_luaGetTop(L) == savedTop;
    const bool ownerAfter = SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                                 g_sessionOwnerGeneration,
                                                 g_sessionOwnerFreezeGeneration, L, snapshot);
    const bool readbackValues = readback1 && readback2 && paintReadback1 && paintReadback2;
    const bool payloadsValid = payloadValid[0] && payloadValid[1] && paintValid[0] && paintValid[1];
    const bool exactReadback = readbackValues && ownerBefore && ownerAfter && restored &&
                               payloadsValid;
    g_customPayloadReady = exactReadback ? 1u : 0u;
    g_hostPayloadReadyMask = exactReadback ? hostReady : 0u;
    g_hostPaintReady = exactReadback && hostPaintReadback;
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        g_guestPayloadReadyMask[g] = exactReadback ? guestReady[g] : 0u;
        g_guestPaintReady[g] = exactReadback && guestPaintReadback[g];
    }
    Log("HOST_PAINT generation=%u selection_captured=%u ready=%u", snapshot->generation,
        hostPaintAvailable ? 1u : 0u, g_hostPaintReady ? 1u : 0u);
    g_randomPaintReadyMask = exactReadback ? randomReady : 0u;
    if (!exactReadback) {
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
    }
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        Log("CUSTOM_PAYLOAD generation=%u freeze_generation=%u world_slot=%u kind=%s valid=%u "
            "readback=%u value=%s",
            snapshot->generation, snapshot->freeze_generation, c + kRowWorldPlayerBase,
            KindToken(snapshot->slots[c].kind == LSS_SLOT_AI_CUSTOM ? kKindCustom :
                      snapshot->slots[c].kind == LSS_SLOT_AI_RANDOM ? kKindRandom :
                      snapshot->slots[c].kind == LSS_SLOT_HUMAN ? kKindHuman : kKindOpen),
            payloadValid[c] ? 1u : 0u, (c == 0u ? readback1 : readback2) ? 1u : 0u,
            payload[c][0] ? payload[c] : "(empty)");
    }
    for (unsigned c = 0u; c < kCompanionRows; ++c)
        Log("CUSTOM_PAINT_PAYLOAD generation=%u freeze_generation=%u world_slot=%u "
            "valid=%u readback=%u value=%s", snapshot->generation, snapshot->freeze_generation,
            c + kRowWorldPlayerBase, paintValid[c] ? 1u : 0u,
            (c == 0u ? paintReadback1 : paintReadback2) ? 1u : 0u,
            paintPayload[c][0] ? paintPayload[c] : "(native_default_or_absent)");
    Log("CUSTOM_PUBLISH outcome=%s setter_calls=2 paint_setter_calls=2 readback=%u payloads_valid=%u owner_before=%u "
        "readback_owner1=%u readback_owner2=%u owner_after=%u stack_restored=%u "
        "top_before=%u top_after=%d",
        exactReadback ? "readback_ok" : !payloadsValid ? "payload_invalid" : "readback_mismatch",
        readbackValues ? 1u : 0u, payloadsValid ? 1u : 0u, ownerBefore ? 1u : 0u,
        readbackOwner1 ? 1u : 0u, readbackOwner2 ? 1u : 0u,
        ownerAfter ? 1u : 0u, restored ? 1u : 0u, savedTop,
        g_luaGetTop(L));
    return exactReadback;
}

// Install one call-only Lua hook on the mission's own state. We refuse any pre-existing hook
// instead of replacing or chaining a callback we do not own. The callback uses lua_getinfo("f")
// and rawequal to recognize Survive.Initialize without depending on the private lua_Debug layout.
bool ArmMissionSetupFilter(void* L, const LssSessionStateV1* snapshot) {
    if (!L || !snapshot || !MissionSnapshotShapeValid(snapshot) || !g_luaSetHook ||
        !g_luaGetHook || !g_luaGetHookMask || !g_luaGetHookCount || !g_luaGetInfo ||
        !g_luaRawEqual || !g_luaPushCClosure || !g_luaPushBoolean || !g_luaSetField ||
        !g_luaCall || !g_luaObjLen || !g_luaRawGetI || !g_luaRawSetI || !g_luaPushNil ||
        !g_luaInsert || !g_luaGetField || !g_luaPushValue || !g_luaSetTop || !g_luaGetTop ||
        !g_luaType || !g_luaToBoolean) {
        Log("LUA_HOOK refused=api_or_snapshot_invalid state=0x%08X", (unsigned)(ULONG_PTR)L);
        return false;
    }
    if (!SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, snapshot)) {
        Log("LUA_HOOK refused=owner_mismatch state=0x%08X owner=0x%08X generation=%u/%u "
            "freeze_generation=%u/%u",
            (unsigned)(ULONG_PTR)L, (unsigned)(ULONG_PTR)g_sessionOwnerState,
            snapshot->generation, g_sessionOwnerGeneration,
            snapshot->freeze_generation, g_sessionOwnerFreezeGeneration);
        return false;
    }
    if (g_sessionHookConsumed) {
        Log("LUA_HOOK skipped=target_consumed state=0x%08X generation=%u freeze_generation=%u",
            (unsigned)(ULONG_PTR)L, snapshot->generation, snapshot->freeze_generation);
        return true;
    }
    PfnLuaHook current = g_luaGetHook(L);
    const int mask = g_luaGetHookMask(L);
    const int count = g_luaGetHookCount(L);
    if (g_runtimeHookState == L && current == &OnLuaCallHook) {
        Log("LUA_HOOK skipped=already_armed state=0x%08X generation=%u freeze_generation=%u",
            (unsigned)(ULONG_PTR)L, snapshot->generation, snapshot->freeze_generation);
        return true;
    }
    if (g_runtimeHookState == L) g_runtimeHookState = 0;
    if (current || mask != 0 || count != 0) {
        Log("LUA_HOOK refused=foreign_or_busy state=0x%08X hook=0x%08X mask=%d count=%d preserved=1",
            (unsigned)(ULONG_PTR)L, (unsigned)(ULONG_PTR)current, mask, count);
        return false;
    }
    g_runtimeHookState = L;
    if (!g_luaSetHook(L, &OnLuaCallHook, kLuaMaskCall, 0)) {
        g_runtimeHookState = 0;
        Log("LUA_HOOK refused=sethook_failed state=0x%08X", (unsigned)(ULONG_PTR)L);
        return false;
    }
    ++g_runtimeHooksArmed;
    ++g_runtimeHooksInstalled;
    Log("LUA_HOOK armed=1 state=0x%08X generation=%u freeze_generation=%u mode=%u mask=CALL",
        (unsigned)(ULONG_PTR)L, snapshot->generation, snapshot->freeze_generation,
        snapshot->global_mode);
    return true;
}

// Bind one frozen LSS session generation to the mission Lua VM that first reaches StartScript.
// A same-generation call from another VM is refused; silently copying the process-global tuple
// there would let a stale match selection leak across Lua states. A newer frozen generation is
// the completed-match boundary: retire our old hook if the engine is presenting the same live
// state, and drop old bookkeeping without dereferencing an earlier VM pointer otherwise.
bool BindMissionSessionToVm(void* L, const LssSessionStateV1* snapshot) {
    if (!L || !snapshot || !MissionSnapshotShapeValid(snapshot)) return false;
    if (g_sessionOwnerBound &&
        g_sessionOwnerGeneration == snapshot->generation &&
        g_sessionOwnerFreezeGeneration == snapshot->freeze_generation) {
        if (g_sessionOwnerState != L) {
            Log("SESSION_OWNER refused=cross_vm_same_generation owner=0x%08X requested=0x%08X "
                "generation=%u freeze_generation=%u preserved=1",
                (unsigned)(ULONG_PTR)g_sessionOwnerState, (unsigned)(ULONG_PTR)L,
                snapshot->generation, snapshot->freeze_generation);
            return false;
        }
        // Keep the original frozen tuple for this VM even if the provider is polled again.
        return true;
    }

    // Readiness is a property of this exact owner tuple, not of the process or VM alone.
    g_customPayloadReady = 0u;
    g_hostPayloadReadyMask = 0u;
    g_hostPaintReady = false;
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        g_guestPayloadReadyMask[g] = 0u;
        g_guestPaintReady[g] = false;
    }
    g_randomPaintReadyMask = 0u;
    memset(&g_activeHostBank, 0, sizeof(g_activeHostBank));
    g_activeHostQuery = ReadFrozenHostBankForSession(snapshot, &g_activeHostBank);
    if (g_activeHostQuery == LSS_FROZEN_HOST_QUERY_UNAVAILABLE)
        Log("HOST_PROFILE outcome=unavailable generation=%u freeze_generation=%u",
            snapshot->generation, snapshot->freeze_generation);
    for (unsigned g = 0u; g < kGuestCount; ++g) {
        memset(&g_activeGuestBank[g], 0, sizeof(g_activeGuestBank[g]));
        g_activeGuestQuery[g] = ReadFrozenGuestBankForSessionAt(g, snapshot, &g_activeGuestBank[g]);
        if (g_activeGuestQuery[g] == LSS_FROZEN_HOST_QUERY_UNAVAILABLE)
            Log(g == 0u ? "GUEST_PROFILE outcome=unavailable generation=%u freeze_generation=%u"
                        : "GUEST2_PROFILE outcome=unavailable generation=%u freeze_generation=%u",
                snapshot->generation, snapshot->freeze_generation);
    }
    InterlockedExchange(&g_loadoutReportStopped, 1);
    InterlockedExchange(&g_loadoutReportRegistered, 0);
    InterlockedExchange(&g_loadoutAllowedStopped, 1);
    InterlockedExchange(&g_loadoutAllowedRegistered, 0);
    g_loadoutAllowedOwnerState = 0;
    g_loadoutAllowedGeneration = 0u;
    g_loadoutAllowedFreezeGeneration = 0u;
    g_loadoutAllowedThreadId = 0u;
    g_loadoutAllowedCustomMask = 0u;

    const unsigned oldState = g_sessionOwnerBound ?
        (unsigned)(ULONG_PTR)g_sessionOwnerState : 0u;
    if (g_sessionOwnerBound) {
        const unsigned oldGeneration = g_sessionOwnerGeneration;
        const unsigned oldFreezeGeneration = g_sessionOwnerFreezeGeneration;
        if (g_runtimeHookState) {
            if (g_runtimeHookState == L) {
                PfnLuaHook current = g_luaGetHook ? g_luaGetHook(L) : 0;
                if (current == &OnLuaCallHook && g_luaSetHook) {
                    (void)g_luaSetHook(L, 0, 0, 0);
                    Log("LUA_HOOK retired=old_generation_same_vm state=0x%08X", (unsigned)(ULONG_PTR)L);
                } else {
                    Log("LUA_HOOK retirement_preserved=current_hook state=0x%08X hook=0x%08X",
                        (unsigned)(ULONG_PTR)L, (unsigned)(ULONG_PTR)current);
                }
            } else {
                // The old VM has completed by the time LSS session permits a fresh frozen generation.
                // Never call a Lua API through this saved address: the old state may be freed.
                Log("LUA_HOOK retired=completed_vm old_state=0x%08X new_state=0x%08X "
                    "old_generation=%u old_freeze_generation=%u",
                    (unsigned)(ULONG_PTR)g_runtimeHookState, (unsigned)(ULONG_PTR)L,
                    oldGeneration, oldFreezeGeneration);
            }
        }
    }

    g_runtimeHookState = 0;
    g_activeSession = *snapshot;
    g_sessionOwnerState = L;
    g_sessionOwnerGeneration = snapshot->generation;
    g_sessionOwnerFreezeGeneration = snapshot->freeze_generation;
    g_sessionOwnerBound = 1;
    g_sessionHookConsumed = 0;
    g_sessionHookEntries = 0;
    g_sessionBudgetRefused = 0;
    Log("SESSION_OWNER bound=1 state=0x%08X generation=%u freeze_generation=%u "
        "prior_state=0x%08X",
        (unsigned)(ULONG_PTR)L, snapshot->generation, snapshot->freeze_generation, oldState);
    return true;
}

// Remove local-only companion rows from stock Survive.players after native SetupPlayers runs.
// The modified LSS mission member already performs this admission in Lua; its RowSignal function
// marks that route so the runtime filter is not applied twice.
unsigned FilterStockSurvivePlayers(void* L, bool keepRow1, bool keepRow2) {
    const int entryTop = g_luaGetTop(L);
    g_luaGetField(L, kLuaGlobalsIndex, kSurviveTableName);
    const int surviveIndex = g_luaGetTop(L);
    if (g_luaType(L, surviveIndex) != kLuaTableType) {
        g_luaSetTop(L, entryTop);
        return 0u;
    }
    g_luaGetField(L, surviveIndex, kSurviveRowSignalName);
    const bool memberOwnsAdmission = g_luaType(L, -1) == kLuaFunctionType;
    g_luaSetTop(L, entryTop + 1);
    if (memberOwnsAdmission) {
        g_luaSetTop(L, entryTop);
        Log("LUA_SETUP filter=stock_member_already_owns_rows pruned=0");
        return 0u;
    }
    g_luaGetField(L, surviveIndex, kSurvivePlayersName);
    const int playersIndex = g_luaGetTop(L);
    if (g_luaType(L, playersIndex) != kLuaTableType) {
        g_luaSetTop(L, entryTop);
        Log("LUA_SETUP filter=players_table_missing pruned=0");
        return 0u;
    }
    unsigned length = g_luaObjLen(L, playersIndex);
    if (length > 3u) {
        g_luaSetTop(L, entryTop);
        Log("LUA_SETUP filter=players_shape_invalid length=%u pruned=0", length);
        return 0u;
    }
    unsigned pruned = 0u;
    for (int row = 3; row >= 2; --row) {
        const bool keep = row == 2 ? keepRow1 : keepRow2;
        if (keep || (unsigned)row > length) continue;
        for (unsigned at = (unsigned)row; at < length; ++at) {
            g_luaRawGetI(L, playersIndex, (int)at + 1);
            g_luaRawSetI(L, playersIndex, (int)at);
        }
        g_luaPushNil(L);
        g_luaRawSetI(L, playersIndex, (int)length);
        --length;
        ++pruned;
    }
    g_luaSetTop(L, entryTop);
    g_runtimeRowsPruned += pruned;
    Log("LUA_SETUP filter=stock_member rows_pruned=%u keep_ai1=%u keep_ai2=%u",
        pruned, keepRow1 ? 1u : 0u, keepRow2 ? 1u : 0u);
    return pruned;
}

// Restore the native function before invoking it. lua_call preserves stock Lua error propagation:
// any error unwinds through the same protected caller instead of becoming a successful return.
int __stdcall WrappedSetupPlayers(void* L) {
    const int argumentCount = g_luaGetTop(L);
    const bool keepRow1 = g_luaToBoolean(L, kLuaUpvalue2) != 0;
    const bool keepRow2 = g_luaToBoolean(L, kLuaUpvalue3) != 0;
    ++g_runtimeWrappersInstalled;

    g_luaGetField(L, kLuaGlobalsIndex, kSurviveTableName);
    const int surviveIndex = g_luaGetTop(L);
    if (g_luaType(L, surviveIndex) == kLuaTableType) {
        g_luaPushValue(L, kLuaUpvalue1);
        g_luaSetField(L, surviveIndex, kSurviveSetupPlayersName);
    }
    g_luaSetTop(L, argumentCount);

    g_luaPushValue(L, kLuaUpvalue1);
    g_luaInsert(L, 1);
    g_luaCall(L, argumentCount, kLuaMultRet);
    const int resultCount = g_luaGetTop(L);
    FilterStockSurvivePlayers(L, keepRow1, keepRow2);
    g_luaSetTop(L, resultCount);
    return resultCount;
}

void __stdcall OnLuaCallHook(void* L, void* ar) {
    if (!L || L != g_runtimeHookState ||
        !SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                             g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                             L, &g_activeSession)) return;
    const int entryTop = g_luaGetTop(L);
    if (!g_luaGetInfo(L, "f", ar)) {
        g_luaSetTop(L, entryTop);
        return;
    }
    const int calledFunction = entryTop + 1;
    g_luaGetField(L, kLuaGlobalsIndex, kSurviveTableName);
    const int surviveIndex = entryTop + 2;
    if (g_luaType(L, surviveIndex) != kLuaTableType) {
        g_luaSetTop(L, entryTop);
        return;
    }
    g_luaGetField(L, surviveIndex, kSurviveInitializeName);
    const bool target = g_luaType(L, -1) == kLuaFunctionType &&
                        g_luaRawEqual(L, calledFunction, -1) != 0;
    g_luaSetTop(L, entryTop);
    if (!target) return;

    // One shot and disarmed before Initialize's first bytecode instruction.
    g_luaSetHook(L, 0, 0, 0);
    g_runtimeHookState = 0;
    g_sessionHookConsumed = 1;
    if (!MissionSnapshotShapeValid(&g_activeSession)) {
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("LUA_HOOK target=Initialize outcome=snapshot_invalid writes=0");
        return;
    }
    if (HasConfiguredReceiver(&g_activeSession)) {
        if (g_customPayloadReady &&
            SessionOwnerMatches(g_sessionOwnerBound != 0u, g_sessionOwnerState,
                                g_sessionOwnerGeneration, g_sessionOwnerFreezeGeneration,
                                L, &g_activeSession)) {
            if (RegisterConfiguredLoadoutCallbacks(L, (unsigned)entryTop, &g_activeSession)) {
                if (!EvaluateConfiguredLoadoutReceiver(L, (unsigned)entryTop, &g_activeSession))
                    ClearConfiguredLoadoutCallbacks(L, (unsigned)entryTop, "receiver_install_failed");
            }
        } else {
            InterlockedExchange(&g_loadoutReportStopped, 1);
            InterlockedExchange(&g_loadoutReportRegistered, 0);
            InterlockedExchange(&g_loadoutAllowedStopped, 1);
            InterlockedExchange(&g_loadoutAllowedRegistered, 0);
            Log("LUA_RECEIVER outcome=refused reason=current_payload_binding_missing fallback=stock "
                "state=0x%08X generation=%u freeze_generation=%u",
                (unsigned)(ULONG_PTR)L, g_activeSession.generation,
                g_activeSession.freeze_generation);
        }
    }
    if (g_activeSession.global_mode == LSS_MODE_AI &&
        (g_activeSession.slots[0].kind == LSS_SLOT_AI_RANDOM ||
         g_activeSession.slots[0].kind == LSS_SLOT_AI_CUSTOM ||
         g_activeSession.slots[1].kind == LSS_SLOT_AI_RANDOM ||
         g_activeSession.slots[1].kind == LSS_SLOT_AI_CUSTOM)) {
        InstallAiCompanionTactics(L, (unsigned)entryTop);
    }

    g_luaGetField(L, kLuaGlobalsIndex, kSurviveTableName);
    const int targetSurvive = g_luaGetTop(L);
    if (g_luaType(L, targetSurvive) != kLuaTableType) {
        g_luaSetTop(L, entryTop);
        Log("LUA_HOOK target=Initialize outcome=survive_table_missing writes=0");
        return;
    }
    g_luaGetField(L, targetSurvive, kSurviveSetupPlayersName);
    if (g_luaType(L, -1) != kLuaFunctionType) {
        g_luaSetTop(L, entryTop);
        Log("LUA_HOOK target=Initialize outcome=setupplayers_missing writes=0");
        return;
    }
    const bool keepRow1 = g_activeSession.slots[0].kind == LSS_SLOT_AI_RANDOM ||
                          g_activeSession.slots[0].kind == LSS_SLOT_AI_CUSTOM ||
                          g_activeSession.slots[0].kind == LSS_SLOT_HUMAN;
    const bool keepRow2 = g_activeSession.slots[1].kind == LSS_SLOT_AI_RANDOM ||
                          g_activeSession.slots[1].kind == LSS_SLOT_AI_CUSTOM ||
                          g_activeSession.slots[1].kind == LSS_SLOT_HUMAN;
    g_luaPushBoolean(L, keepRow1);
    g_luaPushBoolean(L, keepRow2);
    g_luaPushCClosure(L, &WrappedSetupPlayers, 3);
    g_luaSetField(L, targetSurvive, kSurviveSetupPlayersName);
    g_luaSetTop(L, entryTop);
    Log("LUA_HOOK target=Initialize outcome=setupplayers_wrapped mode=%u ai1=%u ai2=%u stock_error_semantics=lua_call",
        g_activeSession.global_mode, keepRow1 ? 1u : 0u, keepRow2 ? 1u : 0u);
}

// THE HOOK BODY. Called with ECX = the `Scar*` (this is a thiscall-shaped call through the
// IAT slot, so the fastcall convention above IS the engine's own calling convention: the
// first pointer argument in ECX and no stack arguments).
bool __fastcall OnStartScript(void* scar) {
#if defined(LSS_UNIFIED_RUNTIME)
    // Once cancellation is requested, newly entered engine calls take the
    // original path; the image stays pinned while an earlier call may finish.
    if (RuntimeStopRequested()) return g_origStartScript(scar);
#endif
    const unsigned n = ++g_hookEntries;

    LssSessionStateV1 session;
    const char* sessionReason = "";
    if (!ReadFrozenLocalSession(&session, &sessionReason)) {
        g_customPayloadReady = 0u;
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        if (lstrcmpA(g_lastSessionGate, sessionReason) != 0) {
            Log("SESSION_GATE outcome=stock_passthrough reason=%s", sessionReason);
            g_lastSessionGate = sessionReason;
        }
        return g_origStartScript(scar);
    }
    g_lastSessionGate = "";

    unsigned holder = 0, lc = 0, L = 0, top = 0, topRaw = 0, baseRaw = 0, globalsType = 0;
    int topType = kLuaTypeNone;
    bool write = false;

    // GUARD-BEGIN state_absent
    // Resolve the state through all three native ownership levels:
    //   `[scar]`        = the Scar's own holder (`Scar::Scar` zeroes the flags at +0x30/+0x31);
    //   `[holder]`      = the `LuaConfig*` - that IS `Scar::GetState()`'s return value, whose
    //                     export is `?GetState@Scar@@QAEPAVLuaConfig@@XZ`;
    //   `LuaConfig::GetState` (RVA 0x5240, `mov eax,[ecx]; ret`) = the `lua_State*`.
    if (!g_luaGetState || !g_luaGetTop || !g_luaType || !g_luaSetTop || !g_luaPushValue) {
        Refuse(kRefStateAbsent,
               "the engine accessors were never resolved (`setter_symbols` has not run)");
        return g_origStartScript(scar);
    }
    if (!ReadU32((unsigned)(ULONG_PTR)scar, &holder) || !holder ||
        !ReadU32(holder, &lc) || !lc) {
        char d[160];
        wsprintfA(d, "scar=0x%08X holder=0x%08X lua_config=0x%08X",
                  (unsigned)(ULONG_PTR)scar, holder, lc);
        Refuse(kRefStateAbsent, d);
        return g_origStartScript(scar);
    }
    L = (unsigned)(ULONG_PTR)g_luaGetState((void*)lc);
    if (!L) {
        char d[160];
        wsprintfA(d, "scar=0x%08X holder=0x%08X lua_config=0x%08X state=0x%08X",
                  (unsigned)(ULONG_PTR)scar, holder, lc, L);
        Refuse(kRefStateAbsent, d);
        return g_origStartScript(scar);
    }
    // GUARD-END state_absent

    Log("HOOK scar=0x%08X holder=0x%08X lua_config=0x%08X state=0x%08X entry=%u",
        (unsigned)(ULONG_PTR)scar, holder, lc, L, n);

    // GUARD-BEGIN state_globals_not_table
    // index2adr resolves LUA_GLOBALSINDEX to L+0x48; its TValue tag at +0x08
    // must be a table. Refuse other objects before accessing the stack.
    const bool globalsRead = ReadU32(L + kStateGlobalsOff + kTValueTagOff, &globalsType);
    if (!globalsRead || (int)globalsType != kLuaTableType) {
        char d[192];
        wsprintfA(d, "state=0x%08X globals_cell=0x%08X readable=%u type=%d want_type=%d",
                  L, L + kStateGlobalsOff + kTValueTagOff, globalsRead ? 1u : 0u,
                  (int)globalsType, kLuaTableType);
        Refuse(kRefStateGlobals, d);
        return g_origStartScript(scar);
    }
    // GUARD-END state_globals_not_table

    // GUARD-BEGIN state_stack_shape
    // The engine's own `_lua_gettop@4` (RVA 0xA701) IS `(top - base) >> 4` over the state's own
    // two fields, so the module reads those fields itself, requires them to describe a stack a
    // `lua_State` can have, and CROSS-CHECKS the engine's accessor against its own reading: two
    // independent derivations of one fact, and a disagreement is a refusal
    // before any stack cell is touched.
    const bool stackRead = ReadU32(L + kStateTopOff, &topRaw) &&
                           ReadU32(L + kStateBaseOff, &baseRaw);
    const int topCount = g_luaGetTop((void*)L);
    const unsigned depth = stackRead ? (topRaw - baseRaw) / kTValueBytes : 0u;
    if (!stackRead || !StackShapeOk(baseRaw, topRaw, kStackSlotsMax) ||
        topCount < 0 || (unsigned)topCount != depth) {
        char d[224];
        wsprintfA(d, "state=0x%08X top=0x%08X base=0x%08X depth=%u gettop=%d max=%u",
                  L, topRaw, baseRaw, depth, topCount, kStackSlotsMax);
        Refuse(kRefStateStack, d);
        return g_origStartScript(scar);
    }
    top = (unsigned)topCount;
    // Validate the cells at top and top - 16 before a push or lua_type(L,-1).
    // Never query -1 on an empty stack: index2adr does not bound-check that index.
    Log("STACK state=0x%08X top=%u base=0x%08X bytes=%u globals_cell=0x%08X globals_type=%u "
        "max_slots=%u",
        L, top, baseRaw, topRaw - baseRaw, L + kStateGlobalsOff + kTValueTagOff, globalsType,
        kStackSlotsMax);
    // GUARD-END state_stack_shape

    if (!BindMissionSessionToVm((void*)L, &session)) {
        Log("SESSION_GATE outcome=stock_passthrough reason=vm_owner_mismatch "
            "generation=%u freeze_generation=%u state=0x%08X",
            session.generation, session.freeze_generation, L);
        return g_origStartScript(scar);
    }
    // BindMissionSessionToVm keeps the first tuple for this VM and generation. Use that stable
    // copy for both per-row publication and the later Initialize wrapper.
    session = g_activeSession;
    if (!FillKindsFromSession(&session)) {
        g_customPayloadReady = 0u;
        InterlockedExchange(&g_loadoutReportStopped, 1);
        InterlockedExchange(&g_loadoutReportRegistered, 0);
        InterlockedExchange(&g_loadoutAllowedStopped, 1);
        InterlockedExchange(&g_loadoutAllowedRegistered, 0);
        Log("SESSION_GATE outcome=stock_passthrough reason=session_kind_conversion_failed");
        return g_origStartScript(scar);
    }

    // This is a per-frozen-generation safety budget. Non-local launches do not consume it, and
    // a fresh LSS session freeze rearms it after the prior mission has completed.
    // GUARD-BEGIN hook_budget
    const unsigned sessionEntry = ++g_sessionHookEntries;
    if (sessionEntry > kHookBudget) {
        if (!g_sessionBudgetRefused) {
            char d[96];
            wsprintfA(d, "generation_entries=%u budget=%u generation=%u freeze_generation=%u",
                      sessionEntry, kHookBudget, session.generation, session.freeze_generation);
            Refuse(kRefHookBudget, d);
            g_sessionBudgetRefused = 1u;
        }
        return g_origStartScript(scar);
    }
    // GUARD-END hook_budget

    // The stock UI-only mount has the byte-native mission member. Its SetupPlayers filter is
    // attached later when the call hook sees Survive.Initialize. The existing LSS mission member
    // consumes these same per-row globals, and RowSignal detection prevents a second filter.
    (void)ArmMissionSetupFilter((void*)L, &session);

    // ---- the mode decision: the frozen LSS session snapshot decides ----------------
    Log("SESSION generation=%u freeze_generation=%u phase=%u start_kind=%u global_mode=%u "
        "validity=0x%X ai1=%s(%s) ai2=%s(%s)",
        session.generation, session.freeze_generation, session.phase, session.start_kind,
        session.global_mode, session.validity,
        g_kind[0].raw[0] ? g_kind[0].raw : "-", g_kind[0].src,
        g_kind[1].raw[0] ? g_kind[1].raw : "-", g_kind[1].src);
    write = SessionNeedsHostOnly(&session);
    const char* storeReason = write ? "" : "local_ai_rows";
    Log("DECISION write=%u reason=%s ai1=%s ai2=%s global=%s",
        write ? 1u : 0u, write ? "(solo)" : storeReason,
        KindToken(g_kind[0].kind), KindToken(g_kind[1].kind), kGlobalName);

    if (!write) {
        // For a mixed AI/OPEN composition the boolean is not written. Publish each
        // recognized row before recording the store refusal; unrecognized declarations
        // publish nothing and leave the member's hostOnly fallback intact.
        // THE DEPTH IS THE ENGINE'S OWN, IN SLOTS: `top` is `lua_gettop`'s count, which
        // `state_stack_shape` has just cross-checked against the state's own `top`/`base`
        // fields. It is NOT the raw pointer `topRaw` - `lua_settop` takes an index, and handing
        // it an address would grow the mission stack to an invalid depth.
        PublishRows((void*)lc, (void*)L, top);
        const bool payloadReady = PublishCustomLoadouts((void*)lc, (void*)L, top, &session);
        Log("CUSTOM_PUBLISH_BINDING ready=%u generation=%u freeze_generation=%u",
            payloadReady ? 1u : 0u, session.generation, session.freeze_generation);
        Refuse(storeReason, "the store does not declare the host-only composition");
        Log("HOOKDONE wrote=0 outcome=(none) setter_calls=0 own_push=0 pushes=0 pops=0 "
            "order=write_before_original=1");
        return g_origStartScript(scar);
    }

    // GUARD-BEGIN state_top_unwritable
    // The next thing that happens on this path is the engine touching the stack: this module
    // reads the cell at `top - 16` (`lua_type(L,-1)`, only when the stack is not empty), then
    // pushes onto `top` - its own `LUA_GLOBALSINDEX` push, then `PushTableGlobals`' and
    // `SetBoolean`'s. Both cells are pointers the module READ, not ones it derived, so both are
    // measured first. A wild read or a wild write inside the mission's own state is the one
    // outcome worse than a refusal.
    const bool topCellOk = TopCellWritable(topRaw);
    const bool readCellOk = (top == 0u) || TopCellWritable(topRaw - kTValueBytes);
    if (!topCellOk || !readCellOk) {
        char d[160];
        wsprintfA(d, "state=0x%08X top=0x%08X depth=%u push_cell=%u read_cell=%u",
                  L, topRaw, depth, topCellOk ? 1u : 0u, readCellOk ? 1u : 0u);
        Refuse(kRefTopUnwritable, d);
        Log("HOOKDONE wrote=0 outcome=(none) setter_calls=0 own_push=0 pushes=0 pops=0 "
            "order=write_before_original=1");
        return g_origStartScript(scar);
    }
    // GUARD-END state_top_unwritable

    // The top cell is committed writable, so reading `-1` cannot fault: this is where the
    // module asks what the world is (a table already there, or nothing usable).
    if (top >= 1u) topType = g_luaType((void*)L, -1);
    Log("TOPCELL state=0x%08X top=%u toptype=%d table_present=%u", L, top, topType,
        TopIsTable((int)top, topType) ? 1u : 0u);

    // ---- THE INVARIANT IS CREATED, NOT ASSUMED -------------------------------
    // The measured world is decided HERE and the record says which one it was (`own_push=`).
    // If a table is already on top - the recipe's premise, and a synthetic fixture - nothing of
    // ours is pushed; if it is not, the module pushes `LUA_GLOBALSINDEX` with the engine's OWN
    // primitive (`_lua_pushvalue@8`, RVA 0xA888: the function `PushTableGlobals` itself calls at
    // 0x3448 and the constructor at 0x2896). `PushTableGlobals` and `PopTable` may NOT be that
    // call: both begin with the `lua_type(L,-1)==5` test and reach `Debug.dll!Fatalf` without it.
    const unsigned savedTop = top;      // the ENTRY depth, validated by `state_stack_shape`
    unsigned ownPush = 0;
    unsigned pushesThis = 0, popsThis = 0;

    // GUARD-BEGIN globals_push_not_table
    if (!TopIsTable((int)top, topType)) {
        g_luaPushValue((void*)L, kLuaGlobalsIndex);
        ++g_stackPushes; ++pushesThis; ownPush = 1;
        const int pushedTop = g_luaGetTop((void*)L);
        const int pushedType = (pushedTop >= 1) ? g_luaType((void*)L, -1) : kLuaTypeNone;
        if (!TopIsTable(pushedTop, pushedType)) {
            char d[192];
            wsprintfA(d, "state=0x%08X top=%d type=%d want_top=%u want_type=%d pushes=%u",
                      L, pushedTop, pushedType, top + 1u, kLuaTableType, g_stackPushes);
            // NOTHING IS CALLED: from here every engine function of the recipe would run its
            // fatal guard. The depth goes back EXACTLY where it was found, by the validated
            // absolute index, whether or not the push landed.
            g_luaSetTop((void*)L, (int)savedTop);
            Refuse(kRefPushNotTable, d);
            Log("HOOKDONE wrote=0 outcome=(none) setter_calls=0 own_push=1 pushes=%u pops=0 "
                "restored_to_entry=1 order=write_before_original=1", g_stackPushes);
            return g_origStartScript(scar);
        }
    }
    // GUARD-END globals_push_not_table

    // ---- the write ----------------------------------------------------------
    CallSetter((void*)lc);

    // The readback: the GLOBAL, through the same index the mission's script reads, and then the
    // stack put back exactly as it was found - by COUNTED RELATIVE POPS, so the undo never
    // depends on an absolute depth.
    g_luaGetField((void*)L, kLuaGlobalsIndex, kGlobalName);
    ++g_stackPushes; ++pushesThis;              // the value `lua_getfield` just pushed
    const int readType = g_luaType((void*)L, -1);
    const int readBool = g_luaToBoolean((void*)L, -1);
    const unsigned topAfterSet = (unsigned)g_luaGetTop((void*)L);
    PopOwn((void*)L); ++popsThis;               // the readback's own value
    if (ownPush) { PopOwn((void*)L); ++popsThis; }
    const unsigned topRestored = (unsigned)g_luaGetTop((void*)L);

    const char* outcome = ClassifyReadback(readType, readBool);
    if (lstrcmpA(outcome, kOutWritten) == 0) ++g_outWritten;
    else if (lstrcmpA(outcome, kOutRefusedByType) == 0) ++g_outRefusedByType;
    else if (lstrcmpA(outcome, kOutNotLanded) == 0) ++g_outNotLanded;
    else ++g_outMismatch;
    ++g_writes;

    // The counter is the proof and the absolute net is the belt: `pushesThis == popsThis`
    // (ownPush + 1) says every value this module pushed came back off, and if the engine's own
    // accessor still disagrees with the entry depth the module puts it back with the index
    // `state_stack_shape` validated and says so rather than leaving it shifted.
    const unsigned poppedOk = (topRestored == savedTop) ? 1u : 0u;
    if (!poppedOk) g_luaSetTop((void*)L, (int)savedTop);

    Log("WRITE global=%s value=%d setter_calls=3 outcome=%s readtype=%d readbool=%d "
        "top_before=%u top_before_type=%d own_push=%u top_after_set=%u top_restored=%u "
        "pushes=%u pops=%u popped_ok=%u scratch_table=0",
        kGlobalName, kGlobalValue, outcome, readType, readBool,
        savedTop, topType, ownPush, topAfterSet, topRestored, pushesThis, popsThis, poppedOk);
    Log("HOOKDONE wrote=1 outcome=%s setter_calls=3 own_push=%u pushes=%u pops=%u popped_ok=%u "
        "order=write_before_original=1", outcome, ownPush, pushesThis, popsThis, poppedOk);
    // ... AND THE PER-ROW SIGNALS, IN A SECOND BRACKET OF THE SAME RECIPE. This runs on BOTH
    // paths - here after the boolean landed, and on the `!write` path above - so a mixed
    // composition (where the boolean is ABSENT by construction) is described row by row. The
    // depth it starts from is the one `state_stack_shape` validated, and it puts it back itself.
    PublishRows((void*)lc, (void*)L, savedTop);
    const bool payloadReady = PublishCustomLoadouts((void*)lc, (void*)L, savedTop, &session);
    Log("CUSTOM_PUBLISH_BINDING ready=%u generation=%u freeze_generation=%u",
        payloadReady ? 1u : 0u, session.generation, session.freeze_generation);
    return g_origStartScript(scar);
}

// The rest of the guard chain: what must hold BEFORE the slot may be pointed at the thunk.
bool PreflightSlot() {
    // DOW2.exe's identity. The main module is the only module whose base the pins name.
    HMODULE exe = GetModuleHandleA(0);
    PeFacts exeFacts;
    if (!PeFactsOf(exe, &exeFacts)) {
        char d[128];
        wsprintfA(d, "base=0x%08X pe=unreadable", (unsigned)(ULONG_PTR)exe);
        GuardFail(kRefIdentity, d);
        return false;
    }
    g_moduleBase = exeFacts.base;
    // GUARD-BEGIN identity
    if (exeFacts.base != kImageBase || exeFacts.machine != kPeMachine) {
        char d[128];
        wsprintfA(d, "base=0x%08X want=0x%08X machine=0x%04X want=0x%04X",
                  exeFacts.base, kImageBase, exeFacts.machine, kPeMachine);
        GuardFail(kRefIdentity, d);
        return false;
    }
    // GUARD-END identity

    // GUARD-BEGIN pe_fields
    if (exeFacts.timeDateStamp != kTimeDateStamp || exeFacts.sizeOfImage != kSizeOfImage) {
        char d[160];
        wsprintfA(d, "time=0x%08X want=0x%08X size=0x%08X want=0x%08X",
                  exeFacts.timeDateStamp, kTimeDateStamp, exeFacts.sizeOfImage, kSizeOfImage);
        GuardFail(kRefPeFields, d);
        return false;
    }
    // GUARD-END pe_fields

    // GUARD-BEGIN engine_modules
    HMODULE sim = GetModuleHandleA(kSimModuleName);
    HMODULE lua = GetModuleHandleA(kLuaModuleName);
    PeFacts simFacts, luaFacts;
    if (!sim || !lua || !PeFactsOf(sim, &simFacts) || !PeFactsOf(lua, &luaFacts)) {
        char d[160];
        wsprintfA(d, "sim=0x%08X lua=0x%08X", (unsigned)(ULONG_PTR)sim, (unsigned)(ULONG_PTR)lua);
        GuardFail(kRefEngineModules, d);
        return false;
    }
    if (simFacts.timeDateStamp != kSimTimeDateStamp || simFacts.sizeOfImage != kSimSizeOfImage ||
        luaFacts.timeDateStamp != kLuaTimeDateStamp || luaFacts.sizeOfImage != kLuaSizeOfImage) {
        char d[200];
        wsprintfA(d, "sim_time=0x%08X want=0x%08X sim_size=0x%08X want=0x%08X lua_time=0x%08X want=0x%08X lua_size=0x%08X want=0x%08X",
                  simFacts.timeDateStamp, kSimTimeDateStamp, simFacts.sizeOfImage, kSimSizeOfImage,
                  luaFacts.timeDateStamp, kLuaTimeDateStamp, luaFacts.sizeOfImage, kLuaSizeOfImage);
        GuardFail(kRefEngineModules, d);
        return false;
    }
    g_simBase = simFacts.base;
    g_luaBase = luaFacts.base;
    // GUARD-END engine_modules

    // GUARD-BEGIN setter_symbols
    void* p1 = 0; void* p2 = 0; void* p3 = 0; void* p4 = 0; void* p5 = 0;
    void* p6 = 0; void* p7 = 0; void* p8 = 0; void* p9 = 0; void* p10 = 0;
    void* p11 = 0; void* p12 = 0; void* p13 = 0; void* p14 = 0;
    if (!ResolveLua(kLuaPushTableGlobalsName, kRvaPushTableGlobals, kSigPushTableGlobals,
                    sizeof(kSigPushTableGlobals), &p1) ||
        !ResolveLua(kLuaLCSetBoolName, kRvaLCSetBool, kSigLCSetBool, sizeof(kSigLCSetBool), &p2) ||
        !ResolveLua(kLuaPopTableName, kRvaPopTable, kSigPopTable, sizeof(kSigPopTable), &p3) ||
        !ResolveLua(kLuaGetTopName, kRvaLuaGetTop, kSigLuaGetTop, sizeof(kSigLuaGetTop), &p4) ||
        !ResolveLua(kLuaTypeName, kRvaLuaType, kSigLuaType, sizeof(kSigLuaType), &p5) ||
        !ResolveLua(kLuaToBooleanName, kRvaLuaToBoolean, kSigLuaToBoolean, sizeof(kSigLuaToBoolean), &p6) ||
        !ResolveLua(kLuaSetTopName, kRvaLuaSetTop, kSigLuaSetTop, sizeof(kSigLuaSetTop), &p7) ||
        !ResolveLua(kLuaGetFieldName, kRvaLuaGetField, kSigLuaGetField, sizeof(kSigLuaGetField), &p8) ||
        !ResolveLua(kLuaGetStateName, kRvaGetState, kSigGetState, sizeof(kSigGetState), &p9) ||
        !ResolveLua(kLuaPushValueName, kRvaLuaPushValue, kSigLuaPushValue,
                    sizeof(kSigLuaPushValue), &p10) ||
        !ResolveLua(kLuaLCSetStringName, kRvaLCSetString, kSigLCSetString,
                    sizeof(kSigLCSetString), &p11) ||
        !ResolveLua(kLuaToLStringName, kRvaLuaToLString, kSigLuaToLString,
                    sizeof(kSigLuaToLString), &p12) ||
        !ResolveLua(kLuaLLoadBufferName, kRvaLuaLLoadBuffer, kSigLuaLLoadBuffer,
                    sizeof(kSigLuaLLoadBuffer), &p13) ||
        !ResolveLua(kLuaPCallName, kRvaLuaPCall, kSigLuaPCall,
                    sizeof(kSigLuaPCall), &p14) ||
        !ResolveMissionLuaSymbols()) {
        GuardFail(kRefSetterSymbols, "one or more LuaConfig read/write symbols differ from the pins");
        return false;
    }
    g_pushTableGlobals = (PfnTableOp)p1;
    g_lcSetBool        = (PfnLCSetBool)p2;
    g_popTable         = (PfnTableOp)p3;
    g_luaGetTop        = (PfnLuaGetTop)p4;
    g_luaType          = (PfnLuaType)p5;
    g_luaToBoolean     = (PfnLuaToBoolean)p6;
    g_luaSetTop        = (PfnLuaSetTop)p7;
    g_luaGetField      = (PfnLuaGetField)p8;
    g_luaGetState      = (PfnLuaGetState)p9;   // LuaConfig -> lua_State, the THIRD dereference
    g_luaPushValue     = (PfnLuaPushValue)p10; // the invariant creator (no fatal guard)
    g_lcSetString      = (PfnLCSetString)p11;
    g_luaToLString     = (PfnLuaToLString)p12;
    g_luaLLoadBuffer   = (PfnLuaLLoadBuffer)p13;
    g_luaPCall         = (PfnLuaPCall)p14;
    // GUARD-END setter_symbols

    // The static verifier binds DOW2.exe's exact import name to this export/RVA. At runtime,
    // keep GetProcAddress as a consistency check when available, then validate the loaded
    // module's bytes at the pinned RVA. A missing name lookup may use that validated address;
    // the later slot_value_foreign guard still requires the loader's IAT value to match it.
    // GUARD-BEGIN sim_startscript_binding
    void* simStartByName = (void*)GetProcAddress(sim, kSimStartScriptName);
    const unsigned startVa = g_simBase + kSimStartScriptRva;
    if (simStartByName && (unsigned)(ULONG_PTR)simStartByName != startVa) {
        char d[128];
        wsprintfA(d, "start_script=0x%08X want=0x%08X",
                  (unsigned)(ULONG_PTR)simStartByName, startVa);
        GuardFail(kRefStartScriptBinding, d);
        return false;
    }
    unsigned char startBytes[sizeof(kSimStartScriptBytes)] = { 0 };
    const bool startReadable = ReadBytes(startVa, startBytes, sizeof(startBytes));
    if (!startReadable || !StartScriptBytesOk(startBytes, sizeof(startBytes))) {
        char d[192];
        wsprintfA(d, "name_lookup=%s entry_read=%u entry=%02X%02X%02X%02X%02X%02X%02X%02X",
                  simStartByName ? "matched" : "null_fallback", startReadable ? 1u : 0u,
                  (unsigned)startBytes[0], (unsigned)startBytes[1],
                  (unsigned)startBytes[2], (unsigned)startBytes[3],
                  (unsigned)startBytes[4], (unsigned)startBytes[5],
                  (unsigned)startBytes[6], (unsigned)startBytes[7]);
        GuardFail(kRefStartScriptBinding, d);
        return false;
    }
    g_origStartScript = (PfnStartScript)(ULONG_PTR)startVa;
    Log("STARTSCRIPT_RESOLUTION name_lookup=%s source=validated_rva address=0x%08X",
        simStartByName ? "matched" : "null_fallback", startVa);
    // GUARD-END sim_startscript_binding

    // GUARD-BEGIN site_bytes
    unsigned char site[sizeof(kSiteBytes)];
    if (!ReadBytes(kSiteVa, site, sizeof(site)) || !SiteBytesOk(site, sizeof(site))) {
        char d[160];
        wsprintfA(d, "site=0x%08X bytes=%02X%02X%02X%02X%02X%02X", kSiteVa,
                  site[0], site[1], site[2], site[3], site[4], site[5]);
        GuardFail(kRefSiteBytes, d);
        return false;
    }
    // GUARD-END site_bytes

    // GUARD-BEGIN slot_value_foreign
    unsigned slot = 0;
    if (!ReadU32(kSlotVa, &slot)) {
        GuardFail(kRefSlotValue, "the IAT slot is unreadable");
        return false;
    }
    g_lastSlotSeen = slot;
    if (slot == (unsigned)(ULONG_PTR)&OnStartScript) {
        Log("ALREADY slot=0x%08X already holds this module's thunk", kSlotVa);
        g_hooked = true;
        g_installed = true;      // the hook is in place: a second SsInstall() is not a refusal
        return false;
    }
    if (!SlotValueOk(g_simBase, slot)) {
        char d[160];
        wsprintfA(d, "slot=0x%08X value=0x%08X want=0x%08X sim_base=0x%08X",
                  kSlotVa, slot, g_simBase + kSimStartScriptRva, g_simBase);
        GuardFail(kRefSlotValue, d);
        return false;
    }
    g_slotBefore = slot;
    // GUARD-END slot_value_foreign
    return true;
}

// Change protection, write the IAT slot, and verify the value by read-back.
bool WriteSlot() {
    // GUARD-BEGIN slot_protect
    DWORD old = 0;
    if (!VirtualProtect((void*)kSlotVa, 4, PAGE_READWRITE, &old)) {
        char d[96];
        wsprintfA(d, "slot=0x%08X err=%lu", kSlotVa, (unsigned long)GetLastError());
        GuardFail(kRefSlotProtect, d);
        return false;
    }
    // GUARD-END slot_protect

    *(volatile unsigned*)kSlotVa = (unsigned)(ULONG_PTR)&OnStartScript;
    unsigned readBack = 0;
    ReadU32(kSlotVa, &readBack);
    VirtualProtect((void*)kSlotVa, 4, old, &old);
    unsigned afterRestore = 0;
    ReadU32(kSlotVa, &afterRestore);

    // GUARD-BEGIN slot_readback
    if (readBack != (unsigned)(ULONG_PTR)&OnStartScript ||
        afterRestore != (unsigned)(ULONG_PTR)&OnStartScript) {
        // Put the original back and say so: a slot that does not hold what was written is
        // not a hook, and leaving a half-written slot behind would be worse than refusing.
        DWORD o2 = 0;
        if (VirtualProtect((void*)kSlotVa, 4, PAGE_READWRITE, &o2)) {
            *(volatile unsigned*)kSlotVa = g_slotBefore;
            VirtualProtect((void*)kSlotVa, 4, o2, &o2);
        }
        char d[192];
        wsprintfA(d, "slot=0x%08X wrote=0x%08X readback=0x%08X after_protect_restore=0x%08X restored=0x%08X",
                  kSlotVa, (unsigned)(ULONG_PTR)&OnStartScript, readBack, afterRestore, g_slotBefore);
        GuardFail(kRefSlotReadback, d);
        return false;
    }
    // GUARD-END slot_readback

    g_slotAfter = afterRestore;
    g_hooked = true;
    Log("INSTALLED slot=0x%08X old=0x%08X new=0x%08X readback=0x%08X site=0x%08X protect_ok=1",
        kSlotVa, g_slotBefore, (unsigned)(ULONG_PTR)&OnStartScript, afterRestore, kSiteVa);
    return true;
}

bool Install() {
    ++g_installs;
    LogInit();
    // LOG BOUNDARY: `own_dir_steam=1` says the path
    // this module armed carries a Steam component AND was accepted because it is the module's OWN
    // directory; `own_dir_steam=0` says the armed path carries no Steam component at all.  A refusal
    // never reaches this line: it leaves the path empty and the module silent.
    Log("LOG_BOUNDARY own_dir_steam=%u path=%s (a path carrying \\steamapps\\ or \\steam\\ is refused "
        "UNLESS it is inside this module's own directory; every "
        "other Steam path is refused before any write)",
        g_logOwnDirSteam, g_logPath[0] ? g_logPath : "(none)");
    if (g_installed) { Log("ALREADY install=1"); return true; }

    // GUARD-BEGIN disabled
    SwitchRead();
    Log("SWITCH enable=%u path=%s tested=%s", g_switchOn ? 1u : 0u,
        g_switchPath[0] ? g_switchPath : "(unresolved)", g_configSeamPath[0] ? "(seam)" : kConfigRelPath);
    if (!g_switchOn) {
        Refuse(kRefDisabled, "the carrier is not armed (compiled default 0)");
        return false;
    }
    // GUARD-END disabled

    if (!PreflightSlot()) {
        // `PreflightSlot` sets `g_installed` on the one path that is NOT a refusal - the slot
        // already holding this module's thunk - so a repeated install answers "already" rather
        // than reporting a failure it did not have.
        if (g_installed) { Log("ALREADY install=1"); return true; }
        return false;
    }
    if (!WriteSlot()) return false;
    g_installed = true;
    Log("SUMMARY installs=%u refusals=%u guards=%u hooks=%u writes=%u written=%u "
        "refused_by_type=%u write_not_landed=%u readback_mismatch=%u slot=0x%08X",
        g_installs, g_refusals, g_guards, g_hookEntries, g_writes, g_outWritten,
        g_outRefusedByType, g_outNotLanded, g_outMismatch, kSlotVa);
    return true;
}

bool Uninstall() {
    g_customPayloadReady = 0u;
    InterlockedExchange(&g_loadoutReportStopped, 1);
    InterlockedExchange(&g_loadoutReportRegistered, 0);
    InterlockedExchange(&g_loadoutAllowedStopped, 1);
    InterlockedExchange(&g_loadoutAllowedRegistered, 0);
    if (!g_hooked) { Log("UNINSTALL nothing hooked"); return true; }
    // GUARD-BEGIN slot_restore
    unsigned now = 0;
    if (!ReadU32(kSlotVa, &now)) { Log("UNINSTALL slot unreadable"); return false; }
    if (now != (unsigned)(ULONG_PTR)&OnStartScript) {
        // Somebody else owns the slot now: never write over a third party's hook.
        Log("UNINSTALL slot=0x%08X holds 0x%08X, not this module's thunk: left alone", kSlotVa, now);
        g_hooked = false;
        return false;
    }
    DWORD old = 0;
    if (!VirtualProtect((void*)kSlotVa, 4, PAGE_READWRITE, &old)) {
        Log("UNINSTALL VirtualProtect failed err=%lu", (unsigned long)GetLastError());
        return false;
    }
    *(volatile unsigned*)kSlotVa = g_slotBefore;
    unsigned back = 0;
    ReadU32(kSlotVa, &back);
    VirtualProtect((void*)kSlotVa, 4, old, &old);
    // GUARD-END slot_restore
    g_hooked = false;
    g_installed = false;
    ++g_uninstalls;
    Log("UNINSTALLED slot=0x%08X restored=0x%08X readback=0x%08X ok=%u",
        kSlotVa, g_slotBefore, back, (back == g_slotBefore) ? 1u : 0u);
    return back == g_slotBefore;
}

void LogSummary() {
    Log("SUMMARY installs=%u uninstalls=%u refusals=%u guards=%u hooks=%u writes=%u "
        "written=%u refused_by_type=%u write_not_landed=%u readback_mismatch=%u "
        "stack_pushes=%u stack_pops=%u store_reads=%u store_unreadable=%u installed=%u "
        "hooked=%u last_refusal=%s row_calls=%u row_bools=%u row_published=%u row_pushes=%u "
        "row_pops=%u row_refusals=%u lua_hooks_armed=%u lua_hooks_installed=%u "
        "lua_wrappers=%u lua_rows_pruned=%u lua_hook_active=%u lua_owner_state=0x%08X "
        "lua_owner_generation=%u lua_owner_freeze_generation=%u lua_owner_bound=%u "
        "lua_hook_consumed=%u lua_generation_entries=%u lua_generation_budget_refused=%u",
        g_installs, g_uninstalls, g_refusals, g_guards, g_hookEntries, g_writes,
        g_outWritten, g_outRefusedByType, g_outNotLanded, g_outMismatch,
        g_stackPushes, g_stackPops,
        g_storeReads, g_storeUnreadable, g_installed ? 1u : 0u, g_hooked ? 1u : 0u, g_lastRefusal,
        g_rowDeclCalls, g_rowDeclBools, g_rowDeclLanded, g_rowPushes, g_rowPops, g_rowRefusals,
        g_runtimeHooksArmed, g_runtimeHooksInstalled, g_runtimeWrappersInstalled,
        g_runtimeRowsPruned, g_runtimeHookState ? 1u : 0u,
        (unsigned)(ULONG_PTR)g_sessionOwnerState, g_sessionOwnerGeneration,
        g_sessionOwnerFreezeGeneration, g_sessionOwnerBound, g_sessionHookConsumed,
        g_sessionHookEntries, g_sessionBudgetRefused);
}

// The pure-logic self-test neither loads game DLLs nor writes engine memory.
bool Detail(char* detail, unsigned cap, const char* msg) {
    if (detail && cap) {
        unsigned i = 0;
        for (; msg[i] && i + 1u < cap; ++i) detail[i] = msg[i];
        detail[i] = '\0';
    }
    return false;
}

bool SelfTest(char* detail, unsigned cap) {
    if (detail && cap) detail[0] = '\0';
    unsigned probe = 0;

    // --- the pins describe one shape --------------------------------------
    if (kSlotVa != 0x00F8816Cu || kSiteVa != 0x00427ABEu) return Detail(detail, cap, "slot_or_site_wrong;");
    if (!SiteBytesOk(kSiteBytes, sizeof(kSiteBytes))) return Detail(detail, cap, "site_bytes_wrong;");
    if (kSimStartScriptRva != 0x3FA50u || kRvaLCSetBool != 0x44F0u ||
        kRvaPushTableGlobals != 0x3410u || kRvaPopTable != 0x3690u)
        return Detail(detail, cap, "lua_rvas_wrong;");
    if ((unsigned)kLuaGlobalsIndex != 0xFFFFD8EEu || kLuaTableType != 5)
        return Detail(detail, cap, "lua_constants_wrong;");
    if (lstrcmpA(kGlobalName, "SURVIVE_SOLO_HOST_ONLY") != 0)
        return Detail(detail, cap, "global_name_wrong;");
    if (lstrcmpA(kStoreRelPath, "lss\\ai_identity_config.ini") != 0 ||
        lstrcmpA(kStoreSection, "ai") != 0)
        return Detail(detail, cap, "store_pin_wrong;");
    if (lstrcmpA(kKindKeys[0], "ai1.kind") != 0 || lstrcmpA(kKindKeys[1], "ai2.kind") != 0)
        return Detail(detail, cap, "store_keys_wrong;");
    if (lstrcmpA(kConfigRelPath, "lss\\mission_bridge_config.ini") != 0)
        return Detail(detail, cap, "carrier_pin_wrong;");
    if (!kNoScratchTable) return Detail(detail, cap, "scratch_table_allowed;");

    // --- the site predicate is sensitive in both directions ----------------
    unsigned char okBytes[6];
    for (unsigned i = 0; i < 6u; ++i) okBytes[i] = kSiteBytes[i];
    if (!SiteBytesOk(okBytes, 6u)) return Detail(detail, cap, "site_predicate_rejects_pin;");
    okBytes[5] = (unsigned char)(okBytes[5] ^ 0x01u);
    if (SiteBytesOk(okBytes, 6u)) return Detail(detail, cap, "site_predicate_insensitive;");
    if (SiteBytesOk(kSiteBytes, 5u)) return Detail(detail, cap, "site_predicate_short_buffer;");
    if (SiteBytesOk(0, 6u)) return Detail(detail, cap, "site_predicate_null_ok;");

    // --- the loaded StartScript entry predicate is sensitive ----------------
    unsigned char startBytes[sizeof(kSimStartScriptBytes)];
    for (unsigned i = 0; i < sizeof(startBytes); ++i) startBytes[i] = kSimStartScriptBytes[i];
    if (!StartScriptBytesOk(startBytes, sizeof(startBytes)))
        return Detail(detail, cap, "startscript_entry_rejects_pin;");
    startBytes[0] = (unsigned char)(startBytes[0] ^ 0x01u);
    if (StartScriptBytesOk(startBytes, sizeof(startBytes)))
        return Detail(detail, cap, "startscript_entry_insensitive;");
    if (StartScriptBytesOk(kSimStartScriptBytes, sizeof(kSimStartScriptBytes) - 1u))
        return Detail(detail, cap, "startscript_entry_short_buffer;");
    if (StartScriptBytesOk(0, sizeof(kSimStartScriptBytes)))
        return Detail(detail, cap, "startscript_entry_null_ok;");

    // --- the slot predicate -------------------------------------------------
    if (!SlotValueOk(0x10000000u, 0x1003FA50u)) return Detail(detail, cap, "slot_predicate_rejects_pin;");
    if (SlotValueOk(0x10000000u, 0x1003FA51u)) return Detail(detail, cap, "slot_predicate_insensitive;");
    if (SlotValueOk(0u, 0x1003FA50u)) return Detail(detail, cap, "slot_predicate_zero_base;");

    // --- the pre-check that prevents `Debug.dll!Fatalf` --------------------
    if (!TopIsTable(1, kLuaTableType)) return Detail(detail, cap, "top_predicate_rejects_pin;");
    if (TopIsTable(0, kLuaTableType)) return Detail(detail, cap, "top_predicate_accepts_empty;");
    if (TopIsTable(-1, kLuaTableType)) return Detail(detail, cap, "top_predicate_accepts_negative;");
    if (TopIsTable(1, 0)) return Detail(detail, cap, "top_predicate_accepts_nil;");
    if (TopIsTable(1, 6)) return Detail(detail, cap, "top_predicate_accepts_function;");
    if (TopIsTable(1, 7)) return Detail(detail, cap, "top_predicate_accepts_userdata;");

    // Exercise empty, bounded and invalid stack shapes.
    if (!StackShapeOk(0x10000000u, 0x10000000u, kStackSlotsMax))
        return Detail(detail, cap, "shape_rejects_empty_stack;");
    if (!StackShapeOk(0x10000000u, 0x10000010u, kStackSlotsMax))
        return Detail(detail, cap, "shape_rejects_one_slot;");
    if (!StackShapeOk(0x10000000u, 0x10010000u, kStackSlotsMax))
        return Detail(detail, cap, "shape_rejects_deep_but_bounded;");
    if (StackShapeOk(0u, 0x10000010u, kStackSlotsMax))
        return Detail(detail, cap, "shape_accepts_null_base;");
    if (StackShapeOk(0x10000000u, 0u, kStackSlotsMax))
        return Detail(detail, cap, "shape_accepts_null_top;");
    if (StackShapeOk(0x10000010u, 0x10000000u, kStackSlotsMax))
        return Detail(detail, cap, "shape_accepts_top_below_base;");
    if (StackShapeOk(0x10000000u, 0x10000008u, kStackSlotsMax))
        return Detail(detail, cap, "shape_accepts_half_a_tvalue;");
    if (StackShapeOk(0x10000000u, 0x10000020u, 1u))
        return Detail(detail, cap, "shape_accepts_over_bound;");
    // Reject a stack depth far beyond the supported bound.
    if (StackShapeOk(0x40AD2000u, 0x40AD2000u + 16673208u * kTValueBytes, kStackSlotsMax))
        return Detail(detail, cap, "shape_accepts_the_measured_defect;");
    // the bound is the module's own constant, and it must be a bound a real state fits inside
    if (kStackSlotsMax < 0x4000u || kStackSlotsMax > 0x100000u)
        return Detail(detail, cap, "stack_bound_implausible;");

    // --- the writability of the cell the next push would land on -----------
    if (TopCellWritable(0u)) return Detail(detail, cap, "writable_accepts_null;");
    if (TopCellWritable(0x00000010u)) return Detail(detail, cap, "writable_accepts_unmapped;");
    if (!TopCellWritable((unsigned)(ULONG_PTR)&g_kind))
        return Detail(detail, cap, "writable_rejects_own_data;");

    // --- the `lua_State` layout pins are the engine's own -------------------
    if (kStateTopOff != 0x08u || kStateBaseOff != 0x0Cu || kStateGlobalsOff != 0x48u ||
        kTValueTagOff != 0x08u || kTValueBytes != 0x10u)
        return Detail(detail, cap, "state_layout_pins_wrong;");
    if (kRvaLuaPushValue != 0xA888u || kRvaGetState != 0x5240u)
        return Detail(detail, cap, "invariant_pins_wrong;");
    if (g_stackPushes != g_stackPops)
        return Detail(detail, cap, "stack_counters_unbalanced_at_selftest_entry;");

    // --- the readback classifier: the FOUR outcomes, each reachable --------
    if (lstrcmpA(ClassifyReadback(1, 1), kOutWritten) != 0) return Detail(detail, cap, "classify_written;");
    if (lstrcmpA(ClassifyReadback(5, 1), kOutRefusedByType) != 0) return Detail(detail, cap, "classify_refused_table;");
    if (lstrcmpA(ClassifyReadback(6, 1), kOutRefusedByType) != 0) return Detail(detail, cap, "classify_refused_function;");
    if (lstrcmpA(ClassifyReadback(7, 1), kOutRefusedByType) != 0) return Detail(detail, cap, "classify_refused_userdata;");
    if (lstrcmpA(ClassifyReadback(0, 0), kOutNotLanded) != 0) return Detail(detail, cap, "classify_nil;");
    if (lstrcmpA(ClassifyReadback(-1, 0), kOutNotLanded) != 0) return Detail(detail, cap, "classify_none;");
    if (lstrcmpA(ClassifyReadback(1, 0), kOutMismatch) != 0) return Detail(detail, cap, "classify_false;");
    if (lstrcmpA(ClassifyReadback(3, 0), kOutMismatch) != 0) return Detail(detail, cap, "classify_number;");
    if (lstrcmpA(ClassifyReadback(2, 0), kOutMismatch) != 0) return Detail(detail, cap, "classify_lightuserdata;");
    // ... and the four names are four DISTINCT names.
    if (lstrcmpA(kOutWritten, kOutRefusedByType) == 0 || lstrcmpA(kOutWritten, kOutNotLanded) == 0 ||
        lstrcmpA(kOutWritten, kOutMismatch) == 0 || lstrcmpA(kOutRefusedByType, kOutNotLanded) == 0 ||
        lstrcmpA(kOutRefusedByType, kOutMismatch) == 0 || lstrcmpA(kOutNotLanded, kOutMismatch) == 0)
        return Detail(detail, cap, "outcomes_not_distinct;");

    // --- THE PER-ROW SIGNAL'S OWN GLUE (`SURVIVE_ROW_DECL_<n>` / `SURVIVE_ROW_AI_<n>`) -------
    // The member parses these names and so does this module, so the two must agree on the
    // SHAPE: one decimal digit, exact length, no separator. A name that merely starts like one
    // of ours is NOT one of ours, and the self-test says so in both directions.
    {
        unsigned row = 0;
        int which = -1;
        if (!RowGlobalName("SURVIVE_ROW_DECL_1", &row, &which) || row != 1u || which != 0)
            return Detail(detail, cap, "row_name_decl_1;");
        if (!RowGlobalName("SURVIVE_ROW_AI_2", &row, &which) || row != 2u || which != 1)
            return Detail(detail, cap, "row_name_ai_2;");
        if (!RowGlobalName("SURVIVE_ROW_DECL_9", &row, &which) || row != 9u || which != 0)
            return Detail(detail, cap, "row_name_decl_9;");
        // ... and the four shapes that must NOT parse.
        if (RowGlobalName("SURVIVE_ROW_DECL_11", &row, &which))
            return Detail(detail, cap, "row_name_accepts_two_digits;");
        if (RowGlobalName("SURVIVE_ROW_DECL_", &row, &which))
            return Detail(detail, cap, "row_name_accepts_empty_suffix;");
        if (RowGlobalName("SURVIVE_ROW_DECL_0", &row, &which))
            return Detail(detail, cap, "row_name_accepts_row_zero;");
        if (RowGlobalName("SURVIVE_ROW_DECLA_1", &row, &which))
            return Detail(detail, cap, "row_name_accepts_wrong_prefix;");
        if (RowGlobalName("SURVIVE_SOLO_HOST_ONLY", &row, &which))
            return Detail(detail, cap, "row_name_accepts_the_boolean;");
        if (RowGlobalName(0, &row, &which))
            return Detail(detail, cap, "row_name_accepts_null;");
        // ... and the two prefixes are not prefixes of EACH OTHER (a `DECL` name must not be
        // read as an `AI` name or the other way round).
        if (lstrcmpA(kRowDeclPrefix, kRowAiPrefix) == 0)
            return Detail(detail, cap, "row_prefixes_equal;");
        if (_strnicmp(kRowDeclPrefix, kRowAiPrefix,
                      (int)(lstrlenA(kRowAiPrefix) < lstrlenA(kRowDeclPrefix)
                            ? lstrlenA(kRowAiPrefix) : lstrlenA(kRowDeclPrefix))) == 0)
            return Detail(detail, cap, "row_prefixes_overlap;");
        if (lstrcmpA(kRowDeclPrefix, kGlobalName) == 0 || lstrcmpA(kRowAiPrefix, kGlobalName) == 0)
            return Detail(detail, cap, "row_prefix_collides_with_global;");
        if (kRowGlobalsMax != kCompanionRows * kRowGlobalsPerRow || kRowGlobalsPerRow != 2u)
            return Detail(detail, cap, "row_global_count_wrong;");
        if (kRowDeclValue != 1 || kRowAiValue != 1)
            return Detail(detail, cap, "row_values_wrong;");
        // Row declarations use world-player indices: companion 0 maps to player 2;
        // player 1 is the host and is not described by an ai<N>.kind setting.
        if (kRowWorldPlayerBase != 2u)
            return Detail(detail, cap, "row_world_player_base_wrong;");
        // ... and the two names companion 0 must produce, through the parser above: a name built
        // from the offset has to parse back as the SAME world player, in both halves.
        {
            char n1[32];
            wsprintfA(n1, "%s%u", kRowDeclPrefix, kRowWorldPlayerBase);
            unsigned row = 0;
            int which = -1;
            if (!RowGlobalName(n1, &row, &which) || row != kRowWorldPlayerBase || which != 0)
                return Detail(detail, cap, "row_name_world_player_decl;");
            wsprintfA(n1, "%s%u", kRowAiPrefix, kRowWorldPlayerBase + (kCompanionRows - 1u));
            if (!RowGlobalName(n1, &row, &which) || row != kRowWorldPlayerBase + (kCompanionRows - 1u)
                || which != 1)
                return Detail(detail, cap, "row_name_last_world_player_ai;");
        }
    }
    // ... AND THE ONE PREDICATE THE PUBLICATION RESTS ON: an AI kind is an AI kind, and the
    // two kinds the member must NOT admit on a declared row are not AI kinds.
    if (!KindHoldsAi(kKindRandom) || !KindHoldsAi(kKindCustom))
        return Detail(detail, cap, "ai_kind_predicate_rejects_ai;");
    if (KindHoldsAi(kKindOpen) || KindHoldsAi(kKindHuman) || KindHoldsAi(kKindSolo) ||
        KindHoldsAi(kKindAbsent) || KindHoldsAi(kKindUnknown) || KindHoldsAi(kKindMalformed))
        return Detail(detail, cap, "ai_kind_predicate_accepts_non_ai;");
    if (lstrcmpA(kRefRowPushNotTable, "row_decl_push_not_table") != 0 ||
        lstrcmpA(kRefRowPushNotTable, kRefPushNotTable) == 0)
        return Detail(detail, cap, "row_refusal_name_wrong;");
    // ... and the row bracket's counters are BALANCED at the entry of any publication.
    if (g_rowPushes != g_rowPops)
        return Detail(detail, cap, "row_counters_unbalanced_at_selftest_entry;");

    // --- the log path refusal (a Steam installation is never written to) ---
    // It drives the SAME walk the logger uses (`LogOpenCandidate(dll, false)`), so the
    // property checked here and the property the logger obeys cannot drift apart.
    if (!SteamPath("C:\\Program Files (x86)\\Steam\\steamapps\\common\\x")) {
        return Detail(detail, cap, "steam_path_not_refused;");
    }
    if (!SteamPath("C:\\Steam\\steamapps\\common\\Dawn of War II")) {
        return Detail(detail, cap, "steam_component_not_refused;");
    }
    if (!SteamPath("D:\\Steam\\steamapps\\common\\x")) {
        return Detail(detail, cap, "steam_root_not_refused;");
    }
    if (SteamPath("X:\\fixture\\dow2-last-stand\\artifacts\\mission_bridge")) {
        return Detail(detail, cap, "workspace_path_refused;");
    }
    // Check the log-path rule: SteamPath detects a path component, while
    // UnderSelfDir permits an accepted path within the module directory.
    {
        const char* const ownDir  = "C:\\Steam\\steamapps\\common\\Game\\modules";
        const char* const inside  = "C:\\Steam\\steamapps\\common\\Game\\modules\\mission_bridge_logs\\mission_bridge-1.log";
        const char* const upper   = "C:\\STEAM\\STEAMAPPS\\COMMON\\GAME\\MODULES\\MISSION_BRIDGE_LOGS\\MISSION_BRIDGE-1.LOG";
        const char* const beside  = "C:\\Steam\\steamapps\\common\\Game\\other\\mission_bridge-1.log";
        const char* const sibling = "C:\\Steam\\steamapps\\common\\Game\\modulesX\\mission_bridge-1.log";
        if (!UnderSelfDir(ownDir, ownDir))  return Detail(detail, cap, "own_dir_not_inside_itself;");
        if (!UnderSelfDir(inside, ownDir))  return Detail(detail, cap, "own_dir_steam_not_allowed;");
        if (!UnderSelfDir(upper, ownDir))   return Detail(detail, cap, "own_dir_prefix_case_sensitive;");
        if (UnderSelfDir(beside, ownDir))   return Detail(detail, cap, "steam_path_outside_allowed;");
        if (UnderSelfDir(sibling, ownDir))  return Detail(detail, cap, "prefix_not_whole_component;");
        // ... and the pure predicate keeps its exact meaning: an own-directory path IS still a Steam
        // path, so nothing was folded into `SteamPath`.
        if (!SteamPath(inside)) return Detail(detail, cap, "steam_path_no_longer_pure;");
    }

    // --- the memory guard ---------------------------------------------------
    if (PageCovers(0, 4)) return Detail(detail, cap, "page_guard_accepts_null;");
    if (PageCovers(0x00000001u, 4)) return Detail(detail, cap, "page_guard_accepts_unmapped;");
    if (!PageCovers((unsigned)(ULONG_PTR)&g_kind, 4)) return Detail(detail, cap, "page_guard_rejects_own_data;");
    if (ReadU32(0, &probe)) return Detail(detail, cap, "read_accepts_null;");

    // --- the refusal and outcome names are the pinned ones -----------------
    if (lstrcmpA(kRefStoreUnreadable, "store_unreadable") != 0 ||
        lstrcmpA(kRefStoreAbsent, "store_kind_absent") != 0 ||
        lstrcmpA(kRefStoreUnknown, "store_kind_unknown") != 0 ||
        lstrcmpA(kRefStoreNotSolo, "store_kind_not_solo") != 0)
        return Detail(detail, cap, "store_names_wrong;");
    if (lstrcmpA(kOutWritten, "written") != 0 || lstrcmpA(kOutRefusedByType, "refused_by_type") != 0 ||
        lstrcmpA(kOutNotLanded, "write_not_landed") != 0 || lstrcmpA(kOutMismatch, "readback_mismatch") != 0)
        return Detail(detail, cap, "outcome_names_wrong;");
    // The four state failures have distinct stable names.
    if (lstrcmpA(kRefStateGlobals, "state_globals_not_table") != 0 ||
        lstrcmpA(kRefStateStack, "state_stack_shape") != 0 ||
        lstrcmpA(kRefTopUnwritable, "state_top_unwritable") != 0 ||
        lstrcmpA(kRefPushNotTable, "globals_push_not_table") != 0)
        return Detail(detail, cap, "state_names_wrong;");
    if (lstrcmpA(kRefStateGlobals, kRefStateStack) == 0 || lstrcmpA(kRefStateGlobals, kRefTopUnwritable) == 0 ||
        lstrcmpA(kRefStateGlobals, kRefPushNotTable) == 0 || lstrcmpA(kRefStateStack, kRefTopUnwritable) == 0 ||
        lstrcmpA(kRefStateStack, kRefPushNotTable) == 0 || lstrcmpA(kRefTopUnwritable, kRefPushNotTable) == 0 ||
        lstrcmpA(kRefStateAbsent, kRefStateGlobals) == 0)
        return Detail(detail, cap, "state_names_not_distinct;");

    // --- the frozen local mission policy ----------------------------------
    LssSessionStateV1 sessionCase;
    ZeroMemory(&sessionCase, sizeof(sessionCase));
    sessionCase.abi_version = LSS_SESSION_STATE_ABI_V1;
    sessionCase.struct_size = (LssU32)sizeof(sessionCase);
    sessionCase.phase = LSS_SESSION_FROZEN;
    sessionCase.start_kind = LSS_START_LOCAL;
    sessionCase.global_mode = LSS_MODE_SOLO;
    sessionCase.generation = 7u;
    sessionCase.freeze_generation = 7u;
    sessionCase.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        sessionCase.slots[c].kind = LSS_SLOT_EMPTY;
        sessionCase.slots[c].fields = LSS_SLOT_HAS_KIND;
    }
    if (!MissionSnapshotShapeValid(&sessionCase) || !SessionNeedsHostOnly(&sessionCase))
        return Detail(detail, cap, "session_solo_snapshot_rejected;");
    LssFrozenHostProfileV1 hostCase = {};
    hostCase.abi_version = LSS_FROZEN_HOST_PROFILE_ABI_V1;
    hostCase.struct_size = sizeof(hostCase);
    hostCase.generation = hostCase.freeze_generation = sessionCase.generation;
    hostCase.global_mode = LSS_MODE_SOLO;
    hostCase.target = LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1;
    hostCase.hero_id = lss::HERO_CAPTAIN;
    hostCase.profile_present = 1u; hostCase.level = 20u; hostCase.gear_count = 4u;
    hostCase.gear[0] = 63u; hostCase.gear[1] = 64u; hostCase.gear[2] = 76u; hostCase.gear[3] = 91u;
    char hostPayload[kCustomLoadoutMax];
    if (!BuildHostLoadoutPayload(&sessionCase, &hostCase, hostPayload, sizeof(hostPayload)) ||
        lstrcmpA(hostPayload, "h1|7|7|1|tacmarine|20|4|63,64,76,91") != 0)
        return Detail(detail, cap, "host_complete_payload_rejected;");
    ++hostCase.generation;
    if (BuildHostLoadoutPayload(&sessionCase, &hostCase, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_stale_generation_accepted;");
    --hostCase.generation; hostCase.global_mode = LSS_MODE_AI;
    if (BuildHostLoadoutPayload(&sessionCase, &hostCase, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_wrong_mode_accepted;");
    hostCase.global_mode = LSS_MODE_SOLO;
    hostCase.profile_present = 0u; hostCase.level = 0u; hostCase.gear_count = 0u;
    if (!BuildHostLoadoutPayload(&sessionCase, &hostCase, hostPayload, sizeof(hostPayload)) || hostPayload[0])
        return Detail(detail, cap, "host_absent_payload_not_empty;");

    LssFrozenHostProfileBankV1 bankCase = {};
    bankCase.abi_version = LSS_FROZEN_HOST_BANK_ABI_V1;
    bankCase.struct_size = sizeof(bankCase);
    bankCase.generation = sessionCase.generation;
    bankCase.freeze_generation = sessionCase.freeze_generation;
    bankCase.global_mode = sessionCase.global_mode;
    bankCase.configuration_revision = 9u;
    hostCase.configuration_revision = bankCase.configuration_revision;
    hostCase.profile_present = 1u; hostCase.level = 20u; hostCase.gear_count = 4u;
    LssFrozenHostProfileEntryV1& captain = bankCase.profiles[0][lss::HERO_CAPTAIN];
    captain.state = LSS_FROZEN_HOST_ENTRY_VALID;
    captain.origin = lss::CONFIG_ORIGIN_VALID;
    captain.profile = hostCase;
    LssFrozenHostProfileEntryV1& farseer = bankCase.profiles[0][lss::HERO_FARSEER];
    farseer = captain; farseer.profile.hero_id = lss::HERO_FARSEER;
    farseer.profile.gear_count = 0u;
    if (!BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)) ||
        lstrcmpA(hostPayload, "h1|7|7|1|tacmarine|20|4|63,64,76,91") != 0 ||
        !BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_FARSEER, hostPayload, sizeof(hostPayload)) ||
        lstrcmpA(hostPayload, "h1|7|7|1|farseer|20|0|") != 0 ||
        BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_MEKBOY, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_solo_selection_failed;");
    captain.state = LSS_FROZEN_HOST_ENTRY_REFUSED;
    if (BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)) ||
        !BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_FARSEER, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_refused_affects_neighbor;");
    captain.state = LSS_FROZEN_HOST_ENTRY_VALID;
    captain.origin = lss::CONFIG_ORIGIN_ABSENT;
    if (BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_invalid_origin_accepted;");
    captain.origin = lss::CONFIG_ORIGIN_VALID;
    ++bankCase.configuration_revision;
    if (BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_stale_revision_accepted;");
    --bankCase.configuration_revision;
    ++bankCase.generation;
    if (BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_stale_generation_accepted;");
    --bankCase.generation;

    const unsigned savedHostQuery = g_activeHostQuery, savedHostReady = g_hostPayloadReadyMask;
    g_activeHostQuery = LSS_FROZEN_HOST_QUERY_AVAILABLE;
    g_hostPayloadReadyMask = 0u;
    const bool emptyHostReceiver = HasConfiguredReceiver(&sessionCase);
    g_hostPayloadReadyMask = 1u << lss::HERO_CAPTAIN;
    const bool readySoloReceiver = HasConfiguredReceiver(&sessionCase);
    g_activeHostQuery = savedHostQuery;
    g_hostPayloadReadyMask = savedHostReady;
    if (emptyHostReceiver || !readySoloReceiver)
        return Detail(detail, cap, "host_only_solo_receiver_readiness_failed;");

    sessionCase.global_mode = LSS_MODE_AI;
    sessionCase.slots[0].kind = LSS_SLOT_AI_RANDOM;
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    sessionCase.slots[0].level = 10u;
    if (!MissionSnapshotShapeValid(&sessionCase) || SessionNeedsHostOnly(&sessionCase))
        return Detail(detail, cap, "session_ai_open_snapshot_rejected;");
    if (BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_wrong_mode_accepted;");
    bankCase.global_mode = LSS_MODE_AI;
    bankCase.profiles[1][lss::HERO_CAPTAIN] = captain;
    bankCase.profiles[1][lss::HERO_CAPTAIN].profile.global_mode = LSS_MODE_AI;
    bankCase.profiles[1][lss::HERO_CAPTAIN].profile.gear_count = 2u;
    if (!BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_CAPTAIN, hostPayload, sizeof(hostPayload)) ||
        lstrcmpA(hostPayload, "h1|7|7|2|tacmarine|20|2|63,64") != 0 ||
        BuildHostBankPayload(&sessionCase, &bankCase, lss::HERO_FARSEER, hostPayload, sizeof(hostPayload)))
        return Detail(detail, cap, "host_bank_ai_selection_failed;");
    sessionCase.slots[1].kind = LSS_SLOT_OPEN;
    if (!MissionSnapshotShapeValid(&sessionCase) || !FillKindsFromSession(&sessionCase) ||
        g_kind[1].kind != kKindOpen)
        return Detail(detail, cap, "session_open_snapshot_rejected;");
    sessionCase.slots[1].kind = LSS_SLOT_EMPTY;
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND;
    if (MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_random_missing_level_accepted;");
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    sessionCase.slots[0].kind = LSS_SLOT_EMPTY;
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND;
    sessionCase.slots[1].kind = LSS_SLOT_EMPTY;
    sessionCase.slots[1].fields = LSS_SLOT_HAS_KIND;
    if (MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_ai_two_empty_rows_accepted;");
    sessionCase.slots[0].kind = LSS_SLOT_HUMAN;
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND;
    sessionCase.slots[0].level = 0u;
    sessionCase.slots[0].gear_count = 0u;
    sessionCase.slots[0].hero[0] = '\0';
    sessionCase.slots[1].kind = LSS_SLOT_HUMAN;
    sessionCase.slots[1].fields = LSS_SLOT_HAS_KIND;
    sessionCase.slots[1].level = 0u;
    sessionCase.slots[1].gear_count = 0u;
    sessionCase.slots[1].hero[0] = '\0';
    if (!MissionSnapshotShapeValid(&sessionCase) || !FillKindsFromSession(&sessionCase) ||
        g_kind[0].kind != kKindHuman || g_kind[1].kind != kKindHuman)
        return Detail(detail, cap, "session_three_human_snapshot_rejected;");

    sessionCase.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                                  LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    sessionCase.slots[0].level = 10u;
    sessionCase.slots[0].gear_count = 0u;
    lstrcpynA(sessionCase.slots[0].hero, "ELDAR_FARSEER", sizeof(sessionCase.slots[0].hero));
    sessionCase.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
    sessionCase.slots[1].kind = LSS_SLOT_EMPTY;
    if (!MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_custom_open_snapshot_rejected;");
    sessionCase.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO;
    if (MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_custom_missing_gear_accepted;");
    sessionCase.slots[0].fields |= LSS_SLOT_HAS_GEAR;
    sessionCase.generation = 0u;
    sessionCase.freeze_generation = 0u;
    if (MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_zero_generation_accepted;");
    sessionCase.generation = 7u;
    sessionCase.freeze_generation = 7u;
    sessionCase.start_kind = LSS_START_VANILLA_SEARCH;
    if (MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_vanilla_search_accepted;");
    sessionCase.start_kind = LSS_START_LOCAL;
    sessionCase.freeze_generation = sessionCase.generation + 1u;
    if (MissionSnapshotShapeValid(&sessionCase))
        return Detail(detail, cap, "session_stale_freeze_generation_accepted;");
    sessionCase.freeze_generation = sessionCase.generation;
    void* const ownerA = (void*)(ULONG_PTR)0x1000u;
    void* const ownerB = (void*)(ULONG_PTR)0x2000u;
    if (!SessionOwnerMatches(true, ownerA, sessionCase.generation,
                             sessionCase.freeze_generation, ownerA, &sessionCase))
        return Detail(detail, cap, "session_same_vm_owner_rejected;");
    if (SessionOwnerMatches(true, ownerA, sessionCase.generation,
                            sessionCase.freeze_generation, ownerB, &sessionCase))
        return Detail(detail, cap, "session_cross_vm_same_generation_accepted;");
    if (SessionOwnerMatches(false, ownerA, sessionCase.generation,
                            sessionCase.freeze_generation, ownerA, &sessionCase))
        return Detail(detail, cap, "session_unbound_owner_accepted;");
    LssSessionStateV1 nextGeneration = sessionCase;
    ++nextGeneration.generation;
    ++nextGeneration.freeze_generation;
    if (SessionOwnerMatches(true, ownerA, sessionCase.generation,
                            sessionCase.freeze_generation, ownerA, &nextGeneration))
        return Detail(detail, cap, "session_new_freeze_reused_old_owner;");

    // `Detail` fills the message and answers FALSE (every refusal above returns through it),
    // so the success path fills and then returns true explicitly: a self-test whose "ok"
    // line returns 0 is the exact shape this project must not ship.
    Detail(detail, cap, "selftest_ok");
    return true;
}

// ===========================================================================
// 11. THE INSTALL WORKER - only "the engine is not up yet" is retried
// ===========================================================================
#if defined(LSS_UNIFIED_RUNTIME)
// Bit 0 closes attempt admission; bit 1 records an admitted install attempt.
// RequestStop is nonblocking and Stop waits for the worker outside loader lock.
volatile LONG g_runtimeWorkerGate = 0;
volatile LONG g_runtimeWorkerResult = 0; // 0 pending, 1 ready, 2 failed, 3 cancelled
HANDLE g_runtimeWorker = 0;

bool RuntimeAttemptBegin() {
    return InterlockedCompareExchange(&g_runtimeWorkerGate, 2, 0) == 0;
}
void RuntimeAttemptEnd() {
    LONG observed;
    do {
        observed = InterlockedCompareExchange(&g_runtimeWorkerGate, 0, 0);
    } while (InterlockedCompareExchange(&g_runtimeWorkerGate, observed & 1, observed) != observed);
}
void RuntimeRequestStop() {
    LONG observed;
    do {
        observed = InterlockedCompareExchange(&g_runtimeWorkerGate, 0, 0);
    } while (InterlockedCompareExchange(&g_runtimeWorkerGate, observed | 1, observed) != observed);
}
bool RuntimeStopRequested() {
    return (InterlockedCompareExchange(&g_runtimeWorkerGate, 0, 0) & 1) != 0;
}
#endif

DWORD WINAPI InstallWorker(LPVOID) {
    for (unsigned i = 0; i < kInstallAttempts; ++i) {
#if defined(LSS_UNIFIED_RUNTIME)
        if (!RuntimeAttemptBegin()) {
            InterlockedExchange(&g_runtimeWorkerResult, 3);
            return 0;
        }
        if (RuntimeStopRequested()) {
            RuntimeAttemptEnd();
            InterlockedExchange(&g_runtimeWorkerResult, 3);
            return 0;
        }
        const bool installed = Install();
        const bool hooked = g_hooked || g_installed;
        const bool notUpYet = (lstrcmpA(g_lastRefusal, kRefEngineModules) == 0) ||
                              (lstrcmpA(g_lastRefusal, kRefSlotValue) == 0 && g_lastSlotSeen == 0u);
        RuntimeAttemptEnd();
        if (RuntimeStopRequested()) {
            InterlockedExchange(&g_runtimeWorkerResult, 3);
            return 0;
        }
        if (installed && g_installed) {
            InterlockedExchange(&g_runtimeWorkerResult, 1);
            return 0;
        }
        if (hooked || !notUpYet) {
            InterlockedExchange(&g_runtimeWorkerResult, 2);
            return 0;
        }
#else
        if (Install()) { Log("WORKER installed on attempt %u", i + 1u); return 0; }
        if (g_installed || g_hooked) return 0;
        const bool notUpYet = (lstrcmpA(g_lastRefusal, kRefEngineModules) == 0) ||
                              (lstrcmpA(g_lastRefusal, kRefSlotValue) == 0 && g_lastSlotSeen == 0u);
        if (!notUpYet) {
            Log("WORKER stopping after a real refusal on attempt %u (name=%s)", i + 1u, g_lastRefusal);
            return 0;
        }
#endif
        Sleep(kInstallWaitMs);
    }
#if defined(LSS_UNIFIED_RUNTIME)
    InterlockedExchange(&g_runtimeWorkerResult, RuntimeStopRequested() ? 3 : 2);
#else
    Log("WORKER gave up after %u attempts (last name=%s)", kInstallAttempts, g_lastRefusal);
#endif
    return 0;
}

} // namespace ss

// ===========================================================================
// EXPORTS. The thunk is exported so the built DLL's own bytes can be
// disassembled by the verifier - the calling convention is the one thing here
// that a source rule cannot see.
// ===========================================================================
extern "C" __declspec(dllexport) bool __fastcall SsStartScriptThunk(void* self) {
    return ss::OnStartScript(self);
}
extern "C" __declspec(dllexport) int SsSelfTest(char* detail, unsigned cap) {
    return ss::SelfTest(detail, cap) ? 1 : 0;
}
extern "C" __declspec(dllexport) int SsInstall() { return ss::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) int SsUninstall() { return ss::Uninstall() ? 1 : 0; }
extern "C" __declspec(dllexport) int SsInstalled() { return ss::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) int SsHooked() { return ss::g_hooked ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned SsRefusals() { return ss::g_refusals; }
extern "C" __declspec(dllexport) unsigned SsGuards() { return ss::g_guards; }
extern "C" __declspec(dllexport) unsigned SsHookEntries() { return ss::g_hookEntries; }
extern "C" __declspec(dllexport) unsigned SsWrites() { return ss::g_writes; }
extern "C" __declspec(dllexport) unsigned SsOutcome(const char* which) {
    if (!which) return 0u;
    if (lstrcmpA(which, ss::kOutWritten) == 0) return ss::g_outWritten;
    if (lstrcmpA(which, ss::kOutRefusedByType) == 0) return ss::g_outRefusedByType;
    if (lstrcmpA(which, ss::kOutNotLanded) == 0) return ss::g_outNotLanded;
    if (lstrcmpA(which, ss::kOutMismatch) == 0) return ss::g_outMismatch;
    return 0u;
}
extern "C" __declspec(dllexport) const char* SsLastRefusal() { return ss::g_lastRefusal; }
extern "C" __declspec(dllexport) const char* SsLastDetail() { return ss::g_lastDetail; }
extern "C" __declspec(dllexport) const char* SsLogPath() {
    ss::LogInit();
    return ss::g_logPath;
}
extern "C" __declspec(dllexport) const char* SsLogSrc() { return ss::g_logSrc; }
extern "C" __declspec(dllexport) int SsTopIsTable(int top, int type) {
    return ss::TopIsTable(top, type) ? 1 : 0;
}
extern "C" __declspec(dllexport) int SsStackShapeOk(unsigned base, unsigned top, unsigned slotsMax) {
    return ss::StackShapeOk(base, top, slotsMax) ? 1 : 0;
}
extern "C" __declspec(dllexport) int SsTopCellWritable(unsigned top) {
    return ss::TopCellWritable(top) ? 1 : 0;
}
// THE ENGINE SEAM. The self-test host owns a SYNTHETIC `lua_State` (its own memory, the engine's
// own layout) and drives the REAL hook body through it with mock engine functions, so both
// worlds - a stack with a table on top and a stack without one - are FIXTURES rather than field
// observations. No production path calls this: the real pointers are set only by
// `PreflightSlot()`, which cannot pass in a process that is not the analysed DOW2.exe.
extern "C" __declspec(dllexport) void SsSetEngineSeam(void* pushTableGlobals, void* lcSetBool,
                                                      void* popTable, void* luaGetTop,
                                                      void* luaType, void* luaToBoolean,
                                                      void* luaSetTop, void* luaGetField,
                                                      void* luaGetState, void* luaPushValue,
                                                      void* origStartScript) {
    ss::g_pushTableGlobals = (ss::PfnTableOp)pushTableGlobals;
    ss::g_lcSetBool        = (ss::PfnLCSetBool)lcSetBool;
    ss::g_popTable         = (ss::PfnTableOp)popTable;
    ss::g_luaGetTop        = (ss::PfnLuaGetTop)luaGetTop;
    ss::g_luaType          = (ss::PfnLuaType)luaType;
    ss::g_luaToBoolean     = (ss::PfnLuaToBoolean)luaToBoolean;
    ss::g_luaSetTop        = (ss::PfnLuaSetTop)luaSetTop;
    ss::g_luaGetField      = (ss::PfnLuaGetField)luaGetField;
    ss::g_luaGetState      = (ss::PfnLuaGetState)luaGetState;
    ss::g_luaPushValue     = (ss::PfnLuaPushValue)luaPushValue;
    ss::g_origStartScript  = (ss::PfnStartScript)origStartScript;
}
extern "C" __declspec(dllexport) void SsStackCounters(unsigned* pushes, unsigned* pops) {
    if (pushes) *pushes = ss::g_stackPushes;
    if (pops) *pops = ss::g_stackPops;
}
// THE FIXTURE DRIVER'S SEAM: it makes each fixture's numbers ITS OWN, so a fixture cannot pass
// on the previous one's counters - and it zeroes the hook-entry counter too, which is what keeps
// the hook budget out of the way of a host that drives the hook body nine times in a row. It
// touches no engine state and no file; the host asserts the budget separately with a real run of
// nine entries. No production path calls it.
extern "C" __declspec(dllexport) void SsResetWriteCounters() {
    ss::g_hookEntries = 0;
    ss::g_writes = 0;
    ss::g_setterCalls = 0;
    ss::g_outWritten = 0;
    ss::g_outRefusedByType = 0;
    ss::g_outNotLanded = 0;
    ss::g_outMismatch = 0;
    ss::g_stackPushes = 0;
    ss::g_stackPops = 0;
    ss::g_lastRefusal = "";      // a fixture that WROTE must record no refusal of its own
    ss::g_lastDetail[0] = '\0';
}
// Expose the module's Lua state offsets to the synthetic-state test host.
extern "C" __declspec(dllexport) void SsStateOffsets(unsigned* topOff, unsigned* baseOff,
                                                     unsigned* globalsOff, unsigned* tagOff,
                                                     unsigned* valueBytes, unsigned* slotsMax) {
    if (topOff) *topOff = ss::kStateTopOff;
    if (baseOff) *baseOff = ss::kStateBaseOff;
    if (globalsOff) *globalsOff = ss::kStateGlobalsOff;
    if (tagOff) *tagOff = ss::kTValueTagOff;
    if (valueBytes) *valueBytes = ss::kTValueBytes;
    if (slotsMax) *slotsMax = ss::kStackSlotsMax;
}
extern "C" __declspec(dllexport) unsigned SsGlobalsIndex() { return (unsigned)ss::kLuaGlobalsIndex; }
extern "C" __declspec(dllexport) const char* SsOutcomeWritten() { return ss::kOutWritten; }
extern "C" __declspec(dllexport) const char* SsRefStateGlobals() { return ss::kRefStateGlobals; }
extern "C" __declspec(dllexport) const char* SsRefStateStack() { return ss::kRefStateStack; }
extern "C" __declspec(dllexport) const char* SsRefTopUnwritable() { return ss::kRefTopUnwritable; }
extern "C" __declspec(dllexport) const char* SsRefPushNotTable() { return ss::kRefPushNotTable; }
extern "C" __declspec(dllexport) const char* SsClassifyReadback(int type, int boolean) {
    return ss::ClassifyReadback(type, boolean);
}
extern "C" __declspec(dllexport) int SsSteamPath(const char* path) {
    return ss::SteamPath(path) ? 1 : 0;
}
extern "C" __declspec(dllexport) unsigned SsSlotVa() { return ss::kSlotVa; }
extern "C" __declspec(dllexport) unsigned SsSiteVa() { return ss::kSiteVa; }
extern "C" __declspec(dllexport) const char* SsGlobalName() { return ss::kGlobalName; }
// THE PER-ROW SIGNAL'S SEAMS, so the self-test host can check the SHAPE of the names against
// the module's own parser instead of spelling them a second time.
extern "C" __declspec(dllexport) const char* SsRowDeclPrefix() { return ss::kRowDeclPrefix; }
extern "C" __declspec(dllexport) const char* SsRowAiPrefix() { return ss::kRowAiPrefix; }
extern "C" __declspec(dllexport) int SsRowGlobalName(const char* name, unsigned* rowOut,
                                                     int* whichOut) {
    unsigned row = 0u;
    int which = -1;
    if (!ss::RowGlobalName(name, &row, &which)) return 0;
    if (rowOut) *rowOut = row;
    if (whichOut) *whichOut = which;
    return 1;
}
extern "C" __declspec(dllexport) int SsKindHoldsAi(int kind) {
    return ss::KindHoldsAi(kind) ? 1 : 0;
}
extern "C" __declspec(dllexport) void SsRowCounters(unsigned* calls, unsigned* published,
                                                    unsigned* pushes, unsigned* pops,
                                                    unsigned* refusals, unsigned* ownPush,
                                                    unsigned* bools, unsigned* runs) {
    if (calls) *calls = ss::g_rowDeclCalls;
    if (published) *published = ss::g_rowDeclLanded;
    if (pushes) *pushes = ss::g_rowPushes;
    if (pops) *pops = ss::g_rowPops;
    if (refusals) *refusals = ss::g_rowRefusals;
    if (ownPush) *ownPush = ss::g_rowOwnPush;
    if (bools) *bools = ss::g_rowDeclBools;
    if (runs) *runs = ss::g_rowRuns;
}
extern "C" __declspec(dllexport) void SsResetRowCounters() {
    ss::g_rowDeclCalls = 0u; ss::g_rowDeclBools = 0u; ss::g_rowDeclLanded = 0u;
    ss::g_rowPushes = 0u; ss::g_rowPops = 0u; ss::g_rowRefusals = 0u;
    ss::g_rowOwnPush = 0u;
    ss::g_rowRuns = 0u;
}
extern "C" __declspec(dllexport) const char* SsRefRowPushNotTable() { return ss::kRefRowPushNotTable; }

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {

ComponentStatus StartMatchMissionBridge(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "mission_bridge_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartMatchMissionBridge, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "mission_bridge_module_mismatch"};

    char flag[16] = {};
    if (GetEnvironmentVariableA("LSS_MISSION_BRIDGE_NO_AUTOINSTALL", flag, sizeof(flag)) > 0)
        return {ComponentState::Disabled, "mission_bridge_autoinstall_suppressed"};
    InterlockedExchange(&ss::g_runtimeWorkerGate, 0);
    InterlockedExchange(&ss::g_runtimeWorkerResult, 0);
    ss::g_runtimeWorker = CreateThread(0, 0, ss::InstallWorker, 0, 0, 0);
    if (!ss::g_runtimeWorker) {
        // Preserve the legacy single synchronous attempt on thread creation failure.
        if (!ss::RuntimeAttemptBegin())
            return {ComponentState::Failed, "mission_bridge_stop_requested"};
        const bool installed = ss::Install();
        ss::RuntimeAttemptEnd();
        if (ss::RuntimeStopRequested())
            return {ComponentState::Failed, "mission_bridge_stop_requested"};
        if (installed && ss::g_installed)
            return {ComponentState::Ready, "mission_bridge_ready"};
        return {ComponentState::Failed, ss::g_lastRefusal[0] ? ss::g_lastRefusal : "mission_bridge_install_failed"};
    }
    return {ComponentState::Pending, "mission_bridge_waiting_for_engine"};
}

ComponentStatus PollMatchMissionBridge() {
    const LONG result = InterlockedCompareExchange(&ss::g_runtimeWorkerResult, 0, 0);
    if (result == 0) return {ComponentState::Pending, "mission_bridge_waiting_for_engine"};
    if (result == 1) return {ComponentState::Ready, "mission_bridge_ready"};
    if (result == 3) return {ComponentState::Failed, "mission_bridge_stop_requested"};
    return {ComponentState::Failed, ss::g_lastRefusal[0] ? ss::g_lastRefusal : "mission_bridge_install_failed"};
}

void RequestMatchMissionBridgeStop() {
    ss::RuntimeRequestStop();
    InterlockedExchange(&ss::g_loadoutReportStopped, 1);
    InterlockedExchange(&ss::g_loadoutAllowedStopped, 1);
}

ComponentStatus StopMatchMissionBridge() {
    RequestMatchMissionBridgeStop();
    if (ss::g_runtimeWorker) {
        if (WaitForSingleObject(ss::g_runtimeWorker, INFINITE) != WAIT_OBJECT_0)
            return {ComponentState::Failed, "mission_bridge_worker_wait_failed"};
        CloseHandle(ss::g_runtimeWorker);
        ss::g_runtimeWorker = 0;
    }
    if ((InterlockedCompareExchange(&ss::g_runtimeWorkerGate, 0, 0) & 2) != 0)
        return {ComponentState::Failed, "mission_bridge_attempt_still_active"};
    // Legacy callbacks can remain in the mission VM and the old uninstall has
    // no in-flight callback drain. Leave installed hooks/image pinned and report
    // failure rather than free or claim quiescence that has not been proved.
    if (ss::g_hooked || ss::g_installed)
        return {ComponentState::Failed, "mission_bridge_callback_quiescence_unproven"};
    return {ComponentState::Stopped, "mission_bridge_stopped"};
}

} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        ss::LogInit();
        char flag[16];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_MISSION_BRIDGE_NO_AUTOINSTALL", flag, sizeof(flag)) > 0) {
            ss::Log("LOADED auto-install suppressed by LSS_MISSION_BRIDGE_NO_AUTOINSTALL");
            return TRUE;
        }
        ss::Log("LOADED auto-install worker starting (compiled default enable=0)");
        HANDLE t = CreateThread(0, 0, ss::InstallWorker, 0, 0, 0);
        if (t) CloseHandle(t);
        else { ss::Log("ABORT could not start the install worker"); ss::Install(); }
    } else if (reason == DLL_PROCESS_DETACH) {
        ss::Uninstall();
        ss::LogSummary();
    }
    return TRUE;
}
#endif
