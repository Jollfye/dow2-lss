#ifndef LSS_LOBBY_LOCAL_START_COUNTDOWN_H
#define LSS_LOBBY_LOCAL_START_COUNTDOWN_H

namespace lss::ui {

// A process-lifetime owner for one local Start's native chat presentation.
// It does not own the native hook, session, configuration, or borrowed text.
class LobbyLocalStartCountdown {
public:
    constexpr LobbyLocalStartCountdown()
        : armed_(false), generation_(0u), form_(0u), arbiter_(0u),
          lastValue_(0xFFFFFFFFu), announced_(false), suppressed_(0u) {}

    void Arm(unsigned form, unsigned generation);
    void Close(const char* reason, unsigned observed = 0u);
    void CloseForForm(unsigned form);
    unsigned OnNativeChat(unsigned* saved);
    bool IsArmed() const { return armed_; }

private:
    friend struct LobbyLocalStartCountdownTestAccess;
    LobbyLocalStartCountdown(const LobbyLocalStartCountdown&) = delete;
    LobbyLocalStartCountdown& operator=(const LobbyLocalStartCountdown&) = delete;

    bool armed_;
    unsigned generation_;
    unsigned form_;
    unsigned arbiter_;
    unsigned lastValue_;
    bool announced_;
    unsigned suppressed_;
};

// Shared with the existing standalone countdown self-test.
bool NativeCountdownChatDistinct(unsigned previousValue, unsigned value);

// Synchronous bridge to the existing interface/native boundaries. References
// and output pointers are borrowed only for the duration of each call.
namespace countdown_native {
bool IsSyntheticEngine();
bool ArmBuildIdentity(unsigned* loadedBase);
bool ArmContext(unsigned form, unsigned generation);
bool ChatHookCurrent();
bool ChatIngressAllowed();
bool CurrentFrozenLocalSession(const unsigned& expectedGeneration, unsigned* frozenGeneration);
bool ReadChatValue(unsigned* saved, const unsigned& expectedForm,
                   unsigned* form, unsigned* value);
bool ReadChatArbiter(unsigned form, unsigned* arbiter);
bool ReadChatArbiterMode(unsigned arbiter, unsigned* mode);
unsigned ChatSiteRuntimeVa();
}  // namespace countdown_native

}  // namespace lss::ui

#endif
