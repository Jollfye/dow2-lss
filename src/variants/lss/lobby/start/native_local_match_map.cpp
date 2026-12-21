#include "native_local_match_map.h"

#include <string.h>
#include <windows.h>

#include "../../runtime/game_image/native_runtime_access.h"
#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"

namespace lss::ui {

#define LSS_UI_PREPARE_LOG() lss::runtime::LastStandDiagnostics().ShouldLog()
#define Log(...) do { if (LSS_UI_PREPARE_LOG()) LogToRuntime(__VA_ARGS__); } while (0)

void LogLocalMatchMapEvent(void*, const LocalMatchMapEvent* event) {
    if (!LSS_UI_PREPARE_LOG()) return;
    // This is the only utf8_t... refusal. Inspect characters without a library
    // call before GetLastError so the conversion's original diagnostic survives.
    const char* reason = event->reason;
    if (event->kind == LocalMatchMapEventKind::CaptureRefused && reason &&
        reason[0] == 'u' && reason[1] == 't' && reason[2] == 'f' &&
        reason[3] == '8' && reason[4] == '_' && reason[5] == 't') {
        Log("START_MAP_KEY refused=utf8_to_utf16_failed generation=%u index=%u bytes=%u err=%u",
            event->generation, event->mapIndex, event->bytes, (unsigned)GetLastError());
        return;
    }
    if (event->kind == LocalMatchMapEventKind::CaptureRefused) {
        if (!reason) return;
        if (strcmp(reason, "start_form_not_live") == 0) {
            Log("START_MAP_KEY refused=start_form_not_live generation=%u form=0x%08X",
                event->generation, event->form);
        } else if (strcmp(reason, "map_vector_invalid") == 0) {
            Log("START_MAP_KEY refused=map_vector_invalid generation=%u form=0x%08X begin=0x%08X "
                "end=0x%08X", event->generation, event->form, event->begin, event->end);
        } else if (strcmp(reason, "selected_index_unreadable") == 0) {
            Log("START_MAP_KEY refused=selected_index_unreadable generation=%u form=0x%08X",
                event->generation, event->form);
        } else if (strcmp(reason, "selected_index_out_of_range") == 0) {
            Log("START_MAP_KEY refused=selected_index_out_of_range generation=%u index=%u count=%u",
                event->generation, event->mapIndex, event->count);
        } else if (strcmp(reason, "selected_entry_unreadable") == 0) {
            Log("START_MAP_KEY refused=selected_entry_unreadable generation=%u index=%u entry=0x%08X",
                event->generation, event->mapIndex, event->entry);
        } else if (strcmp(reason, "selected_key_empty_or_unterminated") == 0) {
            Log("START_MAP_KEY refused=selected_key_empty_or_unterminated generation=%u index=%u "
                "bound=%u", event->generation, event->mapIndex, kLocalMatchMapKeyCapacity);
        } else if (strcmp(reason, "utf8_roundtrip_mismatch") == 0) {
            Log("START_MAP_KEY refused=utf8_roundtrip_mismatch generation=%u index=%u bytes=%u "
                "roundtrip=%d", event->generation, event->mapIndex, event->bytes, event->roundTripBytes);
        } else if (strcmp(reason, "selected_uid_unreadable_or_unset") == 0) {
            Log("START_MAP_KEY refused=selected_uid_unreadable_or_unset generation=%u index=%u "
                "uid=%08X:%08X", event->generation, event->mapIndex, event->uidLo, event->uidHi);
        }
        return;
    }
    if (event->kind == LocalMatchMapEventKind::Captured) {
        Log("START_MAP_KEY captured=1 source=current_form_vector index=%u key=\"%s\" bytes=%u "
            "utf16_units=%u selected_uid=%08X:%08X generation=%u start_tid=%u deadline_ms=%u",
            event->mapIndex, event->utf8, event->bytes, event->utf16Units, event->uidLo, event->uidHi,
            event->generation, event->startThread, kLocalMatchMapDeadlineMs);
        return;
    }
    if (event->kind == LocalMatchMapEventKind::Wait) {
        Log("START_MAP_KEY wait=%s trigger=%s generation=%u attempts=%u elapsed_ms=%u "
            "selected_uid=%08X:%08X mi_uid=%08X:%08X service=0x%08X record=0x%08X",
            event->reason, event->trigger, event->generation, event->attempts, event->elapsed,
            event->uidLo, event->uidHi, event->miLo, event->miHi, event->service, event->record);
        return;
    }
    if (event->kind == LocalMatchMapEventKind::Terminal) {
        Log("START_MAP_KEY refused=%s trigger=%s generation=%u attempts=%u elapsed_ms=%u "
            "map_index=%u selected_uid=%08X:%08X mi_uid=%08X:%08X service=0x%08X "
            "record=0x%08X native_called=%u reentrant_ticks=%u",
            event->reason ? event->reason : "unknown", event->trigger ? event->trigger : "?",
            event->generation, event->attempts, event->elapsed, event->mapIndex,
            event->uidLo, event->uidHi, event->miLo, event->miHi, event->service, event->record,
            0u, event->reentrantTicks);
        return;
    }
    Log("START_MAP_KEY %s trigger=%s generation=%u attempts=%u elapsed_ms=%u map_index=%u "
        "key=\"%s\" bytes=%u utf16_units=%u selected_uid=%08X:%08X mi_uid=%08X:%08X "
        "service=0x%08X service_vtable=0x%08X setter_target=0x%08X record=0x%08X record_state=%u "
        "record_uid=%08X:%08X native_called=1 native_rax_ignored=1 readback=%u "
        "stored_units=%u stored_capacity=%u reentrant_ticks=%u",
        event->readback ? "applied" : "refused=setter_readback_mismatch", event->trigger,
        event->generation, event->attempts, event->elapsed, event->mapIndex, event->utf8,
        event->bytes, event->utf16Units, event->uidLo, event->uidHi, event->miLo, event->miHi,
        event->service, event->serviceVtable, event->setterTarget, event->record, event->recordState,
        event->recordUidLo, event->recordUidHi, event->readback, event->storedUnits,
        event->storedCapacity, event->reentrantTicks);
}

namespace {

static LocalMatchMapSelection g_localMatchMapSelection;
static unsigned g_startMapMovie = 0u;

// The local map handoff joins the selected map to the current native host UID.
const unsigned kNativeSelectedUidLoVa    = 0x012BD840u;
const unsigned kNativeSelectedUidHiVa    = 0x012BD844u;
const unsigned kNativeManagerGlobalVa    = 0x00400000u + lss::dow2::kPartyManagerRva;
const unsigned kNativeMatchInternalOff  = 0x1908u;
const unsigned kNativeMatchInternalVt   = 0x010AF9DCu;
const unsigned kNativeMatchUidLoOff     = 0x08u;
const unsigned kNativeMatchUidHiOff     = 0x0Cu;
const unsigned kNativePartyServiceOff   = lss::dow2::kPartyServiceOffset;
const unsigned kNativePartyServiceVt    = 0x00400000u + lss::dow2::kPartyServiceVtableRva;
const unsigned kNativeRosterBeginOff    = 0x40u;
const unsigned kNativeRosterCountOff    = lss::dow2::kPartyRosterCountOffset;
const unsigned kNativeRosterStride      = 0x08u;
const unsigned kNativeRosterStateOff    = 0x78u;
const unsigned kNativeRosterStateLive   = 3u;
const unsigned kNativeRosterLinkOff     = 0x24u;
const unsigned kNativeLinkFlagOff       = 0x22u;
const unsigned kNativeRosterUidLoOff    = 0x130u;
const unsigned kNativeRosterUidHiOff    = 0x134u;
const unsigned kNativeWideFieldOff      = 0x1B4u;
const unsigned kNativeWideCapacityOff  = 0x1B8u;
const unsigned kNativeWideCountOff      = 0x1BCu;
const unsigned kNativeWideSetterSlotOff = 0x48u;
const unsigned kLocalMapWideSetterVa    = 0x0057AC90u;

unsigned NativeImageVa(unsigned preferredVa) {
    const auto& native = NativeLocalMapBindings();
    return preferredVa + (native.imageBase - native.preferredImageBase);
}

// Each adapter performs one ordered, purpose-specific native admission. Its
// pointers and the context exist only for the surrounding synchronous call.
void BorrowLocalMatchMapKey(void*, unsigned form, LocalMatchMapBorrowedKey* out) {
    const auto& native = NativeLocalMapBindings();
    g_startMapMovie = 0u;
    lss::dow2::NativeLastStandLobbyMovie current = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &current) ||
        current.form != reinterpret_cast<void*>(form)) {
        out->status = LocalMatchMapKeyStatus::StartFormNotLive;
        return;
    }
    lss::dow2::BorrowNativeLastStandSelectedMap(native.imageBase, form, native.expectedVtable(), out);
    if (out->status == LocalMatchMapKeyStatus::Ready) g_startMapMovie = current.movie;
}

