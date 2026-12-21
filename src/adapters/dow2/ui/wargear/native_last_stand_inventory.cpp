#include "native_last_stand_inventory.h"

#include "../../runtime/game_image/native_memory_guard.h"
#include "../../runtime/game_image/native_last_stand_manager.h"
#include <string.h>

namespace lss::dow2 {
namespace {

using native_memory::ReadU8;
using native_memory::ReadU32;

constexpr unsigned kFormRegistryRva = 0x00F35088u;
constexpr unsigned kInventoryKeyRva = 0x00EBB6FCu;
constexpr unsigned kLookupFormRva = 0x00280120u;
constexpr unsigned kInventoryVtableRva = 0x00C98DF0u;
constexpr unsigned kMovieHelperVtableRva = 0x00CBAC98u;
constexpr unsigned kInventorySelectionOffset = 0x2B98u;
constexpr unsigned kReadyWidgetOffset = 0x294u;
constexpr unsigned kBackWidgetOffset = 0x290u;
constexpr unsigned kWidgetVtableRva = 0x00CBB2A8u;
constexpr unsigned kWidgetReleaseRva = 0x00288370u;
constexpr unsigned kWidgetCallbackCallRva = 0x002883BFu;
constexpr unsigned kWidgetCallbackReturnRva = 0x002883D3u;
constexpr unsigned kWidgetContextOffset = 0x230u;
constexpr unsigned kWidgetCallbackOffset = 0x234u;
constexpr unsigned kReadyCallbackRva = 0x000A4780u;
constexpr unsigned kBackCallbackRva = 0x000A4692u;
constexpr unsigned kInventoryVisibilityRva = 0x00282730u;
constexpr unsigned kInventoryVisibilityMethodRva = 0x000A3961u;
constexpr unsigned kInventoryVisibilitySlotRva = kInventoryVtableRva + 0x20u;
constexpr unsigned kInventorySceneOffset = 0x2CB8u;
constexpr unsigned char kInventoryVisibilityEntry[] = {
    0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xE9
};

struct InventoryForm {
    unsigned form;
    unsigned movie;
    unsigned helper;
    unsigned char visible;
};

struct TerminalWidget {
    unsigned widget;
    unsigned callback;
};

struct InventoryObservation {
    unsigned image;
    DWORD thread;
    InventoryForm inventory;
    NativeLastStandInventoryView view;
    TerminalWidget ready;
    TerminalWidget back;
    void* context;
    NativeLastStandInventoryClosed closed;
    NativeLastStandInventoryClosing closing;
};

InventoryObservation observation = {};

struct InventoryOpenObservation {
    DWORD thread = 0u;
    NativeLastStandInventoryOpened opened = nullptr;
};

InventoryOpenObservation openObservation = {};

struct CompanionInventoryObservation {
    unsigned image;
    NativeLastStandCompanionInventoryOwner owner;
    InventoryForm inventory;
    unsigned nativeItem;
    unsigned heroPbg;
    unsigned carrier;
    TerminalWidget ready;
    TerminalWidget back;
    void* context;
    NativeLastStandCompanionInventoryTerminal terminal;
};

CompanionInventoryObservation companionObservation = {};
bool changingCompanionInventory = false;
bool dispatchingCompanionInventory = false;

struct CompanionInventoryChange {
    CompanionInventoryChange() { changingCompanionInventory = true; }
    ~CompanionInventoryChange() { changingCompanionInventory = false; }
    CompanionInventoryChange(const CompanionInventoryChange&) = delete;
    CompanionInventoryChange& operator=(const CompanionInventoryChange&) = delete;
};

void __fastcall OnReady(void* form, void*, void* widget, unsigned event);
void __fastcall OnBack(void* form, void*, void* widget, unsigned event);
void __fastcall OnCompanionReady(void* form, void*, void* widget, unsigned event);
void __fastcall OnCompanionBack(void* form, void*, void* widget, unsigned event);

bool OnGameUiThread(unsigned image, DWORD thread) {
    return thread && GetCurrentThreadId() == thread && image &&
        image == reinterpret_cast<unsigned>(GetModuleHandleW(nullptr)) &&
        image <= UINT_MAX - kFormRegistryRva - sizeof(unsigned);
}

template <size_t N>
bool NativeCodeMatches(unsigned image, unsigned address, const unsigned char (&bytes)[N]) {
    return native_memory::PageExecutableInImage(address, image) && native_memory::PageCovers(address, N) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, N) == 0;
}

bool ExecutableMovieEntry(unsigned address) {
    MEMORY_BASIC_INFORMATION region;
    return address && VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) &&
        native_memory::PageExecutableInImage(address, reinterpret_cast<unsigned>(region.AllocationBase));
}

struct InventoryMovieCalls {
    unsigned invoke;
    unsigned retain;
    unsigned release;
};

