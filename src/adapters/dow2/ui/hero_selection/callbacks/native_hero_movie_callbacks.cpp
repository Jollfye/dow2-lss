#include "native_hero_movie_callbacks.h"
#include "../../lobby/controls/native_last_stand_lobby.h"
#include "../roster/native_hero_roster.h"

#include "../../../runtime/game_image/native_memory_guard.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

namespace lss::dow2 {
namespace {

constexpr unsigned kBuildDelegateRva = 0x000615E6u;
constexpr unsigned kRegisterCallbackRva = 0x0005DAF6u;
constexpr unsigned kInvokeMovieRva = 0x0005DB6Cu;
constexpr unsigned kHeroPanelVtableRva = 0x00C965D8u;
constexpr unsigned kPartyPanelVtableRva = 0x00C96B6Cu;
constexpr unsigned kMainMenuVtableRva = 0x00C94C10u;
constexpr unsigned kInitDataCallbackRva = 0x00079082u;
constexpr unsigned kInitDataContextOffset = 0x5Cu;
constexpr unsigned kInitDataTargetOffset = 0x60u;
constexpr unsigned kGetFrontEndRootRva = 0x0005A3FEu;
constexpr unsigned kFrontEndRegistryRva = 0x00F35088u;
constexpr unsigned kFrontEndRootKeyRva = 0x00EBB7CCu;
constexpr unsigned kFormKeyOffset = 0x08u;
constexpr unsigned kRootChildrenOffset = 0x34u;
constexpr unsigned kLobbyChildrenOffset = 0x30u;
constexpr unsigned kMovieOffset = 0x28u;
constexpr unsigned kMovieVisibleOffset = 0x1Cu;
constexpr unsigned kPanelRosterIndexOffset = 0x4Cu;
constexpr unsigned kPanelMemberOffset = 0x50u;
constexpr unsigned kPanelSelectionOffset = 0x54u;
constexpr unsigned kPanelCompletionOffset = 0x6Cu;
constexpr unsigned kPanelClipOffset = 0x74u;
constexpr unsigned kPanelRendererOffset = 0x78u;
constexpr unsigned kPanelVisibleOffset = 0x7Eu;
constexpr unsigned kMaximumFormChildren = 256u;

constexpr unsigned kShowHeroPanelRva = 0x00078847u;
constexpr unsigned kSelectHeroRva = 0x0008AF93u;
constexpr unsigned kHideHeroPanelRva = 0x0008A5E9u;
constexpr unsigned kHeroSceneRootRva = 0x00F35A78u;
constexpr unsigned kCompleteHeroSceneRva = 0x0005BADEu;
constexpr unsigned kHeroSceneCallbackRva = 0x00089FCCu;
constexpr unsigned kReleaseHeroClipRva = 0x0005E0B2u;

struct HeroPanelState {
    NativeHeroMovieView view;
    unsigned char visible;
};

enum class CompanionHeroPanelPhase { Binding, Reserved, Opening, Shown, Hiding, Closed };

struct CompanionHeroPanel {
    NativeCompanionHeroOwner owner;
    NativeHeroMovieView admitted;
    unsigned image;
    CompanionHeroPanelPhase phase;
    unsigned releasedClip;
};

CompanionHeroPanel companionHeroPanel = {};
bool changingCompanionHeroPanel = false;

struct CompanionHeroPanelCall {
    CompanionHeroPanelCall() { changingCompanionHeroPanel = true; }
    ~CompanionHeroPanelCall() { changingCompanionHeroPanel = false; }
    CompanionHeroPanelCall(const CompanionHeroPanelCall&) = delete;
    CompanionHeroPanelCall& operator=(const CompanionHeroPanelCall&) = delete;
};

unsigned ImageAddress(unsigned imageBase, unsigned offset) {
    return imageBase && imageBase <= UINT_MAX - offset ? imageBase + offset : 0u;
}

template <size_t Size>
bool NativeCodeMatches(unsigned image, unsigned address, const unsigned char (&bytes)[Size]) {
    return address && address <= UINT_MAX - Size &&
        native_memory::PageExecutableInImage(address, image) && native_memory::PageCovers(address, Size) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, Size) == 0;
}

unsigned FrontEndRoot(unsigned imageBase) {
    const unsigned lookup = ImageAddress(imageBase, kGetFrontEndRootRva);
    const unsigned registrySlot = ImageAddress(imageBase, kFrontEndRegistryRva);
    const unsigned keySlot = ImageAddress(imageBase, kFrontEndRootKeyRva);
    unsigned registry = 0u, key = 0u;
    if (!registrySlot || !keySlot ||
        !native_memory::ReadU32(registrySlot, &registry) ||
        !native_memory::ReadU32(keySlot, &key) || key > 0x10000u ||
        !registry || registry > UINT_MAX - 0x46u ||
        !native_memory::PageCovers(registry, 0x46u)) return 0u;

    // Match the stock wrapper with its relocated registry and root-key slots.
    // The wrapper supplies the game's own registry lock during the lookup.
    unsigned char expected[] = {
        0x8B, 0x0D, 0, 0, 0, 0, 0x57, 0x8B, 0x3D, 0, 0, 0, 0,
        0xE8, 0x10, 0x5D, 0x22, 0, 0x5F, 0xC3
    };
    memcpy(expected + 2, &registrySlot, sizeof(registrySlot));
    memcpy(expected + 9, &keySlot, sizeof(keySlot));
    if (!NativeCodeMatches(imageBase, lookup, expected)) return 0u;

    using LookupRoot = unsigned (__cdecl *)();
    const unsigned root = reinterpret_cast<LookupRoot>(lookup)();
    unsigned actualKey = 0u;
    return root && root <= UINT_MAX - kFormKeyOffset - sizeof(actualKey) &&
        native_memory::ReadU32(root + kFormKeyOffset, &actualKey) && actualKey == key ? root : 0u;
}

unsigned FindUniqueFormChild(unsigned parent, unsigned vectorOffset, unsigned expectedVtable) {
    if (!parent || !expectedVtable || parent > UINT_MAX - vectorOffset - 2u * sizeof(unsigned))
        return 0u;
    unsigned begin = 0u, end = 0u;
    if (!native_memory::ReadU32(parent + vectorOffset, &begin) ||
        !native_memory::ReadU32(parent + vectorOffset + sizeof(unsigned), &end) ||
        !begin || begin >= end || ((begin | end) & 3u) ||
        (end - begin) / sizeof(unsigned) > kMaximumFormChildren ||
        !native_memory::PageCovers(begin, end - begin)) return 0u;

    unsigned match = 0u;
    for (unsigned cursor = begin; cursor < end; cursor += sizeof(unsigned)) {
        const unsigned child = *reinterpret_cast<const unsigned*>(cursor);
        unsigned vtable = 0u;
        if (!child || child > UINT_MAX - sizeof(vtable) || !native_memory::ReadU32(child, &vtable))
            return 0u;
        if (vtable == expectedVtable) {
            if (match) return 0u;
            match = child;
        }
    }
    return match;
}

unsigned FindLastStandLobby(unsigned imageBase) {
    return FindUniqueFormChild(FrontEndRoot(imageBase), kRootChildrenOffset,
                               ImageAddress(imageBase, kLastStandLobbyVtableRva));
}

unsigned NativeMovieForForm(unsigned form) {
    unsigned movie = 0u;
    return form && form <= UINT_MAX - kMovieOffset - sizeof(movie) &&
        native_memory::ReadU32(form + kMovieOffset, &movie) ? movie : 0u;
}

bool ReadHeroPanel(unsigned image, void* lobby, HeroPanelState* state) {
    const unsigned parent = reinterpret_cast<unsigned>(lobby);
    const unsigned panel = FindUniqueFormChild(parent, kLobbyChildrenOffset, ImageAddress(image, kHeroPanelVtableRva));
    if (!IsInitializedNativeHeroMoviePanel(image, reinterpret_cast<void*>(panel)) ||
        panel > UINT_MAX - kPanelVisibleOffset - 1u ||
        !native_memory::PageCovers(panel, kPanelVisibleOffset + 1u) ||
        *reinterpret_cast<const unsigned*>(panel + kInitDataContextOffset) != parent) return false;

    const unsigned movie = *reinterpret_cast<const unsigned*>(panel + kMovieOffset);
    if (!movie) return false;
    state->view = {lobby, reinterpret_cast<void*>(panel), movie,
                   *reinterpret_cast<const unsigned*>(panel + kPanelMemberOffset),
                   *reinterpret_cast<const unsigned*>(panel + kPanelSelectionOffset)};
    state->visible = *reinterpret_cast<const unsigned char*>(panel + kPanelVisibleOffset);
    return state->visible <= 1u;
}

bool OnCompanionHeroThread(unsigned image, const NativeCompanionHeroOwner& owner) {
    return image && image == reinterpret_cast<unsigned>(GetModuleHandleW(nullptr)) &&
        owner.uiThread && owner.uiThread == GetCurrentThreadId() && owner.generation && owner.token;
}

bool ReadOwnedCompanionHeroPanel(unsigned image, const NativeCompanionHeroOwner& owner,
                                 HeroPanelState* state) {
    const auto& lease = companionHeroPanel;
    NativeLastStandLobbyMovie current = {};
    if (lease.image != image || lease.owner.lobby != owner.lobby ||
        lease.owner.uiThread != owner.uiThread || lease.owner.generation != owner.generation ||
        lease.owner.token != owner.token ||
        !ReadCurrentNativeLastStandLobbyMovie(image, &current) || current != owner.lobby ||
        !ReadHeroPanel(image, current.form, state) || state->view.panel != lease.admitted.panel ||
        state->view.movie != lease.admitted.movie ||
        ((lease.phase == CompanionHeroPanelPhase::Shown || lease.phase == CompanionHeroPanelPhase::Hiding) &&
         state->view.memberRow != lease.admitted.memberRow))
        return false;

    if (lease.phase == CompanionHeroPanelPhase::Binding || lease.phase == CompanionHeroPanelPhase::Reserved ||
        lease.phase == CompanionHeroPanelPhase::Closed)
        return true;
    const unsigned panel = reinterpret_cast<unsigned>(state->view.panel);
    // Show can fail before it reaches the pair assignment. A still-hidden
    // child with no presentation to release remains safe to unbind.
    if (lease.phase == CompanionHeroPanelPhase::Opening && !state->visible &&
        !*reinterpret_cast<const unsigned*>(panel + kPanelClipOffset) &&
        !*reinterpret_cast<const unsigned*>(panel + kPanelRendererOffset)) return true;
    return *reinterpret_cast<const unsigned*>(panel + kPanelCompletionOffset) == 0u &&
        *reinterpret_cast<const unsigned*>(panel + kPanelCompletionOffset + sizeof(unsigned)) == 0u;
}

bool CanSelectNativeHero(unsigned image, unsigned select) {
    unsigned char entry[] = {
        0x55u, 0x8Bu, 0xECu, 0x83u, 0xE4u, 0xF8u, 0x6Au, 0xFFu,
        0x64u, 0xA1u, 0u, 0u, 0u, 0u, 0x68u, 0u, 0u, 0u, 0u
    };
    const unsigned unwind = ImageAddress(image, 0x00B15963u);
    memcpy(entry + 15u, &unwind, sizeof(unwind));
    return NativeCodeMatches(image, select, entry);
}

bool CanHideNativeHero(unsigned image, unsigned hide) {
    unsigned char entry[] = {
        0x33u, 0xC0u, 0x50u, 0x50u, 0x50u, 0x68u, 0u, 0u, 0u, 0u,
        0x88u, 0x41u, 0x7Eu, 0xE8u, 0x71u, 0x35u, 0xFDu, 0xFFu, 0xC3u
    };
    const unsigned hideReceiver = ImageAddress(image, 0x00C96394u);
    memcpy(entry + 6u, &hideReceiver, sizeof(hideReceiver));
    return NativeCodeMatches(image, hide, entry);
}

void SelectNativeHero(unsigned select, void* panel, unsigned item) {
    using SelectHero = void (__thiscall *)(void*, unsigned);
    reinterpret_cast<SelectHero>(select)(panel, item);
}

struct HeroScene {
    unsigned frontend;
    unsigned scene;
    unsigned state;
    unsigned context;
    unsigned callback;
};

bool ReadHeroScene(unsigned image, HeroScene* scene) {
    unsigned root = 0u;
    return native_memory::ReadU32(ImageAddress(image, kHeroSceneRootRva), &root) &&
        root && root <= UINT_MAX - 0x10Cu && native_memory::ReadU32(root + 0x108u, &scene->frontend) &&
        scene->frontend && scene->frontend <= UINT_MAX - 0x20u &&
        native_memory::ReadU32(scene->frontend + 0x1Cu, &scene->scene) &&
        scene->scene && scene->scene <= UINT_MAX - 0x48u &&
        native_memory::ReadU32(scene->scene + 0x3Cu, &scene->state) &&
        native_memory::ReadU32(scene->scene + 0x40u, &scene->context) &&
        native_memory::ReadU32(scene->scene + 0x44u, &scene->callback);
}

bool ReadCompanionHeroResources(const HeroPanelState& hero, unsigned* clip, unsigned* renderer) {
    const unsigned panel = reinterpret_cast<unsigned>(hero.view.panel);
    return native_memory::ReadU32(panel + kPanelClipOffset, clip) &&
        native_memory::ReadU32(panel + kPanelRendererOffset, renderer);
}

bool HeroPanelIsIdle(const HeroPanelState& hero) {
    unsigned clip = 0u, renderer = 0u;
    return !hero.visible && ReadCompanionHeroResources(hero, &clip, &renderer) && !clip && !renderer;
}

bool CanReleaseHeroClip(unsigned image, unsigned clip, unsigned movie) {
    unsigned owner = 0u, vtable = 0u, entry = 0u;
    return clip <= UINT_MAX - 0x25Cu && native_memory::PageCovers(clip, 0x25Cu) &&
        native_memory::PageCovers(movie, 0x30u) && native_memory::ReadU32(clip + 0x20Cu, &owner) &&
        (!owner || owner == movie) && native_memory::ReadU32(clip, &vtable) && vtable &&
        native_memory::ReadU32(vtable, &entry) && native_memory::PageExecutableInImage(entry, image);
}

bool ClearReleasedHeroClip(unsigned image, const NativeCompanionHeroOwner& owner, unsigned clipSlot) {
    HeroPanelState current = {};
    unsigned remaining = 0u;
    if (!ReadOwnedCompanionHeroPanel(image, owner, &current) ||
        !native_memory::ReadU32(clipSlot, &remaining)) return false;
    if (!remaining) return true;
    if (remaining != companionHeroPanel.releasedClip ||
        !native_memory::PageWritable(clipSlot, sizeof(remaining))) return false;
    *reinterpret_cast<unsigned*>(clipSlot) = 0u;
    return true;
}

bool CompleteCompanionHeroPresentation(unsigned image, const NativeCompanionHeroOwner& owner,
                                       const HeroPanelState& hero) {
    constexpr unsigned char completeEntry[] = {
        0x8Bu, 0x46u, 0x1Cu, 0x39u, 0x48u, 0x3Cu, 0x74u, 0x05u, 0x83u, 0xF9u, 0x06u, 0x75u,
        0x26u, 0x57u, 0x33u, 0xFFu, 0x39u, 0x78u, 0x40u, 0x75u, 0x05u, 0x39u, 0x78u, 0x44u,
        0x74u, 0x07u, 0x8Bu, 0x48u, 0x40u, 0x57u, 0xFFu, 0x50u, 0x44u, 0x8Bu, 0x46u, 0x1Cu,
        0x89u, 0x78u, 0x3Cu, 0x8Bu, 0x46u, 0x1Cu, 0x83u, 0xC0u, 0x40u, 0x89u, 0x38u, 0x89u,
        0x78u, 0x04u, 0x5Fu, 0xC3u
    };
    constexpr unsigned char releaseEntry[] = {
        0x55u, 0x8Bu, 0xECu, 0x51u, 0x8Bu, 0x00u, 0x56u, 0x8Bu, 0x71u, 0x28u, 0x39u, 0xB0u,
        0x0Cu, 0x02u, 0x00u, 0x00u, 0x89u, 0x45u, 0xFCu, 0x75u, 0x05u, 0xE8u, 0x24u, 0x75u,
        0x22u, 0x00u, 0x8Du, 0x45u, 0xFCu, 0x50u, 0x8Bu, 0xC6u, 0xE8u, 0xE9u, 0x46u, 0x22u,
        0x00u, 0x5Eu, 0xC9u, 0xC3u
    };
    unsigned char callbackEntry[] = {
        0xB8u, 0u, 0u, 0u, 0u, 0xE8u, 0xFEu, 0x0Eu, 0x92u, 0u, 0x83u, 0xECu, 0x10u,
        0x56u, 0x57u, 0x8Bu, 0xF9u, 0x8Du, 0x47u, 0x1Cu
    };
    const unsigned unwind = ImageAddress(image, 0x00B00982u);
    memcpy(callbackEntry + 1u, &unwind, sizeof(unwind));
    const unsigned complete = ImageAddress(image, kCompleteHeroSceneRva);
    const unsigned release = ImageAddress(image, kReleaseHeroClipRva);
    const unsigned callback = ImageAddress(image, kHeroSceneCallbackRva);
    const unsigned panel = reinterpret_cast<unsigned>(hero.view.panel);
    const unsigned clipSlot = panel + kPanelClipOffset;
    // A failed post-call readback can retry the slot clear without releasing
    // the same clip a second time.
    if (companionHeroPanel.releasedClip) return ClearReleasedHeroClip(image, owner, clipSlot);

    unsigned clip = 0u, renderer = 0u;
    HeroScene scene = {};
    if (!ReadCompanionHeroResources(hero, &clip, &renderer) || !ReadHeroScene(image, &scene) ||
        (clip && (!CanReleaseHeroClip(image, clip, hero.view.movie) ||
                  !native_memory::PageWritable(clipSlot, sizeof(clip)) ||
                  !NativeCodeMatches(image, release, releaseEntry)))) return false;

    if (scene.state == 3u) {
        if (scene.context != panel || scene.callback != callback || !clip || !renderer ||
            renderer > UINT_MAX - 0x274u || !native_memory::PageCovers(renderer, 0x274u) ||
            !NativeCodeMatches(image, callback, callbackEntry) ||
            !NativeCodeMatches(image, complete, completeEntry)) return false;
        // Complete only this panel's renderer scene. The callback releases the
        // renderer, and the native completion clears the scene's delegate.
        __asm__ __volatile__(
            "movl %[frontend], %%esi\n\t"
            "movl $3, %%ecx\n\t"
            "call *%[complete]\n\t"
            :
            : [frontend] "m" (scene.frontend), [complete] "m" (complete)
            : "eax", "ecx", "edx", "esi", "memory", "cc");
        HeroScene after = {};
        HeroPanelState current = {};
        unsigned currentClip = 0u, currentRenderer = 0u;
        if (!ReadOwnedCompanionHeroPanel(image, owner, &current) ||
            !ReadHeroScene(image, &after) || after.scene != scene.scene || after.frontend != scene.frontend ||
            after.state || after.context || after.callback ||
            !ReadCompanionHeroResources(current, &currentClip, &currentRenderer) ||
            currentRenderer || currentClip != clip) return false;
    } else if (renderer) {
        return false;
    }

    if (!clip) return true;
    // The release helper uses a local copy. Clear the panel's slot only if
    // the same clip is still present, matching the native caller's cleanup.
    companionHeroPanel.releasedClip = clip;
    __asm__ __volatile__(
        "movl %[slot], %%eax\n\t"
        "movl %[panel], %%ecx\n\t"
        "call *%[release]\n\t"
        :
        : [slot] "m" (clipSlot), [panel] "m" (panel), [release] "m" (release)
        : "eax", "ecx", "edx", "memory", "cc");
    return ClearReleasedHeroClip(image, owner, clipSlot);
}

void* BuildDelegate(unsigned factory, NativeLastStandMovieCallback handler, void* receiver,
                    void* storage) {
    // The game's factory receives its handler in ECX and its output in EAX.
    __asm__ __volatile__ (
        "movl %[fn], %%edx\n\t"
        "movl %[handler], %%ecx\n\t"
        "movl %[out], %%eax\n\t"
        "pushl %[receiver]\n\t"
        "call *%%edx\n\t"
        "addl $4, %%esp\n\t"
        : [out] "+a"(storage)
        : [fn] "m"(factory), [handler] "m"(handler), [receiver] "m"(receiver)
        : "ecx", "edx", "memory", "cc");
    return storage;
}

bool RegisterMovieDelegate(unsigned imageBase, void* receiver, const char* name, NativeLastStandMovieCallback callback) {
    if (!name || !callback) return false;
    const unsigned factory = ImageAddress(imageBase, kBuildDelegateRva);
    const unsigned endpoint = ImageAddress(imageBase, kRegisterCallbackRva);
    if (!native_memory::PageExecutableInImage(factory, imageBase) ||
        !native_memory::PageExecutableInImage(endpoint, imageBase)) return false;
    unsigned storage[2] = {};
    if (BuildDelegate(factory, callback, receiver, storage) != storage) return false;
    using Register = void (__thiscall *)(void*, const char*, const void*);
    reinterpret_cast<Register>(endpoint)(receiver, name, storage);
    return true;
}

} // namespace

