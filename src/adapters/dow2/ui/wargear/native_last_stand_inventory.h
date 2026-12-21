#ifndef LSS_NATIVE_LAST_STAND_INVENTORY_H
#define LSS_NATIVE_LAST_STAND_INVENTORY_H

#include "../lobby/controls/native_last_stand_lobby.h"
#include "native_last_stand_loadout.h"

namespace lss::dow2 {

struct NativeLastStandInventoryMovie {
    unsigned form;
    unsigned movie;

    bool operator==(const NativeLastStandInventoryMovie& other) const {
        return form == other.form && movie == other.movie;
    }
};

struct NativeLastStandInventoryView {
    void* lobby;
    unsigned form;
    unsigned movie;
    unsigned nativeItem;
    NativeLastStandHostLoadout loadout;
};

enum class NativeLastStandInventoryExit { Ready, Back };
using NativeLastStandInventoryClosing = bool (*)(void*, NativeLastStandInventoryExit,
                                                  const NativeLastStandInventoryView&);
using NativeLastStandInventoryClosed = void (*)(void*, NativeLastStandInventoryExit,
                                                 const NativeLastStandInventoryView&);
using NativeLastStandInventoryOpened = void (*)(unsigned image, const NativeLastStandInventoryView&);

// Use the verified game image and its UI thread. Native references are borrowed
// for the current UI action. The view joins the visible inventory to the row
// selected by its form and to the current Last Stand lobby.
bool ReadCurrentNativeLastStandInventory(unsigned image, DWORD uiThread,
                                         NativeLastStandInventoryView* view);

// The registered inventory movie can receive mode changes while hidden.
bool ReadRegisteredNativeLastStandInventoryMovie(unsigned image, DWORD uiThread,
                                                  NativeLastStandInventoryMovie* view);
bool InvokeNativeLastStandInventoryMovie(unsigned image, DWORD uiThread,
                                         const NativeLastStandInventoryMovie& view, const char* receiver,
                                         NativeLastStandMovieValue* result,
                                         const NativeLastStandMovieValue* args, unsigned count);

// Notify after native host inventory setup on the game UI thread.
bool ObserveNativeLastStandInventoryOpen(unsigned image, DWORD uiThread,
                                         NativeLastStandInventoryOpened opened);

// Observe one terminal action for this form, movie and hero candidate. Repeated
// arms for the same owner are idempotent. The two slots are restored before
// forwarding the original terminal call. Only its synchronous return and
// exact form closure produce a notification.
bool ObserveNativeLastStandInventoryReady(unsigned image, DWORD uiThread,
                                          const NativeLastStandInventoryView& view, void* context,
                                          NativeLastStandInventoryClosed closed,
                                          NativeLastStandInventoryClosing closing = nullptr);

// Release observation on editor or mode retirement. Ordinary closure never
// produces a notification. Call on the same game UI thread as Observe.
bool RetireNativeLastStandInventoryReady(unsigned image, DWORD uiThread);

struct NativeLastStandCompanionInventoryOwner {
    NativeLastStandLobbyMovie lobby;
    NativeLastStandInventoryMovie inventory;
    DWORD uiThread;
    unsigned generation;
    unsigned token;
};

using NativeLastStandCompanionInventoryTerminal = void (*)(void*, NativeLastStandInventoryExit,
    const NativeLastStandCompanionInventoryOwner&);

// Reserve Ready and Back on the exact registered movie before opening it for an
// editable CUSTOM owner. The native item and PBG identify the carrier row.
// Use Close with the same owner to recover a failed reservation.
bool BindNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner,
                                           unsigned nativeItem, unsigned heroPbg, void* context,
                                           NativeLastStandCompanionInventoryTerminal terminal);
// Checks the exact visible owner, carrier, and both terminal delegates.
bool IsCurrentNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner);
// Open the original inventory for its unchanged host carrier. The companion
// editor supplies detached catalogue data and owns the terminal delegates.
bool ShowNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner);
// Release the owned inventory scene and restore both terminal delegates. Also
// retires a reservation on a hidden form. A failed close can be retried.
bool CloseNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner);

} // namespace lss::dow2

#endif