bool ResolveInventoryMovieCalls(unsigned image, unsigned movie, InventoryMovieCalls* out) {
    // This form uses the retained movie interface. Validate the game's
    // inventory calling sequence and the actual object's three entry points.
    constexpr unsigned char retainBytes[] = {
        0x51, 0x8B, 0x4E, 0x04, 0x85, 0xC9, 0xC7, 0x04, 0x24, 0, 0, 0, 0,
        0x74, 0x07, 0x8B, 0x41, 0x08, 0x8B, 0x10, 0xFF, 0xD2, 0x8B, 0x46,
        0x04, 0x89, 0x07, 0x8B, 0xC7, 0x59, 0xC3
    };
    constexpr unsigned char invokeBytes[] = {
        0x8B, 0x08, 0x8B, 0x01, 0x53, 0x68, 0xF0, 0x8C, 0x09, 0x01, 0xFF, 0x50, 0x48
    };
    constexpr unsigned char releaseBytes[] = {0x8B, 0x41, 0x08, 0x33, 0xD2, 0xFF, 0x50, 0x04};
    unsigned vtable = 0u, references = 0u;
    return NativeCodeMatches(image, image + 0x00282450u, retainBytes) &&
        NativeCodeMatches(image, image + 0x000A43E9u, invokeBytes) &&
        NativeCodeMatches(image, image + 0x000A4406u, releaseBytes) &&
        native_memory::RangeReadable(movie, 12u) && ReadU32(movie, &vtable) &&
        vtable && vtable <= UINT_MAX - 0x4Cu && ReadU32(movie + 8u, &references) &&
        references && references <= UINT_MAX - 8u && ReadU32(vtable + 0x48u, &out->invoke) &&
        ReadU32(references, &out->retain) && ReadU32(references + 4u, &out->release) &&
        ExecutableMovieEntry(out->invoke) && ExecutableMovieEntry(out->retain) && ExecutableMovieEntry(out->release);
}

bool LookupInventoryForm(unsigned image, unsigned* form) {
    unsigned registry = 0u, key = 0u;
    if (!ReadU32(image + kFormRegistryRva, &registry) || !native_memory::RangeReadable(registry, 0x46u) ||
        !ReadU32(image + kInventoryKeyRva, &key) || key > 0x10000u) return false;

    const unsigned lookup = image + kLookupFormRva;
    unsigned char expected[] = {
        0x64, 0xA1, 0, 0, 0, 0, 0x6A, 0xFF, 0x68, 0, 0, 0, 0,
        0x50, 0x64, 0x89, 0x25, 0, 0, 0, 0, 0x83, 0xEC, 0x08, 0x85, 0xFF,
        0x53, 0x55, 0x56, 0x8B, 0xF1
    };
    const unsigned exceptionHandler = image + 0x00ABF078u;
    memcpy(expected + 9u, &exceptionHandler, sizeof(exceptionHandler));
    if (!NativeCodeMatches(image, lookup, expected)) return false;

    // The stock lookup takes the registry in ECX, the form key in EDI and no stack arguments.
    unsigned found = 0u;
    __asm__ __volatile__("call *%[lookup]"
        : "=a"(found), "+c"(registry), "+D"(key)
        : [lookup] "m"(lookup)
        : "edx", "memory", "cc");
    unsigned foundKey = 0u, vtable = 0u;
    if (found && (found > UINT_MAX - 0x0Cu || !ReadU32(found, &vtable) ||
        vtable != image + kInventoryVtableRva || !ReadU32(found + 8u, &foundKey) || foundKey != key)) return false;
    *form = found;
    return true;
}

bool ReadInventoryForm(unsigned image, InventoryForm* inventory) {
    InventoryForm current = {};
    unsigned helperVtable = 0u;
    unsigned char initialized = 0u;
    if (!LookupInventoryForm(image, &current.form) || !current.form ||
        current.form > UINT_MAX - kInventorySelectionOffset - sizeof(unsigned) ||
        !ReadU32(current.form + 4u, &current.movie) || !native_memory::RangeReadable(current.movie, sizeof(unsigned)) ||
        !ReadU32(current.form + 0x18u, &current.helper) || !ReadU32(current.helper, &helperVtable) ||
        helperVtable != image + kMovieHelperVtableRva ||
        !ReadU8(current.form + 0x1Cu, &current.visible) || current.visible > 1u ||
        !ReadU8(current.form + 0x24u, &initialized) || !initialized) return false;
    *inventory = current;
    return true;
}

bool ReadInventoryProviderRow(unsigned image, unsigned nativeItem, unsigned* row) {
    constexpr unsigned providerOffset = 0x10u;
    constexpr unsigned maxRows = 256u;
    if (image > UINT_MAX - kLastStandManagerRva) return false;

    unsigned manager = 0u, provider = 0u, begin = 0u, end = 0u;
    return ReadU32(image + kLastStandManagerRva, &manager) && manager && manager <= UINT_MAX - providerOffset &&
        ReadU32(manager + providerOffset, &provider) && provider && provider <= UINT_MAX - 4u &&
        ReadU32(provider, &begin) && ReadU32(provider + 4u, &end) && begin && end > begin &&
        ((begin | end) % sizeof(unsigned)) == 0u && (end - begin) / sizeof(unsigned) <= maxRows &&
        nativeItem < (end - begin) / sizeof(unsigned) &&
        ReadU32(begin + nativeItem * sizeof(unsigned), row) && *row;
}