bool CopyNativeMoviePayload(const char* native, char* copy, unsigned capacity) {
    const unsigned address = static_cast<unsigned>(reinterpret_cast<uintptr_t>(native));
    return native_memory::CopyCString(address, copy, capacity, false);
}

bool ReadCurrentNativeLastStandLobbyMovie(unsigned imageBase, NativeLastStandLobbyMovie* view) {
    if (!view) return false;
    *view = {};
    const unsigned form = FindLastStandLobby(imageBase);
    const unsigned movie = NativeMovieForForm(form);
    if (!movie) return false;
    *view = {reinterpret_cast<void*>(form), movie};
    return true;
}

bool IsNativeMainMenuVisible(unsigned imageBase) {
    const unsigned menu = FindUniqueFormChild(FrontEndRoot(imageBase), kRootChildrenOffset,
                                              ImageAddress(imageBase, kMainMenuVtableRva));
    const unsigned movie = NativeMovieForForm(menu);
    unsigned char visible = 0u;
    return movie && movie <= UINT_MAX - kMovieVisibleOffset &&
        native_memory::ReadU8(movie + kMovieVisibleOffset, &visible) && visible == 1u;
}

bool RegisterNativeLastStandLobbyCallback(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                         const char* name, NativeLastStandMovieCallback callback) {
    NativeLastStandLobbyMovie current = {};
    return ReadCurrentNativeLastStandLobbyMovie(imageBase, &current) &&
        current == view &&
        RegisterMovieDelegate(imageBase, current.form, name, callback);
}

