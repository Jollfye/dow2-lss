#ifndef LSS_ADAPTERS_DOW2_UI_CONTROLS_NATIVE_MESSAGE_BOX_H
#define LSS_ADAPTERS_DOW2_UI_CONTROLS_NATIVE_MESSAGE_BOX_H

namespace lss::dow2 {

// Verifies the pinned DOW2.exe Scaleform FrontEnd message-box entry points:
// - 0x00451E56 (FEMessageBoxManager ctor vtable assignment: 0x01090B80 / 0x01090B94)
// - 0x0045A3CD (GetMessageBoxManager)
// - 0x00AD5FE0 (ShowOkMessageBox)
bool NativeOkMessageBoxPinsOk(unsigned imageBase);

// Verifies that an object returned by GetMessageBoxManager() in FrontEnd carries
// FEMessageBoxManager's primary (+0x00) and BaseSFEManager subobject (+0x0C) vtables
// plus a non-null MessageBoxManager queue sentinel (+0x04), rejecting in-game or
// corrupt pointers.
bool IsValidFrontEndMessageBoxManagerVtables(unsigned imageBase,
                                             unsigned primaryVtable,
                                             unsigned subobjectVtable,
                                             unsigned queueSentinel);

// Displays DOW2.exe's native non-blocking Scaleform OK modal popup on the UI
// thread (`UI\movies\front_end\message_box` via `ShowOkMessageBox`), using
// `Localizer.dll` `LocString(const wchar_t*)`. Safe to call on Main Menu or
// Lobby without blocking the D3D9 render thread.
bool ShowNativeOkMessageBox(unsigned imageBase, const wchar_t* title, const wchar_t* body);

enum class StaleInvitePopupOutcome {
    kNone = 0,
    kDeferredEditorActive,
    kDiscardedInMatch,
    kShown,
    kPopupUnavailable,
};

struct StaleInvitePopupPorts {
    void* context = nullptr;
    bool (*consume_error)(void* context, int* out_error_code) = nullptr;
    bool (*is_in_match)(void* context) = nullptr;
    bool (*is_modal_editor_active)(void* context) = nullptr;
    bool (*show_popup)(void* context, int error_code) = nullptr;
};

// Polls a pending stale-invite error and dispatches the native OK popup when
// neither in-match nor inside a modal hero/wargear editor.
StaleInvitePopupOutcome PollStaleInvitePopup(const StaleInvitePopupPorts& ports,
                                             int* out_error_code = nullptr);

} // namespace lss::dow2

#endif // LSS_ADAPTERS_DOW2_UI_CONTROLS_NATIVE_MESSAGE_BOX_H