bool ReadInventorySelection(unsigned image, unsigned form, NativeLastStandInventoryView* view) {
    // The visible form's index is the provider vector index used by 004A4020.
    unsigned row = 0u;
    return ReadU32(form + kInventorySelectionOffset, &view->nativeItem) &&
        ReadInventoryProviderRow(image, view->nativeItem, &row) &&
        ReadNativeLastStandHostLoadout(image, &view->loadout) &&
        view->loadout.selectedRow == reinterpret_cast<const NativeLastStandInventoryRecord*>(row);
}

bool ReadInventoryView(unsigned image, const InventoryForm& inventory, NativeLastStandInventoryView* view) {
    NativeLastStandLobbyMovie lobby = {};
    NativeLastStandInventoryView current = {};
    if (inventory.visible != 1u || !ReadCurrentNativeLastStandLobbyMovie(image, &lobby) ||
        !ReadInventorySelection(image, inventory.form, &current)) return false;
    current.lobby = lobby.form;
    current.form = inventory.form;
    current.movie = inventory.movie;
    *view = current;
    return true;
}

unsigned __fastcall NotifyInventoryVisibility(void* form, void*) {
    const auto image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    using Notify = unsigned (__thiscall *)(void*);
    const unsigned result = reinterpret_cast<Notify>(image + kInventoryVisibilityMethodRva)(form);
    if (openObservation.thread == GetCurrentThreadId() && !companionObservation.image) {
        NativeLastStandInventoryView current;
        if (ReadCurrentNativeLastStandInventory(image, openObservation.thread, &current) &&
            current.form == reinterpret_cast<unsigned>(form)) openObservation.opened(image, current);
    }
    return result;
}

bool SameCandidate(const NativeLastStandInventoryView& a, const NativeLastStandInventoryView& b) {
    return a.lobby == b.lobby && a.form == b.form && a.movie == b.movie && a.nativeItem == b.nativeItem &&
        a.loadout.selectedRow == b.loadout.selectedRow && a.loadout.heroPbg == b.loadout.heroPbg;
}

bool ReadTerminalWidget(unsigned image, unsigned form, unsigned formLink, TerminalWidget* out) {
    unsigned widget = 0u, vtable = 0u, release = 0u, context = 0u, callback = 0u;
    if (!ReadU32(form + formLink, &widget) || !widget || widget > UINT_MAX - kWidgetCallbackOffset - sizeof(unsigned) ||
        !ReadU32(widget, &vtable) || vtable != image + kWidgetVtableRva ||
        !ReadU32(vtable + 0x10u, &release) || release != image + kWidgetReleaseRva ||
        !ReadU32(widget + kWidgetContextOffset, &context) || context != form ||
        !ReadU32(widget + kWidgetCallbackOffset, &callback)) return false;
    *out = {widget, callback};
    return true;
}

bool ReplaceTerminalSlot(unsigned widget, unsigned before, unsigned after) {
    const unsigned slot = widget + kWidgetCallbackOffset;
    if (slot % alignof(LONG) || !native_memory::PageWritable(slot, sizeof(LONG))) return false;
    return static_cast<unsigned>(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(slot),
        static_cast<LONG>(after), static_cast<LONG>(before))) == before;
}

bool RestoreTerminalSlot(unsigned image, unsigned form, unsigned link, TerminalWidget bound, unsigned thunk) {
    // A stock replacement of the widget or delegate has already taken back the slot.
    unsigned current = 0u;
    if (!ReadU32(form + link, &current)) return false;
    if (current != bound.widget) return true;
    TerminalWidget live = {};
    if (!ReadTerminalWidget(image, form, link, &live)) return false;
    return live.callback != thunk || ReplaceTerminalSlot(live.widget, thunk, bound.callback);
}

bool TerminalAbiMatches(unsigned image) {
    // The release method calls the delegate with ECX=context and (widget, event)
    // on the stack. It ignores the return register. Both delegates end in RET 8.
    constexpr unsigned char call[] = {
        0x8B, 0x54, 0x24, 0x08, 0x8B, 0x8E, 0x30, 0x02, 0, 0,
        0x8B, 0x86, 0x34, 0x02, 0, 0, 0x52, 0x56, 0xFF, 0xD0, 0x5E, 0xC2, 0x04, 0
    };
    unsigned char ready[] = {0xB8, 0, 0, 0, 0, 0xE8, 0x4A, 0x67, 0x90, 0x00};
    unsigned char back[] = {0xB8, 0, 0, 0, 0, 0xE8, 0x38, 0x68, 0x90, 0x00};
    const unsigned readyExceptionHandler = image + 0x00AF7037u;
    const unsigned backExceptionHandler = image + 0x00B1AE71u;
    memcpy(ready + 1u, &readyExceptionHandler, sizeof(readyExceptionHandler));
    memcpy(back + 1u, &backExceptionHandler, sizeof(backExceptionHandler));
    constexpr unsigned char tail[] = {0xC9, 0xC2, 0x08, 0x00};
    return NativeCodeMatches(image, image + kWidgetCallbackCallRva, call) &&
        NativeCodeMatches(image, image + kReadyCallbackRva, ready) &&
        NativeCodeMatches(image, image + kBackCallbackRva, back) &&
        NativeCodeMatches(image, image + 0x000A4816u, tail) && NativeCodeMatches(image, image + 0x000A477Cu, tail);
}