unsigned ReadCurrentNativeLastStandPartyForm(unsigned imageBase) {
    const unsigned form = FindUniqueFormChild(FindLastStandLobby(imageBase), kLobbyChildrenOffset,
                                              ImageAddress(imageBase, kPartyPanelVtableRva));
    unsigned holder = 0u, movie = 0u;
    return form && form <= UINT_MAX - kMovieOffset && native_memory::ReadU32(form + kMovieOffset, &holder) &&
        holder && holder <= UINT_MAX - sizeof(unsigned) &&
        native_memory::ReadU32(holder + sizeof(unsigned), &movie) && movie ? form : 0u;
}

bool RegisterNativeLastStandPartyCallback(unsigned imageBase, unsigned form, const char* name,
                                         NativeLastStandMovieCallback callback) {
    return form && ReadCurrentNativeLastStandPartyForm(imageBase) == form &&
        RegisterMovieDelegate(imageBase, reinterpret_cast<void*>(form), name, callback);
}

bool IsNativeHeroMoviePanel(unsigned imageBase, const void* panel) {
    const unsigned address = static_cast<unsigned>(reinterpret_cast<uintptr_t>(panel));
    const unsigned expectedVtable = ImageAddress(imageBase, kHeroPanelVtableRva);
    unsigned vtable = 0;
    return panel && address <= UINT_MAX - sizeof(vtable) && expectedVtable &&
        native_memory::ReadU32(address, &vtable) && vtable == expectedVtable;
}