int DecodeLocalMatchMapKey(void*, const char* key, unsigned bytes,
                           wchar_t* wide, unsigned capacity) {
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, key, (int)bytes,
                               wide, (int)capacity);
}

int EncodeLocalMatchMapKey(void*, const wchar_t* wide, unsigned units,
                           char* bytes, unsigned capacity) {
    // The strict decoder produces valid UTF-16; flags 0 preserve the XP import contract.
    return WideCharToMultiByte(CP_UTF8, 0, wide, (int)units, bytes, (int)capacity, 0, 0);
}

bool ReadLocalMatchSelectedUid(void*, unsigned* lo, unsigned* hi) {
    return ReadNativeU32(NativeImageVa(kNativeSelectedUidLoVa), lo) &&
           ReadNativeU32(NativeImageVa(kNativeSelectedUidHiVa), hi);
}

unsigned LocalMatchCurrentThread(void*) { return GetCurrentThreadId(); }
unsigned LocalMatchClockMs(void*) { return GetTickCount(); }
bool ReadLocalMatchSession(void*, LssSessionStateV1* out) { return NativeLocalMapBindings().readSession(out); }

bool LocalMatchFormIsLive(void*, unsigned form) {
    const auto& native = NativeLocalMapBindings();
    lss::dow2::NativeLastStandLobbyMovie current = {};
    return lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &current) &&
        current.form == reinterpret_cast<void*>(form) && current.movie == g_startMapMovie &&
        lss::dow2::IsNativeLastStandMapForm(form, native.expectedVtable());
}

