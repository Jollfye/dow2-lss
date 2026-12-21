#include "local_match_map_selection.h"

#include <string.h>

namespace lss::ui {

bool IsCompleteFrozenSession(const LssSessionStateV1* state) {
    if (!state || state->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        state->struct_size < sizeof(*state) || state->phase != LSS_SESSION_FROZEN ||
        state->freeze_generation != state->generation || state->generation == 0u ||
        (state->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) !=
            (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) return false;
    if (state->start_kind == LSS_START_LOCAL)
        return LssSessionAllowsLocalWritesV1(state) != 0;
    return state->start_kind == LSS_START_VANILLA_SEARCH &&
           state->global_mode == LSS_MODE_VANILLA && state->legacy_mode <= 1u;
}

void LocalMatchMapSelection::Reset() {
    state_ = LocalMatchMapState::Idle;
    form_ = 0u;
    threadId_ = 0u;
    generation_ = 0u;
    mapIndex_ = 0u;
    uidLo_ = uidHi_ = 0xFFFFFFFFu;
    utf8Bytes_ = utf16Units_ = 0u;
    startedAt_ = 0u;
    attempts_ = reentrantTicks_ = 0u;
    lastWait_ = "";
    memset(utf8_, 0, sizeof(utf8_));
    memset(wide_, 0, sizeof(wide_));
}

LocalMatchMapEvent LocalMatchMapSelection::BaseEvent(LocalMatchMapEventKind kind,
                                                     const char* reason,
                                                     const char* trigger) const {
    LocalMatchMapEvent event = {};
    event.kind = kind;
    event.reason = reason;
    event.trigger = trigger;
    event.form = form_;
    event.generation = generation_;
    event.attempts = attempts_;
    event.mapIndex = mapIndex_;
    event.uidLo = uidLo_;
    event.uidHi = uidHi_;
    event.reentrantTicks = reentrantTicks_;
    event.bytes = utf8Bytes_;
    event.utf16Units = utf16Units_;
    event.utf8 = utf8_;
    event.startThread = threadId_;
    return event;
}

bool LocalMatchMapSelection::Capture(unsigned form, unsigned generation,
                                     const LocalMatchMapPorts& ports) {
    Reset();
    LocalMatchMapBorrowedKey key = {};
    ports.borrowSelectedKey(ports.context, form, &key);
    const char* refusal = 0;
    switch (key.status) {
    case LocalMatchMapKeyStatus::Ready: break;
    case LocalMatchMapKeyStatus::StartFormNotLive: refusal = "start_form_not_live"; break;
    case LocalMatchMapKeyStatus::MapVectorInvalid: refusal = "map_vector_invalid"; break;
    case LocalMatchMapKeyStatus::SelectedIndexUnreadable: refusal = "selected_index_unreadable"; break;
    case LocalMatchMapKeyStatus::SelectedIndexOutOfRange: refusal = "selected_index_out_of_range"; break;
    case LocalMatchMapKeyStatus::SelectedEntryUnreadable: refusal = "selected_entry_unreadable"; break;
    case LocalMatchMapKeyStatus::SelectedKeyEmptyOrUnterminated:
        refusal = "selected_key_empty_or_unterminated"; break;
    }
    LocalMatchMapEvent event = BaseEvent(LocalMatchMapEventKind::CaptureRefused, refusal, 0);
    event.form = form;
    event.generation = generation;
    event.mapIndex = key.index;
    event.begin = key.begin;
    event.end = key.end;
    event.count = key.count;
    event.entry = key.entry;
    event.bytes = key.bytes;
    if (refusal) {
        ports.event(ports.context, &event);
        state_ = LocalMatchMapState::Terminal;
        return false;
    }

    const int wideUnits = ports.decodeUtf8(ports.context, key.key, key.bytes, wide_,
                                           kLocalMatchMapKeyCapacity);
    if (wideUnits <= 0 || (unsigned)wideUnits >= kLocalMatchMapKeyCapacity) {
        event.reason = "utf8_to_utf16_failed";
        ports.event(ports.context, &event);
        state_ = LocalMatchMapState::Terminal;
        return false;
    }
    char roundTrip[kLocalMatchMapKeyCapacity];
    memset(roundTrip, 0, sizeof(roundTrip));
    const int roundTripBytes = ports.encodeUtf16(ports.context, wide_, (unsigned)wideUnits,
                                                 roundTrip, kLocalMatchMapKeyCapacity);
    if (roundTripBytes != (int)key.bytes || memcmp(roundTrip, key.key, key.bytes) != 0) {
        event.reason = "utf8_roundtrip_mismatch";
        event.roundTripBytes = roundTripBytes;
        ports.event(ports.context, &event);
        state_ = LocalMatchMapState::Terminal;
        return false;
    }
    wide_[wideUnits] = L'\0';
    memcpy(utf8_, key.key, key.bytes);
    utf8_[key.bytes] = '\0';

    unsigned uidLo = 0u, uidHi = 0u;
    if (!ports.readSelectedUid(ports.context, &uidLo, &uidHi) ||
        (uidLo == 0xFFFFFFFFu && uidHi == 0xFFFFFFFFu)) {
        event.reason = "selected_uid_unreadable_or_unset";
        event.uidLo = uidLo;
        event.uidHi = uidHi;
        ports.event(ports.context, &event);
        state_ = LocalMatchMapState::Terminal;
        return false;
    }
    form_ = form;
    threadId_ = ports.currentThread(ports.context);
    generation_ = generation;
    mapIndex_ = key.index;
    uidLo_ = uidLo;
    uidHi_ = uidHi;
    utf8Bytes_ = key.bytes;
    utf16Units_ = (unsigned)wideUnits;
    startedAt_ = ports.clockMs(ports.context);
    state_ = LocalMatchMapState::Pending;
    event = BaseEvent(LocalMatchMapEventKind::Captured, 0, 0);
    ports.event(ports.context, &event);
    return true;
}

bool LocalMatchMapSelection::SuppressReentrantTick() {
    if (state_ != LocalMatchMapState::Applying) return false;
    ++reentrantTicks_;
    return true;
}

LocalMatchMapAttempt LocalMatchMapSelection::Terminal(const LocalMatchMapPorts& ports,
                                                       const char* reason, const char* trigger,
                                                       unsigned miLo, unsigned miHi,
                                                       unsigned service, unsigned record) {
    const unsigned elapsed = startedAt_ ? (unsigned)(ports.clockMs(ports.context) - startedAt_) : 0u;
    LocalMatchMapEvent event = BaseEvent(LocalMatchMapEventKind::Terminal, reason, trigger);
    event.elapsed = elapsed;
    event.miLo = miLo;
    event.miHi = miHi;
    event.service = service;
    event.record = record;
    ports.event(ports.context, &event);
    state_ = LocalMatchMapState::Terminal;
    return LocalMatchMapAttempt::Terminal;
}

LocalMatchMapAttempt LocalMatchMapSelection::Wait(const LocalMatchMapPorts& ports,
                                                   const char* reason, const char* trigger,
                                                   unsigned miLo, unsigned miHi,
                                                   unsigned service, unsigned record,
                                                   unsigned elapsed) {
    if (elapsed >= kLocalMatchMapDeadlineMs)
        return Terminal(ports, "readiness_deadline", trigger, miLo, miHi, service, record);
    if (lstrcmpA(lastWait_, reason) == 0) return LocalMatchMapAttempt::Waiting;
    LocalMatchMapEvent event = BaseEvent(LocalMatchMapEventKind::Wait, reason, trigger);
    event.elapsed = elapsed;
    event.miLo = miLo;
    event.miHi = miHi;
    event.service = service;
    event.record = record;
    ports.event(ports.context, &event);
    lastWait_ = reason;
    return LocalMatchMapAttempt::Waiting;
}

LocalMatchMapAttempt LocalMatchMapSelection::TryApply(const char* trigger,
                                                      const LocalMatchMapPorts& ports) {
    if (state_ == LocalMatchMapState::Applying) {
        ++reentrantTicks_;
        return LocalMatchMapAttempt::Reentrant;
    }
    if (state_ != LocalMatchMapState::Pending) return LocalMatchMapAttempt::Inactive;
    ++attempts_;
    unsigned elapsed = (unsigned)(ports.clockMs(ports.context) - startedAt_);

    LssSessionStateV1 current;
    if (!ports.readSession(ports.context, &current) || !IsCompleteFrozenSession(&current) ||
        current.start_kind != LSS_START_LOCAL || current.generation != generation_ ||
        current.freeze_generation != generation_ ||
        (current.global_mode != LSS_MODE_SOLO && current.global_mode != LSS_MODE_AI)) {
        return Terminal(ports, "frozen_generation_changed", trigger,
                        0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u);
    }
    if (ports.currentThread(ports.context) != threadId_)
        return Terminal(ports, "engine_thread_changed", trigger,
                        0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u);
    if (!ports.formIsLive(ports.context, form_))
        return Terminal(ports, "start_form_no_longer_live", trigger,
                        0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u);

    LocalMatchMapMatch match = {};
    match.uidLo = match.uidHi = 0xFFFFFFFFu;
    ports.readMatch(ports.context, &match);
    switch (match.status) {
    case LocalMatchMapMatchStatus::ManagerNotReady:
        return Wait(ports, "manager_not_ready", trigger, match.uidLo, match.uidHi, 0u, 0u, elapsed);
    case LocalMatchMapMatchStatus::ManagerAddressOverflow:
        return Terminal(ports, "manager_address_overflow", trigger, match.uidLo, match.uidHi, 0u, 0u);
    case LocalMatchMapMatchStatus::MatchInternalNotReady:
        return Wait(ports, "matchinternal_not_ready", trigger, match.uidLo, match.uidHi,
                    match.service, 0u, elapsed);
    case LocalMatchMapMatchStatus::MatchInternalVtable:
        return Terminal(ports, "matchinternal_vtable", trigger, match.uidLo, match.uidHi,
                        match.service, 0u);
    case LocalMatchMapMatchStatus::MatchInternalUidNotReady:
        return Wait(ports, "matchinternal_uid_not_ready", trigger, match.uidLo, match.uidHi,
                    match.service, 0u, elapsed);
    case LocalMatchMapMatchStatus::Ready: break;
    }
    if (match.uidLo == 0xFFFFFFFFu && match.uidHi == 0xFFFFFFFFu)
        return Wait(ports, "matchinternal_uid_unset", trigger, match.uidLo, match.uidHi,
                    match.service, 0u, elapsed);
    if (match.uidLo != uidLo_ || match.uidHi != uidHi_)
        return Terminal(ports, "matchinternal_uid_mismatch", trigger, match.uidLo, match.uidHi,
                        match.service, 0u);
    elapsed = (unsigned)(ports.clockMs(ports.context) - startedAt_);
    if (elapsed >= kLocalMatchMapDeadlineMs)
        return Terminal(ports, "readiness_deadline", trigger, match.uidLo, match.uidHi, 0u, 0u);

    LocalMatchMapRoster roster = {};
    ports.readRoster(ports.context, match.service, &roster);
    switch (roster.status) {
    case LocalMatchMapRosterStatus::PartyServiceVtable:
        return Terminal(ports, "party_service_vtable", trigger, match.uidLo, match.uidHi,
                        match.service, 0u);
    case LocalMatchMapRosterStatus::PartyServiceWideSetter:
        return Terminal(ports, "party_service_wide_setter", trigger, match.uidLo, match.uidHi,
                        match.service, 0u);
    case LocalMatchMapRosterStatus::RosterNotReady:
        return Wait(ports, "roster_not_ready", trigger, match.uidLo, match.uidHi,
                    match.service, 0u, elapsed);
    case LocalMatchMapRosterStatus::RosterNotExactLocalRecord:
        return Terminal(ports, "roster_not_exact_local_record", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);
    case LocalMatchMapRosterStatus::RosterRecordUnreadable:
        return Terminal(ports, "roster_record_unreadable", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);
    case LocalMatchMapRosterStatus::RosterRecordFieldsUnreadable:
        return Terminal(ports, "roster_record_fields_unreadable", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);
    case LocalMatchMapRosterStatus::Ready: break;
    }
    if (roster.uidLo != uidLo_ || roster.uidHi != uidHi_)
        return Terminal(ports, "roster_record_uid_mismatch", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);
    if (!ports.recordIsLive(ports.context, roster.recordState, roster.recordLink))
        return Terminal(ports, "roster_record_not_live", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);

    elapsed = (unsigned)(ports.clockMs(ports.context) - startedAt_);
    if (elapsed >= kLocalMatchMapDeadlineMs)
        return Terminal(ports, "readiness_deadline", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);
    if (!ports.descriptorAbiIsNative(ports.context))
        return Terminal(ports, "native_descriptor_abi", trigger, match.uidLo, match.uidHi,
                        match.service, roster.record);
    LocalMatchMapWideDescriptor descriptor;
    descriptor.data = wide_;
    descriptor.capacity = utf16Units_ + 1u;
    descriptor.units = utf16Units_;
    state_ = LocalMatchMapState::Applying;
    ports.callSetter(ports.context, match.service, uidLo_, uidHi_, &descriptor);

    unsigned storedWide = 0u, storedCapacity = 0u, storedUnits = 0u;
    bool readbackOk = ports.readStoredWideFields(ports.context, roster.record, &storedWide,
                                                &storedCapacity, &storedUnits) &&
                      storedUnits == utf16Units_ && storedCapacity >= storedUnits + 1u &&
                      storedWide != 0u;
    if (readbackOk) {
        const wchar_t* saved = ports.borrowStoredWide(ports.context, storedWide, storedUnits + 1u);
        readbackOk = saved && memcmp(saved, wide_, utf16Units_ * sizeof(wchar_t)) == 0 &&
                     saved[utf16Units_] == L'\0';
    }
    const unsigned appliedElapsed = (unsigned)(ports.clockMs(ports.context) - startedAt_);
    state_ = readbackOk ? LocalMatchMapState::Applied : LocalMatchMapState::Terminal;
    LocalMatchMapEvent event = BaseEvent(LocalMatchMapEventKind::Applied,
                                         readbackOk ? 0 : "setter_readback_mismatch", trigger);
    event.elapsed = appliedElapsed;
    event.miLo = match.uidLo;
    event.miHi = match.uidHi;
    event.service = match.service;
    event.serviceVtable = roster.serviceVtable;
    event.setterTarget = roster.setterTarget;
    event.record = roster.record;
    event.recordState = roster.recordState;
    event.recordUidLo = roster.uidLo;
    event.recordUidHi = roster.uidHi;
    event.readback = readbackOk ? 1u : 0u;
    event.storedUnits = storedUnits;
    event.storedCapacity = storedCapacity;
    ports.event(ports.context, &event);
    return readbackOk ? LocalMatchMapAttempt::Applied : LocalMatchMapAttempt::Terminal;
}

}  // namespace lss::ui