bool IsInitializedNativeHeroMoviePanel(unsigned imageBase, const void* panel) {
    if (!IsNativeHeroMoviePanel(imageBase, panel)) return false;
    const unsigned address = static_cast<unsigned>(reinterpret_cast<uintptr_t>(panel));
    if (address > UINT_MAX - kInitDataTargetOffset - sizeof(unsigned)) return false;

    unsigned context = 0u, callback = 0u;
    return native_memory::ReadU32(address + kInitDataContextOffset, &context) && context &&
        context <= UINT_MAX - sizeof(unsigned) && native_memory::PageCovers(context, sizeof(unsigned)) &&
        native_memory::ReadU32(address + kInitDataTargetOffset, &callback) &&
        callback == ImageAddress(imageBase, kInitDataCallbackRva) &&
        native_memory::PageExecutableInImage(callback, imageBase);
}

bool ReadCurrentNativeHeroMovie(unsigned imageBase, NativeHeroMovieView* view) {
    if (!view) return false;
    *view = {};
    const unsigned lobby = FindLastStandLobby(imageBase);
    HeroPanelState hero = {};
    if (!ReadHeroPanel(imageBase, reinterpret_cast<void*>(lobby), &hero) || hero.visible != 1u ||
        hero.view.memberRow > INT_MAX || hero.view.nativeItem > INT_MAX) return false;
    *view = hero.view;
    return true;
}