bool OnCompanionInventoryThread(unsigned image, const NativeLastStandCompanionInventoryOwner& owner) {
    return owner.generation && owner.token && owner.lobby.form && owner.lobby.movie &&
        owner.inventory.form && owner.inventory.movie && OnGameUiThread(image, owner.uiThread);
}

bool SameCompanionOwner(const NativeLastStandCompanionInventoryOwner& first,
                        const NativeLastStandCompanionInventoryOwner& second) {
    return first.lobby == second.lobby && first.inventory == second.inventory &&
        first.uiThread == second.uiThread && first.generation == second.generation && first.token == second.token;
}

bool CompanionLobbyMatches(unsigned image, const NativeLastStandCompanionInventoryOwner& owner) {
    NativeLastStandLobbyMovie lobby = {};
    return ReadCurrentNativeLastStandLobbyMovie(image, &lobby) && lobby == owner.lobby;
}

bool ReadCompanionCarrier(unsigned image, unsigned nativeItem, unsigned heroPbg, unsigned* row) {
    unsigned currentHero = 0u;
    return heroPbg && ReadInventoryProviderRow(image, nativeItem, row) &&
        native_memory::RangeReadable(*row, sizeof(NativeLastStandInventoryRecord)) &&
        ReadU32(*row, &currentHero) && currentHero == heroPbg;
}

bool ReadOwnedCompanionInventory(unsigned image, const CompanionInventoryObservation& bound, InventoryForm* inventory) {
    return ReadInventoryForm(image, inventory) && inventory->form == bound.owner.inventory.form &&
        inventory->movie == bound.owner.inventory.movie && inventory->helper == bound.inventory.helper;
}

bool ReadCompanionInventoryScene(const InventoryForm& inventory, unsigned* holder, unsigned* renderer) {
    unsigned mode = 0u;
    return inventory.form <= UINT_MAX - kInventorySceneOffset - sizeof(unsigned) &&
        ReadU32(inventory.form + kInventorySceneOffset, holder) && *holder &&
        *holder <= UINT_MAX - 2u * sizeof(unsigned) && ReadU32(*holder, &mode) &&
        ReadU32(*holder + sizeof(unsigned), renderer) && (!mode || *renderer) &&
        (!*renderer || native_memory::RangeReadable(*renderer, 0x1Cu));
}

bool CanHideCompanionInventory(unsigned image, const InventoryForm& inventory) {
    const unsigned nativeMethod = image + kInventoryVisibilityMethodRva;
    unsigned entry = 0u;
    if (!ReadU32(image + kInventoryVisibilitySlotRva, &entry)) return false;
    const bool ownBridge = entry == reinterpret_cast<unsigned>(&NotifyInventoryVisibility) &&
        openObservation.thread == GetCurrentThreadId() && openObservation.opened;
    if (entry != nativeMethod && !ownBridge) return false;

    unsigned char visibility[] = {
        0x38, 0x46, 0x1C, 0x74, 0x20, 0x84, 0xC0, 0x88, 0x46, 0x1C, 0x74, 0x10, 0x8B, 0xCE,
        0xE8, 0x2D, 0xF9, 0xFF, 0xFF, 0xA1, 0, 0, 0, 0, 0xC6, 0x40, 0x44, 0x01,
        0x8B, 0x16, 0x8B, 0x42, 0x20, 0x8B, 0xCE, 0xFF, 0xE0, 0xC3
    };
    const unsigned registry = image + kFormRegistryRva;
    memcpy(visibility + 20u, &registry, sizeof(registry));
    constexpr unsigned char closeBranch[] = {
        0x8B, 0xB0, 0x08, 0x01, 0, 0, 0x8B, 0x46, 0x1C, 0x83, 0x78, 0x3C, 0x05, 0x75, 0x22
    };
    constexpr unsigned char releaseScene[] = {
        0x8D, 0xBD, 0xB8, 0x2C, 0, 0, 0x8B, 0x07, 0x39, 0x18, 0x74, 0x08, 0x53, 0x8B, 0xF5,
        0xE8, 0xD9, 0x06, 0, 0, 0x8B, 0x3F, 0xE8, 0xCD, 0xE4, 0xFF, 0xFF, 0xE8, 0xC4, 0xE2, 0xFF, 0xFF
    };
    unsigned holder = 0u, renderer = 0u;
    return NativeCodeMatches(image, image + kInventoryVisibilityRva, visibility) &&
        NativeCodeMatches(image, nativeMethod, kInventoryVisibilityEntry) &&
        NativeCodeMatches(image, image + 0x000A3AA3u, closeBranch) &&
        NativeCodeMatches(image, image + 0x000A3ADAu, releaseScene) &&
        ReadCompanionInventoryScene(inventory, &holder, &renderer) && (inventory.visible || !renderer);
}

