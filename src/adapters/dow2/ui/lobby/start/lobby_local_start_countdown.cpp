#include "lobby_local_start_countdown.h"

#if defined(LSS_UNIFIED_RUNTIME)
#include "../../../runtime/services/diagnostics_sink.h"
#endif

namespace lss::ui {

#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...);
#define COUNTDOWN_LOG(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#else
void Log(const char* fmt, ...);
#define COUNTDOWN_LOG(...) Log(__VA_ARGS__)
#endif

void LobbyLocalStartCountdown::Close(const char* reason, unsigned observed) {
    if (!armed_) return;
    armed_ = false;
    COUNTDOWN_LOG("LSS_UI LOCAL_START_CHAT closed=1 reason=%s generation=%u form=0x%08X "
        "arbiter=0x%08X last_value=%u observed=0x%08X announced=%u suppressed=%u",
        reason, generation_, form_, arbiter_, lastValue_, observed,
        announced_ ? 1u : 0u, suppressed_);
    form_ = arbiter_ = 0u;
}

void LobbyLocalStartCountdown::CloseForForm(unsigned form) {
    if (form == form_) Close("lobby_hidden");
}

void LobbyLocalStartCountdown::Arm(unsigned form, unsigned generation) {
    if (countdown_native::IsSyntheticEngine()) return;
    Close("new_local_start");
    generation_ = generation;
    form_ = form;
    arbiter_ = 0u;
    lastValue_ = 0xFFFFFFFFu;
    announced_ = false;
    suppressed_ = 0u;
    armed_ = true;
    unsigned loadedBase = 0u;
    if (!countdown_native::ArmBuildIdentity(&loadedBase)) {
        Close("arm_build_identity", loadedBase);
        return;
    }
    if (!countdown_native::ArmContext(form, generation)) {
        Close("arm_local_start_context");
        return;
    }
    if (!countdown_native::ChatHookCurrent()) {
        Close("native_chat_hook");
        return;
    }
    COUNTDOWN_LOG("LSS_UI LOCAL_START_CHAT armed=1 generation=%u form=0x%08X "
        "site=0x%08X source=native_last_stand_delegate", generation, form,
        countdown_native::ChatSiteRuntimeVa());
}

bool NativeCountdownChatDistinct(unsigned previousValue, unsigned value) {
    return previousValue != value;
}

unsigned LobbyLocalStartCountdown::OnNativeChat(unsigned* saved) {
    // Zero preserves the entire native chat call. Neither this owner nor its
    // synchronous native bridge reads, retains, changes or frees its text.
    if (!armed_ || !countdown_native::ChatIngressAllowed()) return 0u;
    unsigned frozenGeneration = 0u;
    if (!countdown_native::CurrentFrozenLocalSession(generation_, &frozenGeneration)) {
        Close("frozen_local_generation");
        return 0u;
    }
    unsigned form = 0u, value = 0u;
    if (!countdown_native::ReadChatValue(saved, form_, &form, &value)) return 0u;
    if (value == 0xFFFFFFFFu) {
        Close("native_cancel");
        return 0u;
    }
    if (value > 30u) return 0u;
    unsigned arbiter = 0u;
    if (!countdown_native::ReadChatArbiter(form, &arbiter)) {
        Close("arbiter_identity", arbiter);
        return 0u;
    }
    if (arbiter_ && arbiter != arbiter_) {
        Close("arbiter_changed", arbiter);
        return 0u;
    }
    unsigned mode = 0u;
    if (!countdown_native::ReadChatArbiterMode(arbiter, &mode)) {
        Close("arbiter_last_stand_mode", mode);
        return 0u;
    }
    arbiter_ = arbiter;
    if (lastValue_ != 0xFFFFFFFFu && value > lastValue_) {
        Close("native_value_increased", value);
        return 0u;
    }
    const unsigned previousValue = lastValue_;
    lastValue_ = value;
    if (!announced_) {
        announced_ = true;
        COUNTDOWN_LOG("LSS_UI LOCAL_START_CHAT announced=1 generation=%u form=0x%08X "
            "arbiter=0x%08X native_value=%u source=native_555031",
            frozenGeneration, form, arbiter, value);
        return 0u;
    }
    if (NativeCountdownChatDistinct(previousValue, value)) {
        COUNTDOWN_LOG("LSS_UI LOCAL_START_CHAT progress=1 generation=%u native_value=%u",
            frozenGeneration, value);
        return 0u;
    }
    ++suppressed_;
    if (suppressed_ == 1u)
        COUNTDOWN_LOG("LSS_UI LOCAL_START_CHAT duplicate_suppressed=1 generation=%u form=0x%08X "
            "native_value=%u native_callback_tail=preserved", frozenGeneration, form, value);
    return 1u;
}

#undef COUNTDOWN_LOG

}  // namespace lss::ui