bool ReadCurrentNativeHeroSelection(unsigned imageBase, NativeHeroMovieView* view) {
    if (!view) return false;
    *view = {};
    NativeHeroMovieView current;
    unsigned char nativeIndex = 0u;
    if (!ReadCurrentNativeHeroMovie(imageBase, &current) ||
        current.nativeItem >= kNativeHeroSelectorCapacity ||
        !native_memory::ReadU8(reinterpret_cast<unsigned>(current.panel) + kPanelRosterIndexOffset, &nativeIndex) ||
        nativeIndex != current.nativeItem) return false;
    *view = current;
    return true;
}

bool RegisterNativeHeroMovieCallback(unsigned imageBase, void* panel, const char* name,
                                     NativeHeroMovieCallback callback) {
    return IsNativeHeroMoviePanel(imageBase, panel) && RegisterMovieDelegate(imageBase, panel, name, callback);
}

bool InvokeRegisteredCompanionHeroMovie(unsigned image, const NativeCompanionHeroOwner& owner,
                                         const char* receiver, const NativeLastStandMovieValue* args, unsigned count) {
    if (!OnCompanionHeroThread(image, owner) || changingCompanionHeroPanel || !receiver ||
        (count && !args)) return false;
    const CompanionHeroPanelCall call;
    NativeLastStandLobbyMovie lobby = {};
    if (!ReadCurrentNativeLastStandLobbyMovie(image, &lobby) || lobby != owner.lobby) return false;
    // A replacement lobby invalidates the old borrowed addresses.
    if (companionHeroPanel.image && companionHeroPanel.owner.lobby != lobby) {
        if (companionHeroPanel.image != image || companionHeroPanel.owner.uiThread != owner.uiThread ||
            companionHeroPanel.owner.generation >= owner.generation) return false;
        companionHeroPanel = {};
    }
    HeroPanelState hero = {};
    if (companionHeroPanel.image) {
        if (companionHeroPanel.phase != CompanionHeroPanelPhase::Closed ||
            !ReadOwnedCompanionHeroPanel(image, owner, &hero)) return false;
    } else if (!ReadHeroPanel(image, lobby.form, &hero)) {
        return false;
    }
    if (!HeroPanelIsIdle(hero)) return false;

    unsigned char entryBytes[] = {0xB8u, 0u, 0u, 0u, 0u, 0xE8u, 0x5Eu, 0xD3u, 0x94u, 0u};
    const unsigned unwind = ImageAddress(image, 0x00AF7059u);
    memcpy(entryBytes + 1u, &unwind, sizeof(unwind));
    const unsigned entry = ImageAddress(image, kInvokeMovieRva);
    if (!NativeCodeMatches(image, entry, entryBytes)) return false;

    const bool binding = !companionHeroPanel.image;
    if (binding) companionHeroPanel = {owner, hero.view, image, CompanionHeroPanelPhase::Binding, 0u};
    using Invoke = unsigned char (__thiscall *)(void*, const char*, NativeLastStandMovieValue*,
                                                 const NativeLastStandMovieValue*, unsigned);
    NativeLastStandMovieValue result = {};
    const bool accepted = reinterpret_cast<Invoke>(entry)(hero.view.panel, receiver, &result, args, count) &&
        result.type == NativeLastStandMovieValue::Type::Boolean && result.value.bits;
    if (!accepted) {
        if (binding) companionHeroPanel = {};
        return false;
    }
    if (!ReadOwnedCompanionHeroPanel(image, owner, &hero) || !HeroPanelIsIdle(hero)) return false;
    if (binding) companionHeroPanel.phase = CompanionHeroPanelPhase::Reserved;
    else companionHeroPanel = {};
    return true;
}