void SetCompanionInventoryVisible(unsigned image, unsigned form, bool show) {
    unsigned visible = show ? 1u : 0u;
    const unsigned entry = image + kInventoryVisibilityRva;
    __asm__ __volatile__("call *%[entry]" : "+a"(visible), "+S"(form)
        : [entry] "m"(entry) : "ecx", "edx", "memory", "cc");
}

bool CompanionTerminalsInstalled(unsigned image, const CompanionInventoryObservation& bound) {
    TerminalWidget ready = {}, back = {};
    return ReadTerminalWidget(image, bound.inventory.form, kReadyWidgetOffset, &ready) &&
        ReadTerminalWidget(image, bound.inventory.form, kBackWidgetOffset, &back) &&
        ready.widget == bound.ready.widget && ready.callback == reinterpret_cast<unsigned>(&OnCompanionReady) &&
        back.widget == bound.back.widget && back.callback == reinterpret_cast<unsigned>(&OnCompanionBack);
}

bool RestoreCompanionTerminals(unsigned image, const CompanionInventoryObservation& bound) {
    const bool ready = RestoreTerminalSlot(image, bound.inventory.form, kReadyWidgetOffset, bound.ready,
                                           reinterpret_cast<unsigned>(&OnCompanionReady));
    const bool back = RestoreTerminalSlot(image, bound.inventory.form, kBackWidgetOffset, bound.back,
                                          reinterpret_cast<unsigned>(&OnCompanionBack));
    return ready && back;
}

bool CompanionInventoryMatches(unsigned image, const CompanionInventoryObservation& bound) {
    InventoryForm inventory = {};
    unsigned nativeItem = 0u, carrier = 0u;
    return bound.terminal && CompanionLobbyMatches(image, bound.owner) &&
        ReadOwnedCompanionInventory(image, bound, &inventory) && inventory.visible &&
        ReadU32(inventory.form + kInventorySelectionOffset, &nativeItem) && nativeItem == bound.nativeItem &&
        ReadCompanionCarrier(image, nativeItem, bound.heroPbg, &carrier) && carrier == bound.carrier &&
        CompanionTerminalsInstalled(image, bound);
}

void DispatchCompanionTerminal(NativeLastStandInventoryExit exit, void* form, void* widget, unsigned event,
                               unsigned caller) {
    // This separate delegate never transfers a companion action to stock Ready/Back.
    const auto bound = companionObservation;
    const unsigned image = bound.image;
    if (!OnCompanionInventoryThread(image, bound.owner) || changingCompanionInventory ||
        dispatchingCompanionInventory || !bound.terminal || event != 0u ||
        caller != image + kWidgetCallbackReturnRva || reinterpret_cast<unsigned>(form) != bound.inventory.form ||
        reinterpret_cast<unsigned>(widget) != (exit == NativeLastStandInventoryExit::Ready ?
            bound.ready.widget : bound.back.widget)) return;

    if (!CompanionInventoryMatches(image, bound)) return;
    dispatchingCompanionInventory = true;
    bound.terminal(bound.context, exit, bound.owner);
    dispatchingCompanionInventory = false;
}

void __fastcall OnCompanionReady(void* form, void*, void* widget, unsigned event) {
    DispatchCompanionTerminal(NativeLastStandInventoryExit::Ready, form, widget, event,
                              reinterpret_cast<unsigned>(__builtin_return_address(0)));
}

void __fastcall OnCompanionBack(void* form, void*, void* widget, unsigned event) {
    DispatchCompanionTerminal(NativeLastStandInventoryExit::Back, form, widget, event,
                              reinterpret_cast<unsigned>(__builtin_return_address(0)));
}