void ReadLocalMatchInternal(void*, LocalMatchMapMatch* out) {
    unsigned manager = 0u;
    if (!ReadNativeU32(NativeImageVa(kNativeManagerGlobalVa), &manager) || manager == 0u) {
        out->status = LocalMatchMapMatchStatus::ManagerNotReady;
        return;
    }
    if (manager > 0xFFFFFFFFu - kNativeMatchInternalOff ||
        manager > 0xFFFFFFFFu - kNativePartyServiceOff) {
        out->status = LocalMatchMapMatchStatus::ManagerAddressOverflow;
        return;
    }
    const unsigned matchInternal = manager + kNativeMatchInternalOff;
    out->service = manager + kNativePartyServiceOff;
    unsigned miVtable = 0u;
    if (!ReadNativeU32(matchInternal, &miVtable)) {
        out->status = LocalMatchMapMatchStatus::MatchInternalNotReady;
        return;
    }
    if (miVtable != NativeImageVa(kNativeMatchInternalVt)) {
        out->status = LocalMatchMapMatchStatus::MatchInternalVtable;
        return;
    }
    if (!ReadNativeU32(matchInternal + kNativeMatchUidLoOff, &out->uidLo) ||
        !ReadNativeU32(matchInternal + kNativeMatchUidHiOff, &out->uidHi)) {
        out->status = LocalMatchMapMatchStatus::MatchInternalUidNotReady;
        return;
    }
    out->status = LocalMatchMapMatchStatus::Ready;
}

void ReadLocalMatchRoster(void*, unsigned service, LocalMatchMapRoster* out) {
    if (!ReadNativeU32(service, &out->serviceVtable) ||
        out->serviceVtable != NativeImageVa(kNativePartyServiceVt)) {
        out->status = LocalMatchMapRosterStatus::PartyServiceVtable;
        return;
    }
    if (!ReadNativeU32(NativeImageVa(kNativePartyServiceVt + kNativeWideSetterSlotOff),
                       &out->setterTarget) || out->setterTarget != NativeImageVa(kLocalMapWideSetterVa)) {
        out->status = LocalMatchMapRosterStatus::PartyServiceWideSetter;
        return;
    }
    unsigned rosterCount = 0u, rosterArray = 0u;
    if (!ReadNativeU32(service + kNativeRosterCountOff, &rosterCount) || rosterCount == 0u) {
        out->status = LocalMatchMapRosterStatus::RosterNotReady;
        return;
    }
    if (rosterCount != 1u || !ReadNativeU32(service + kNativeRosterBeginOff, &rosterArray) ||
        rosterArray == 0u || !ReadableRange(rosterArray, kNativeRosterStride) ||
        !ReadNativeU32(rosterArray, &out->record) || out->record == 0u) {
        out->status = LocalMatchMapRosterStatus::RosterNotExactLocalRecord;
        return;
    }
    if (!ReadableRange(out->record, kNativeWideCountOff + sizeof(unsigned))) {
        out->status = LocalMatchMapRosterStatus::RosterRecordUnreadable;
        return;
    }
    if (!ReadNativeU32(out->record + kNativeRosterStateOff, &out->recordState) ||
        !ReadNativeU32(out->record + kNativeRosterLinkOff, &out->recordLink) ||
        !ReadNativeU32(out->record + kNativeRosterUidLoOff, &out->uidLo) ||
        !ReadNativeU32(out->record + kNativeRosterUidHiOff, &out->uidHi)) {
        out->status = LocalMatchMapRosterStatus::RosterRecordFieldsUnreadable;
        return;
    }
    out->status = LocalMatchMapRosterStatus::Ready;
}