bool OpenNativeCompanionHeroPanel(unsigned image, const NativeCompanionHeroOwner& owner,
                                  NativeHeroMovieView* view) {
    if (!view) return false;
    *view = {};
    if (!OnCompanionHeroThread(image, owner) || changingCompanionHeroPanel ||
        companionHeroPanel.phase != CompanionHeroPanelPhase::Reserved) return false;
    const CompanionHeroPanelCall call;
    HeroPanelState hero = {};
    if (!ReadOwnedCompanionHeroPanel(image, owner, &hero) || !HeroPanelIsIdle(hero)) return false;

    unsigned char showEntry[] = {
        0x55u, 0x8Bu, 0xECu, 0x83u, 0xE4u, 0xF8u, 0x64u, 0xA1u, 0u, 0u, 0u, 0u,
        0x6Au, 0xFFu, 0x68u, 0u, 0u, 0u, 0u
    };
    const unsigned unwind = ImageAddress(image, 0x00B17AC6u);
    memcpy(showEntry + 15u, &unwind, sizeof(unwind));
    const unsigned show = ImageAddress(image, kShowHeroPanelRva);
    if (!NativeCodeMatches(image, show, showEntry) ||
        !CanSelectNativeHero(image, ImageAddress(image, kSelectHeroRva)) ||
        !CanHideNativeHero(image, ImageAddress(image, kHideHeroPanelRva))) return false;

    // The native wrapper copies the zero completion pair and resolves the
    // real local member row. The CUSTOM slot stays in the caller's owner.
    companionHeroPanel.phase = CompanionHeroPanelPhase::Opening;
    struct CompletionPair { unsigned function; unsigned context; };
    const CompletionPair completion = {};
    using ShowHeroPanel = void (__stdcall *)(void*, const CompletionPair*);
    reinterpret_cast<ShowHeroPanel>(show)(hero.view.lobby, &completion);
    if (!ReadOwnedCompanionHeroPanel(image, owner, &hero) || !hero.visible ||
        hero.view.memberRow > INT_MAX || hero.view.nativeItem >= kNativeHeroSelectorCapacity) return false;
    companionHeroPanel.admitted = hero.view;
    companionHeroPanel.phase = CompanionHeroPanelPhase::Shown;
    *view = hero.view;
    return true;
}