void DispatchTerminal(NativeLastStandInventoryExit exit, void* form, void* widget, unsigned event, unsigned caller) {
    const bool ready = exit == NativeLastStandInventoryExit::Ready;
    const unsigned image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    // These thunks are installed only with the pinned native delegate as their predecessor.
    using NativeTerminal = void (__thiscall *)(void*, void*, unsigned);
    const auto original = reinterpret_cast<NativeTerminal>(image + (ready ? kReadyCallbackRva : kBackCallbackRva));
    if (!OnGameUiThread(image, observation.thread) || observation.image != image || event != 0u ||
        caller != image + kWidgetCallbackReturnRva || observation.inventory.form != reinterpret_cast<unsigned>(form) ||
        reinterpret_cast<unsigned>(widget) != (ready ? observation.ready.widget : observation.back.widget)) {
        original(form, widget, event);
        return;
    }

    const InventoryObservation bound = observation;
    InventoryForm inventory = {};
    NativeLastStandInventoryView candidate = {};
    TerminalWidget readySlot = {}, backSlot = {};
    const bool owned = bound.closed && ReadInventoryForm(image, &inventory) &&
        inventory.helper == bound.inventory.helper && ReadInventoryView(image, inventory, &candidate) &&
        SameCandidate(candidate, bound.view) &&
        ReadTerminalWidget(image, inventory.form, kReadyWidgetOffset, &readySlot) &&
        readySlot.widget == bound.ready.widget && readySlot.callback == reinterpret_cast<unsigned>(&OnReady) &&
        ReadTerminalWidget(image, inventory.form, kBackWidgetOffset, &backSlot) &&
        backSlot.widget == bound.back.widget && backSlot.callback == reinterpret_cast<unsigned>(&OnBack);
    if (owned && bound.closing && !bound.closing(bound.context, exit, candidate)) return;
    const bool restored = RetireNativeLastStandInventoryReady(image, bound.thread);
    original(form, widget, event);
    if (!owned || !restored) return;

    // The stock action hides this form synchronously. Re-resolve it after the
    // original returns and establish closure on the same registered movie.
    NativeLastStandLobbyMovie lobby = {};
    if (!ReadInventoryForm(image, &inventory) || inventory.form != candidate.form ||
        inventory.movie != candidate.movie || inventory.helper != bound.inventory.helper || inventory.visible ||
        !ReadCurrentNativeLastStandLobbyMovie(image, &lobby) || lobby.form != candidate.lobby) return;
    if (ready) {
        NativeLastStandInventoryView after = candidate;
        if (!ReadInventorySelection(image, inventory.form, &after) || !SameCandidate(candidate, after)) return;
    }
    bound.closed(bound.context, exit, candidate);
}

void __fastcall OnReady(void* form, void*, void* widget, unsigned event) {
    DispatchTerminal(NativeLastStandInventoryExit::Ready, form, widget, event,
                     reinterpret_cast<unsigned>(__builtin_return_address(0)));
}

void __fastcall OnBack(void* form, void*, void* widget, unsigned event) {
    DispatchTerminal(NativeLastStandInventoryExit::Back, form, widget, event,
                     reinterpret_cast<unsigned>(__builtin_return_address(0)));
}

} // namespace

bool ReadCurrentNativeLastStandInventory(unsigned image, DWORD uiThread, NativeLastStandInventoryView* view) {
    if (!view) return false;
    *view = {};
    InventoryForm inventory = {};
    return OnGameUiThread(image, uiThread) && ReadInventoryForm(image, &inventory) &&
        ReadInventoryView(image, inventory, view);
}

bool ReadRegisteredNativeLastStandInventoryMovie(unsigned image, DWORD uiThread,
                                                  NativeLastStandInventoryMovie* view) {
    if (!view) return false;
    *view = {};
    InventoryForm inventory = {};
    if (!OnGameUiThread(image, uiThread) || !ReadInventoryForm(image, &inventory)) return false;
    *view = {inventory.form, inventory.movie};
    return true;
}

bool InvokeNativeLastStandInventoryMovie(unsigned image, DWORD uiThread,
                                         const NativeLastStandInventoryMovie& view, const char* receiver,
                                         NativeLastStandMovieValue* result,
                                         const NativeLastStandMovieValue* args, unsigned count) {
    NativeLastStandInventoryMovie current;
    InventoryMovieCalls calls;
    if (!ReadRegisteredNativeLastStandInventoryMovie(image, uiThread, &current) || !(current == view) ||
        !ResolveInventoryMovieCalls(image, view.movie, &calls)) return false;
    using Retain = void (__thiscall *)(void*);
    using Invoke = unsigned char (__thiscall *)(void*, const char*, NativeLastStandMovieValue*,
                                                 const NativeLastStandMovieValue*, unsigned);
    using Release = void (__fastcall *)(void*, unsigned);
    auto* movie = reinterpret_cast<void*>(view.movie);
    reinterpret_cast<Retain>(calls.retain)(movie);
    const auto accepted = reinterpret_cast<Invoke>(calls.invoke)(movie, receiver, result, args, count);
    reinterpret_cast<Release>(calls.release)(movie, 0u);
    return accepted == 1u && ReadRegisteredNativeLastStandInventoryMovie(image, uiThread, &current) && current == view;
}

