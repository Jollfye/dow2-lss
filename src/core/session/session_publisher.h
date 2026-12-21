#ifndef LSS_CORE_SESSION_PUBLISHER_H
#define LSS_CORE_SESSION_PUBLISHER_H

#include <windows.h>
#include "session_state.h"
#include "profiles/frozen_paint.h"
#include "profiles/frozen_random_paint.h"
#include "profiles/frozen_host_profile.h"

namespace lss::ui {

// Optional synchronous lobby operations. The presentation borrows the
// session for each call.
struct SessionPublicationPorts {
    void (*bindCustomGearCells)(const LssSessionStateV1*);
    void (*retireCustomGearCells)();
    void (*recordAttempt)();
};

// Windows-aware copy transport owned by the sole SessionCoordinator.
// Native presentation cells are bound or retired through synchronous ports in
// the same publication windows as the session. No borrowed pointer is retained.
class SessionPublisher {
private:
    friend class SessionCoordinator;
    friend struct SessionCoordinatorTestAccess;

    explicit SessionPublisher(SessionPublicationPorts ports);
    SessionPublisher(const SessionPublisher&) = delete;
    SessionPublisher& operator=(const SessionPublisher&) = delete;

    const LssSessionStateV1& Current() const { return session_; }
    bool Snapshot(LssSessionStateV1* out);
    int ReadCustomPaint(unsigned worldSlot, LssFrozenAiPaintV1* out, unsigned outSize);
    int ReadRandomPaint(unsigned worldSlot, unsigned hero, LssFrozenRandomPaintV1* out,
                        unsigned size);
    int ReadHostProfileBank(LssFrozenHostProfileBankV1* out, unsigned size);
    bool ReadHostPaint(const LssSessionStateV1& session, lss::LocalHostPaint* out);
    void PublishReady(const LssSessionStateV1& next);
    bool PublishPreview(LssSessionStateV1& preview);
    void PublishFrozen(const LssSessionStateV1* next, const LssFrozenAiPaintV1* customPaint,
                       const LssFrozenRandomPaintV1 randomPaint[2][LSS_FROZEN_RANDOM_HERO_COUNT],
                       const LssFrozenHostProfileBankV1* host,
                       const lss::LocalHostPaint& hostPaint = {});
    bool PublishFreshLobby(const LssSessionStateV1* next);

    const SessionPublicationPorts ports_;
    LssSessionStateV1 session_;
    LssFrozenAiPaintV1 frozenAiPaint_[2];
    LssFrozenRandomPaintV1 frozenRandomPaint_[2][LSS_FROZEN_RANDOM_HERO_COUNT];
    LssFrozenHostProfileBankV1 frozenHostBank_;
    lss::LocalHostPaint frozenHostPaint_;
    volatile LONG sequence_;
};

}  // namespace lss::ui

#endif