bool IsOwnedNativeCompanionHeroSelection(unsigned image, const NativeCompanionHeroOwner& owner,
                                         const NativeHeroMovieView& view) {
    const auto phase = companionHeroPanel.phase;
    HeroPanelState hero = {};
    return (phase == CompanionHeroPanelPhase::Opening || phase == CompanionHeroPanelPhase::Shown) &&
        OnCompanionHeroThread(image, owner) && ReadOwnedCompanionHeroPanel(image, owner, &hero) &&
        hero.visible && hero.view == view;
}

bool SelectNativeCompanionHero(unsigned image, const NativeCompanionHeroOwner& owner,
                               unsigned nativeItem, unsigned heroPbg, NativeHeroMovieView* view) {
    if (!view) return false;
    *view = {};
    if (!OnCompanionHeroThread(image, owner) || changingCompanionHeroPanel ||
        companionHeroPanel.phase != CompanionHeroPanelPhase::Shown || companionHeroPanel.releasedClip || !heroPbg ||
        nativeItem >= kNativeHeroSelectorCapacity) return false;
    const CompanionHeroPanelCall call;
    HeroPanelState before = {};
    if (!ReadOwnedCompanionHeroPanel(image, owner, &before) || !before.visible) return false;

    lss::ui::HeroSelectionCopiedRow roster[kNativeHeroSelectorCapacity];
    unsigned count = 0u;
    if (!CopyNativeHeroRoster(image, roster, ARRAYSIZE(roster), &count) ||
        nativeItem >= count || roster[nativeItem].pbg != heroPbg) return false;
    for (unsigned row = 0u; row < count; ++row)
        if (row != nativeItem && roster[row].pbg == heroPbg) return false;

    HeroPanelState current = {};
    if (!ReadOwnedCompanionHeroPanel(image, owner, &current) || !current.visible ||
        !(current.view == before.view)) return false;
    if (current.view.nativeItem != nativeItem) {
        const unsigned select = ImageAddress(image, kSelectHeroRva);
        if (!CanSelectNativeHero(image, select)) return false;
        SelectNativeHero(select, current.view.panel, nativeItem);
        if (!ReadOwnedCompanionHeroPanel(image, owner, &current) || !current.visible ||
            current.view.nativeItem != nativeItem) return false;
    }
    *view = current.view;
    return true;
}