bool ObserveNativeLastStandInventoryOpen(unsigned image, DWORD uiThread,
                                         NativeLastStandInventoryOpened opened) {
    if (!opened || !OnGameUiThread(image, uiThread) ||
        !NativeCodeMatches(image, image + kInventoryVisibilityMethodRva, kInventoryVisibilityEntry)) return false;
    const unsigned address = image + kInventoryVisibilitySlotRva;
    const unsigned bridge = reinterpret_cast<unsigned>(&NotifyInventoryVisibility);
    unsigned entry = 0u;
    if (!ReadU32(address, &entry)) return false;
    if (entry == bridge) return openObservation.thread == uiThread && openObservation.opened == opened;
    if (openObservation.thread || entry != image + kInventoryVisibilityMethodRva) return false;

    HMODULE runtime = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&NotifyInventoryVisibility), &runtime)) return false;
    auto* slot = reinterpret_cast<void* volatile*>(address);
    auto* location = const_cast<void**>(slot);
    DWORD protection = 0u, ignored = 0u;
    if (!VirtualProtect(location, sizeof(void*), PAGE_READWRITE, &protection)) return false;
    openObservation = {uiThread, opened};
    void* original = reinterpret_cast<void*>(entry);
    void* bridgePtr = reinterpret_cast<void*>(bridge);
    const bool exchanged = InterlockedCompareExchangePointer(slot, bridgePtr, original) == original;
    if (VirtualProtect(location, sizeof(void*), protection, &ignored)) {
        if (!exchanged) openObservation = {};
        return exchanged;
    }
    if (exchanged) InterlockedCompareExchangePointer(slot, original, bridgePtr);
    VirtualProtect(location, sizeof(void*), protection, &ignored);
    openObservation = {};
    return false;
}

bool ObserveNativeLastStandInventoryReady(unsigned image, DWORD uiThread, const NativeLastStandInventoryView& view,
                                          void* context, NativeLastStandInventoryClosed closed,
                                          NativeLastStandInventoryClosing closing) {
    if (!OnGameUiThread(image, uiThread) || companionObservation.image || !closed || !TerminalAbiMatches(image))
        return false;
    InventoryForm inventory = {};
    NativeLastStandInventoryView current = {};
    TerminalWidget ready = {}, back = {};
    if (!ReadInventoryForm(image, &inventory) || !ReadInventoryView(image, inventory, &current) ||
        !SameCandidate(view, current) || !ReadTerminalWidget(image, inventory.form, kReadyWidgetOffset, &ready) ||
        !ReadTerminalWidget(image, inventory.form, kBackWidgetOffset, &back) || ready.widget == back.widget) return false;

    const unsigned readyThunk = reinterpret_cast<unsigned>(&OnReady);
    const unsigned backThunk = reinterpret_cast<unsigned>(&OnBack);
    if (observation.image) {
        if (observation.thread == uiThread && SameCandidate(observation.view, current) &&
            observation.inventory.helper == inventory.helper && observation.ready.widget == ready.widget &&
            observation.back.widget == back.widget && observation.context == context && observation.closed == closed &&
            observation.closing == closing &&
            ready.callback == readyThunk && back.callback == backThunk) return true;
        if (!RetireNativeLastStandInventoryReady(image, uiThread) ||
            !ReadTerminalWidget(image, inventory.form, kReadyWidgetOffset, &ready) ||
            !ReadTerminalWidget(image, inventory.form, kBackWidgetOffset, &back)) return false;
    }
    if (ready.callback != image + kReadyCallbackRva || back.callback != image + kBackCallbackRva) return false;

    observation = {image, uiThread, inventory, current, ready, back, context, closed, closing};
    if (ReplaceTerminalSlot(ready.widget, ready.callback, readyThunk) &&
        ReplaceTerminalSlot(back.widget, back.callback, backThunk)) return true;
    RetireNativeLastStandInventoryReady(image, uiThread);
    return false;
}

bool RetireNativeLastStandInventoryReady(unsigned image, DWORD uiThread) {
    if (!OnGameUiThread(image, uiThread)) return false;
    if (!observation.image) return true;
    if (observation.image != image || observation.thread != uiThread) return false;
    observation.closed = nullptr;
    unsigned current = 0u;
    if (!LookupInventoryForm(image, &current)) return false;
    if (current == observation.inventory.form) {
        const bool ready = RestoreTerminalSlot(image, current, kReadyWidgetOffset, observation.ready,
                                               reinterpret_cast<unsigned>(&OnReady));
        const bool back = RestoreTerminalSlot(image, current, kBackWidgetOffset, observation.back,
                                              reinterpret_cast<unsigned>(&OnBack));
        if (!ready || !back) return false;
    }
    observation = {};
    return true;
}