bool LocalMatchRecordIsLive(void*, unsigned state, unsigned link) {
    return state == kNativeRosterStateLive && link != 0u &&
           link <= 0xFFFFFFFFu - kNativeLinkFlagOff &&
           ReadableRange(link + kNativeLinkFlagOff, 1u) &&
           *(const unsigned char*)(link + kNativeLinkFlagOff) != 0u;
}

bool LocalMatchDescriptorAbiIsNative(void*) {
    return sizeof(LocalMatchMapWideDescriptor) == 12u && sizeof(wchar_t) == 2u;
}

void CallLocalMatchMapSetter(void*, unsigned service, unsigned lo, unsigned hi,
                             const LocalMatchMapWideDescriptor* descriptor) {
    typedef void (__stdcall *NativeWideMapSetterFn)(void*, unsigned, unsigned,
                                                     const LocalMatchMapWideDescriptor*);
    NativeWideMapSetterFn setter = (NativeWideMapSetterFn)(ULONG_PTR)
        NativeImageVa(kLocalMapWideSetterVa);
    // The setter copies synchronously; its return register is deliberately ignored.
    setter((void*)service, lo, hi, descriptor);
}

bool ReadLocalMatchStoredWideFields(void*, unsigned record, unsigned* wide,
                                    unsigned* capacity, unsigned* units) {
    return ReadNativeU32(record + kNativeWideFieldOff, wide) &&
           ReadNativeU32(record + kNativeWideCapacityOff, capacity) &&
           ReadNativeU32(record + kNativeWideCountOff, units);
}

const wchar_t* BorrowLocalMatchStoredWide(void*, unsigned wide, unsigned unitsWithNul) {
    return ReadableRange(wide, unitsWithNul * sizeof(wchar_t)) ? (const wchar_t*)wide : 0;
}

LocalMatchMapPorts LocalMatchMapNativePorts() {
    LocalMatchMapPorts ports = {
        0, BorrowLocalMatchMapKey, DecodeLocalMatchMapKey, EncodeLocalMatchMapKey,
        ReadLocalMatchSelectedUid, LocalMatchCurrentThread, LocalMatchClockMs, ReadLocalMatchSession,
        LocalMatchFormIsLive, ReadLocalMatchInternal, ReadLocalMatchRoster, LocalMatchRecordIsLive,
        LocalMatchDescriptorAbiIsNative, CallLocalMatchMapSetter, ReadLocalMatchStoredWideFields,
        BorrowLocalMatchStoredWide, LogLocalMatchMapEvent
    };
    return ports;
}

}  // namespace

bool CaptureNativeLocalMapSelection(unsigned form, unsigned generation) {
    const LocalMatchMapPorts ports = LocalMatchMapNativePorts();
    return g_localMatchMapSelection.Capture(form, generation, ports);
}

void ApplyNativeLocalMapSelection(const char* trigger) {
    const LocalMatchMapPorts ports = LocalMatchMapNativePorts();
    (void)g_localMatchMapSelection.TryApply(trigger, ports);
}

bool SuppressLocalMapReentrantTick() {
    return g_localMatchMapSelection.SuppressReentrantTick();
}

bool LocalMatchMapSetterPending() {
    return g_localMatchMapSelection.IsPending();
}

#undef Log
#undef LSS_UI_PREPARE_LOG

}  // namespace lss::ui