bool CloseNativeCompanionHeroPanel(unsigned image, const NativeCompanionHeroOwner& owner) {
    if (!OnCompanionHeroThread(image, owner) || changingCompanionHeroPanel) return false;
    const CompanionHeroPanelCall call;
    HeroPanelState hero = {};
    if (!ReadOwnedCompanionHeroPanel(image, owner, &hero)) return false;
    const auto phase = companionHeroPanel.phase;
    if (HeroPanelIsIdle(hero)) {
        if (phase == CompanionHeroPanelPhase::Shown) return false;
        companionHeroPanel.phase = CompanionHeroPanelPhase::Closed;
        return true;
    }
    if (phase != CompanionHeroPanelPhase::Shown && phase != CompanionHeroPanelPhase::Opening) return false;

    const unsigned hide = ImageAddress(image, kHideHeroPanelRva);
    if (hero.visible && !CanHideNativeHero(image, hide)) return false;
    if (phase == CompanionHeroPanelPhase::Shown && hero.visible && !companionHeroPanel.releasedClip &&
        hero.view.nativeItem != companionHeroPanel.admitted.nativeItem) {
        const unsigned select = ImageAddress(image, kSelectHeroRva);
        if (!CanSelectNativeHero(image, select)) return false;
        SelectNativeHero(select, hero.view.panel, companionHeroPanel.admitted.nativeItem);
        if (!ReadOwnedCompanionHeroPanel(image, owner, &hero) || !hero.visible ||
            hero.view.nativeItem != companionHeroPanel.admitted.nativeItem) return false;
    }
    if (!CompleteCompanionHeroPresentation(image, owner, hero) ||
        !ReadOwnedCompanionHeroPanel(image, owner, &hero)) return false;
    if (hero.visible) {
        companionHeroPanel.admitted.memberRow = hero.view.memberRow;
        companionHeroPanel.phase = CompanionHeroPanelPhase::Hiding;
        using HideHeroPanel = void (__thiscall *)(void*);
        reinterpret_cast<HideHeroPanel>(hide)(hero.view.panel);
    }
    if (!ReadOwnedCompanionHeroPanel(image, owner, &hero) || !HeroPanelIsIdle(hero)) return false;
    companionHeroPanel.phase = CompanionHeroPanelPhase::Closed;
    return true;
}

} // namespace lss::dow2