bool BindNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner,
                                           unsigned nativeItem, unsigned heroPbg, void* context,
                                           NativeLastStandCompanionInventoryTerminal terminal) {
    if (!OnCompanionInventoryThread(image, owner) || changingCompanionInventory || dispatchingCompanionInventory ||
        observation.image || !context || !terminal || !CompanionLobbyMatches(image, owner)) return false;
    const CompanionInventoryChange change;
    InventoryForm inventory = {};
    unsigned carrier = 0u;
    if (!ReadInventoryForm(image, &inventory) || inventory.form != owner.inventory.form ||
        inventory.movie != owner.inventory.movie || !ReadCompanionCarrier(image, nativeItem, heroPbg, &carrier))
        return false;
    if (inventory.visible) {
        unsigned selected = 0u;
        if (!ReadU32(inventory.form + kInventorySelectionOffset, &selected) || selected != nativeItem) return false;
    }
    if (companionObservation.image) {
        const auto& bound = companionObservation;
        return image == bound.image && SameCompanionOwner(owner, bound.owner) &&
            inventory.helper == bound.inventory.helper && nativeItem == bound.nativeItem &&
            heroPbg == bound.heroPbg && carrier == bound.carrier && context == bound.context &&
            terminal == bound.terminal && CompanionTerminalsInstalled(image, bound);
    }
    TerminalWidget ready = {}, back = {};
    if (inventory.visible || !TerminalAbiMatches(image) || !CanHideCompanionInventory(image, inventory) ||
        !ReadTerminalWidget(image, inventory.form, kReadyWidgetOffset, &ready) ||
        !ReadTerminalWidget(image, inventory.form, kBackWidgetOffset, &back) || ready.widget == back.widget ||
        ready.callback != image + kReadyCallbackRva || back.callback != image + kBackCallbackRva) return false;

    companionObservation = {image, owner, inventory, nativeItem, heroPbg, carrier, ready, back, context, terminal};
    if (ReplaceTerminalSlot(ready.widget, ready.callback, reinterpret_cast<unsigned>(&OnCompanionReady)) &&
        ReplaceTerminalSlot(back.widget, back.callback, reinterpret_cast<unsigned>(&OnCompanionBack))) return true;
    companionObservation.terminal = nullptr;
    if (RestoreCompanionTerminals(image, companionObservation)) companionObservation = {};
    return false;
}

bool ShowNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner) {
    if (!OnCompanionInventoryThread(image, owner) || changingCompanionInventory ||
        dispatchingCompanionInventory || companionObservation.image != image ||
        !SameCompanionOwner(owner, companionObservation.owner)) return false;
    const CompanionInventoryChange change;
    const auto& bound = companionObservation;
    InventoryForm inventory = {};
    NativeLastStandHostLoadout before;
    unsigned selected = 0u;
    if (!CompanionLobbyMatches(image, owner) || !ReadOwnedCompanionInventory(image, bound, &inventory) ||
        inventory.visible || !CompanionTerminalsInstalled(image, bound) || !CanHideCompanionInventory(image, inventory) ||
        !ReadU32(inventory.form + kInventorySelectionOffset, &selected) || selected != bound.nativeItem ||
        !ReadNativeLastStandHostLoadout(image, &before) || before.heroPbg != bound.heroPbg ||
        reinterpret_cast<unsigned>(before.selectedRow) != bound.carrier) return false;

    SetCompanionInventoryVisible(image, inventory.form, true);
    NativeLastStandInventoryView after;
    return ReadCurrentNativeLastStandInventory(image, owner.uiThread, &after) &&
        after.form == owner.inventory.form && after.movie == owner.inventory.movie &&
        after.nativeItem == bound.nativeItem && after.loadout == before && CompanionTerminalsInstalled(image, bound);
}

bool IsCurrentNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner) {
    return OnCompanionInventoryThread(image, owner) && !changingCompanionInventory &&
        companionObservation.image == image && SameCompanionOwner(owner, companionObservation.owner) &&
        CompanionInventoryMatches(image, companionObservation);
}

bool CloseNativeLastStandCompanionInventory(unsigned image, const NativeLastStandCompanionInventoryOwner& owner) {
    if (!OnCompanionInventoryThread(image, owner) || changingCompanionInventory) return false;
    if (!companionObservation.image) return true;
    if (companionObservation.image != image || !SameCompanionOwner(owner, companionObservation.owner)) return false;
    const CompanionInventoryChange change;
    unsigned form = 0u;
    if (!LookupInventoryForm(image, &form)) return false;
    if (form != owner.inventory.form) {
        companionObservation = {};
        return true;
    }

    InventoryForm inventory = {};
    unsigned holder = 0u, renderer = 0u;
    if (!ReadOwnedCompanionInventory(image, companionObservation, &inventory) ||
        !ReadCompanionInventoryScene(inventory, &holder, &renderer)) return false;
    if (inventory.visible) {
        if (!CompanionLobbyMatches(image, owner) || !CompanionTerminalsInstalled(image, companionObservation) ||
            !CanHideCompanionInventory(image, inventory)) return false;
        companionObservation.terminal = nullptr;
        // The OFF edge calls the virtual inventory close and releases its scene.
        // This is the same ESI=form, AL=visibility path used by the native form.
        SetCompanionInventoryVisible(image, inventory.form, false);
        unsigned currentHolder = 0u;
        if (!ReadOwnedCompanionInventory(image, companionObservation, &inventory) || inventory.visible ||
            !ReadCompanionInventoryScene(inventory, &currentHolder, &renderer) || currentHolder != holder) return false;
    }
    if (renderer || !RestoreCompanionTerminals(image, companionObservation)) return false;
    companionObservation = {};
    return true;
}

} // namespace lss::dow2
