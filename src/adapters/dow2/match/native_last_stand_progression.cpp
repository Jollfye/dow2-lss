#include "native_last_stand_progression.h"

#include "../runtime/game_image/native_memory_guard.h"
#include "../runtime/game_image/native_last_stand_manager.h"
#include "../runtime/game_image/verified_game_image.h"
#include "../../../bootstrap/verification/supported_game.h"
#include "last_stand_results_windows.h"
#include <cstring>

namespace lss::dow2 {
namespace {

using native_memory::PageCovers;
using native_memory::PageExecutableInImage;
using native_memory::ReadU32;

constexpr unsigned kManagerEventSlotRva = 0x00CCB0D0u;
constexpr unsigned kManagerEventRva = 0x003A5440u;
constexpr unsigned kDebriefApplyCallRva = 0x006DADF4u;
constexpr unsigned kApplyExperienceRva = 0x003E1B60u;
constexpr unsigned kApplyExperienceStoreRva = 0x003E1BDCu;
constexpr unsigned kAwardExperienceSlotRva = 0x00CD8274u;
constexpr unsigned kAwardExperienceTaskRva = 0x00433260u;
constexpr unsigned kCollectResultCallRva = 0x00008098u;
constexpr unsigned kCollectResultRva = 0x000080E5u;
constexpr unsigned kStoreResultCallRva = 0x000080ADu;
constexpr unsigned kStoreResultRva = 0x0000A966u;
constexpr unsigned kSaveActiveProfileCallRva = 0x003A5390u;
constexpr unsigned kSaveDeactivatedProfileCallRva = 0x003A5400u;
constexpr unsigned kSaveProfileRva = 0x003A4F80u;
constexpr unsigned kEventIdOffset = 4u;
constexpr unsigned kHeroExperienceEvent = 0x3Eu;
constexpr unsigned kWaveReachedEvent = 0x78u;
constexpr unsigned kScoreEvent = 0x79u;

static_assert(sizeof(void*) == 4u && sizeof(unsigned) == 4u);

using ManagerEvent = void (__thiscall*)(void*, const void*);
using ApplyExperience = void (__stdcall*)(void*, float);
using AwardExperienceTask = void (__thiscall*)(void*);
using CollectResult = bool (__thiscall*)(void*);
using StoreResult = bool (__stdcall*)(void*);
using SaveProfile = void (__thiscall*)(void*);

volatile LONG hookImage = 0;
volatile LONG installing = 0;
OwnsNativeLocalLastStandMatch ownsLocalMatch = nullptr;
OwnsNativeLocalLastStandMatch ownsLocalProfileSave = nullptr;
NativeLastStandProgressionScope hookScope = NativeLastStandProgressionScope::EventsAndDebrief;
bool unsafeInstallation = false;

template <size_t Size>
bool MatchesCode(unsigned image, unsigned rva, const unsigned char (&bytes)[Size]) {
    const unsigned address = image + rva;
    return PageExecutableInImage(address, image) && PageCovers(address, Size) &&
        std::memcmp(reinterpret_cast<const void*>(address), bytes, Size) == 0;
}

unsigned CurrentManager(unsigned image) {
    unsigned manager = 0u, table = 0u;
    return ReadU32(image + kLastStandManagerRva, &manager) && ReadU32(manager, &table) &&
        table == image + kManagerEventSlotRva ? manager : 0u;
}

struct ProgressionRoute {
    unsigned image;
    bool local;
};

unsigned BoundImage() {
    return static_cast<unsigned>(InterlockedCompareExchange(&hookImage, 0, 0));
}

ProgressionRoute ReadProgressionRoute(bool canSuppress, const void* receiver, bool savingProfile = false) {
    const unsigned image = BoundImage();
    const auto ownsMatch = image ? (savingProfile && ownsLocalProfileSave ? ownsLocalProfileSave : ownsLocalMatch)
                                 : nullptr;
    const bool local = canSuppress && ownsMatch &&
        (!receiver || CurrentManager(image) == reinterpret_cast<unsigned>(receiver)) &&
        ownsMatch(image);
    return {image, local};
}

void __attribute__((force_align_arg_pointer)) __fastcall ReceiveManagerEvent(void* receiver, void*, const void* event) {
    const DWORD lastError = GetLastError();
    const unsigned address = reinterpret_cast<unsigned>(event);
    unsigned id = 0u;
    const bool progression = receiver && address && address <= UINT_MAX - kEventIdOffset &&
        ReadU32(address + kEventIdOffset, &id) &&
        (id == kHeroExperienceEvent || id == kWaveReachedEvent || id == kScoreEvent);
    const auto route = ReadProgressionRoute(progression, receiver);
    SetLastError(lastError);
    if (!route.local) reinterpret_cast<ManagerEvent>(route.image + kManagerEventRva)(receiver, event);
}

void __attribute__((force_align_arg_pointer)) __stdcall ApplyDebriefExperience(void* hero, float experience) {
    const DWORD lastError = GetLastError();
    const auto route = ReadProgressionRoute(true, nullptr);
    SetLastError(lastError);
    if (!route.local) reinterpret_cast<ApplyExperience>(route.image + kApplyExperienceRva)(hero, experience);
}

void __attribute__((force_align_arg_pointer)) __fastcall ExecuteExperienceAward(void* task, void*) {
    const DWORD lastError = GetLastError();
    const auto route = ReadProgressionRoute(true, nullptr);
    SetLastError(lastError);
    if (!route.local) reinterpret_cast<AwardExperienceTask>(route.image + kAwardExperienceTaskRva)(task);
}

bool __attribute__((force_align_arg_pointer)) __fastcall CollectMatchResult(void* context, void*) {
    const DWORD lastError = GetLastError();
    const auto route = ReadProgressionRoute(true, nullptr);
    SetLastError(lastError);
    return !route.local && reinterpret_cast<CollectResult>(route.image + kCollectResultRva)(context);
}

bool __attribute__((force_align_arg_pointer)) __stdcall StoreMatchResult(void* context) {
    const DWORD lastError = GetLastError();
    const auto route = ReadProgressionRoute(true, nullptr);
    SetLastError(lastError);
    return !route.local && reinterpret_cast<StoreResult>(route.image + kStoreResultRva)(context);
}

void __attribute__((force_align_arg_pointer)) __fastcall SaveLastStandProfile(void* manager, void*) {
    const DWORD lastError = GetLastError();
    const auto route = ReadProgressionRoute(manager != nullptr, manager, true);
    SetLastError(lastError);
    if (!route.local) reinterpret_cast<SaveProfile>(route.image + kSaveProfileRva)(manager);
}

struct NativeHook {
    unsigned siteRva;
    unsigned nativeRva;
    unsigned replacement;
};

struct NativeHooks {
    NativeHook slots[2];
    NativeHook calls[5];
    unsigned slotCount;
    unsigned callCount;
};

NativeHooks HooksFor(NativeLastStandProgressionScope scope) {
    const bool entireMatch = scope == NativeLastStandProgressionScope::EntireLocalMatch;
    return {
        {{kManagerEventSlotRva, kManagerEventRva, reinterpret_cast<unsigned>(&ReceiveManagerEvent)},
         {kAwardExperienceSlotRva, kAwardExperienceTaskRva, reinterpret_cast<unsigned>(&ExecuteExperienceAward)}},
        {{kDebriefApplyCallRva, kApplyExperienceRva, reinterpret_cast<unsigned>(&ApplyDebriefExperience)},
         {kCollectResultCallRva, kCollectResultRva, reinterpret_cast<unsigned>(&CollectMatchResult)},
         {kStoreResultCallRva, kStoreResultRva, reinterpret_cast<unsigned>(&StoreMatchResult)},
         {kSaveActiveProfileCallRva, kSaveProfileRva, reinterpret_cast<unsigned>(&SaveLastStandProfile)},
         {kSaveDeactivatedProfileCallRva, kSaveProfileRva, reinterpret_cast<unsigned>(&SaveLastStandProfile)}},
        entireMatch ? 2u : 1u,
        entireMatch ? 5u : 1u
    };
}

struct RelativeCall {
    unsigned char bytes[5];
};

RelativeCall CallTo(unsigned site, unsigned target) {
    RelativeCall call = {{0xE8}};
    const unsigned displacement = target - (site + sizeof(call.bytes));
    std::memcpy(call.bytes + 1u, &displacement, sizeof(displacement));
    return call;
}

template <size_t Before, size_t After>
bool CallContextMatches(unsigned image, unsigned rva, const unsigned char (&arguments)[Before],
                        const unsigned char (&resume)[After]) {
    return MatchesCode(image, rva - Before, arguments) &&
        MatchesCode(image, rva + sizeof(RelativeCall::bytes), resume);
}

bool IsImageSlot(unsigned image, unsigned address) {
    MEMORY_BASIC_INFORMATION page;
    return PageCovers(address, sizeof(void*)) &&
        VirtualQuery(reinterpret_cast<const void*>(address), &page, sizeof(page)) == sizeof(page) &&
        page.Type == MEM_IMAGE && page.AllocationBase == reinterpret_cast<void*>(image);
}

bool InstallSlot(unsigned image, const NativeHook& hook) {
    auto* slot = reinterpret_cast<void* volatile*>(image + hook.siteRva);
    auto* address = const_cast<void**>(slot);
    auto* native = reinterpret_cast<void*>(image + hook.nativeRva);
    auto* bridge = reinterpret_cast<void*>(hook.replacement);
    const SIZE_T slotSize = sizeof(void*);
    DWORD old = 0u, ignored = 0u;
    if (!VirtualProtect(address, slotSize, PAGE_READWRITE, &old)) return false;
    const bool exchanged = InterlockedCompareExchangePointer(slot, bridge, native) == native;
    if (VirtualProtect(address, slotSize, old, &ignored)) return exchanged;
    if (exchanged) InterlockedCompareExchangePointer(slot, native, bridge);
    if (!VirtualProtect(address, slotSize, old, &ignored)) unsafeInstallation = true;
    return false;
}

bool InstallCall(unsigned image, const NativeHook& hook) {
    // The owning Start thread installs before native match callbacks can run.
    const unsigned site = image + hook.siteRva;
    const auto original = CallTo(site, image + hook.nativeRva);
    const auto call = CallTo(site, hook.replacement);
    auto* address = reinterpret_cast<void*>(site);
    const SIZE_T size = sizeof(call.bytes);
    DWORD old = 0u, ignored = 0u;
    if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    const HANDLE process = GetCurrentProcess();
    if (std::memcmp(address, original.bytes, size) == 0) {
        std::memcpy(address, call.bytes, size);
        if (FlushInstructionCache(process, address, size) && VirtualProtect(address, size, old, &ignored))
            return true;
        std::memcpy(address, original.bytes, size);
        if (!FlushInstructionCache(process, address, size)) unsafeInstallation = true;
    }
    if (!VirtualProtect(address, size, old, &ignored)) unsafeInstallation = true;
    return false;
}

bool HooksInstalled(unsigned image, const NativeHooks& hooks) {
    for (unsigned i = 0u; i < hooks.slotCount; ++i) {
        const auto& hook = hooks.slots[i];
        unsigned entry = 0u;
        const unsigned site = image + hook.siteRva;
        if (!IsImageSlot(image, site) || !ReadU32(site, &entry) || entry != hook.replacement) return false;
    }
    for (unsigned i = 0u; i < hooks.callCount; ++i) {
        const auto& hook = hooks.calls[i];
        if (!MatchesCode(image, hook.siteRva, CallTo(image + hook.siteRva, hook.replacement).bytes)) return false;
    }
    return true;
}

bool CanPrepareHooks(unsigned image, NativeLastStandProgressionScope scope) {
    if (!CurrentManager(image) ||
        !MatchesCode(image, kManagerEventRva, kManagerEventBytes) ||
        !CallContextMatches(image, kDebriefApplyCallRva, kDebriefApplyArguments, kDebriefApplyResume) ||
        !MatchesCode(image, kApplyExperienceRva, kApplyExperienceEntry) ||
        !MatchesCode(image, kApplyExperienceStoreRva, kApplyExperienceStore)) return false;

    if (scope == NativeLastStandProgressionScope::EventsAndDebrief) return true;
    return MatchesCode(image, kAwardExperienceTaskRva + 5u, kAwardExperienceReceiver) &&
        CallContextMatches(image, kCollectResultCallRva, kCollectResultArguments, kCollectResultResume) &&
        CallContextMatches(image, kStoreResultCallRva, kStoreResultArguments, kStoreResultResume) &&
        CallContextMatches(image, kSaveActiveProfileCallRva, kSaveProfileArguments, kSaveProfileResume) &&
        CallContextMatches(image, kSaveDeactivatedProfileCallRva, kSaveProfileArguments, kSaveProfileResume) &&
        MatchesCode(image, kSaveProfileRva, kSaveProfileEntry) &&
        PageExecutableInImage(image + kCollectResultRva, image) && PageExecutableInImage(image + kStoreResultRva, image);
}

bool PrepareHooks(unsigned image, OwnsNativeLocalLastStandMatch ownsMatch, NativeLastStandProgressionScope scope,
                  OwnsNativeLocalLastStandMatch ownsProfileSave) {
    const unsigned bound = BoundImage();
    if (unsafeInstallation || (bound && (bound != image || ownsLocalMatch != ownsMatch ||
        ownsLocalProfileSave != ownsProfileSave || hookScope != scope)) ||
        !CanPrepareHooks(image, scope)) return false;

    const auto hooks = HooksFor(scope);
    bool nativeSlots[ARRAYSIZE(hooks.slots)] = {};
    bool nativeCalls[ARRAYSIZE(hooks.calls)] = {};
    for (unsigned i = 0u; i < hooks.slotCount; ++i) {
        const auto& hook = hooks.slots[i];
        const unsigned site = image + hook.siteRva;
        unsigned entry = 0u;
        if (!IsImageSlot(image, site) || !ReadU32(site, &entry)) return false;
        nativeSlots[i] = entry == image + hook.nativeRva;
        if (!nativeSlots[i] && (!bound || entry != hook.replacement)) return false;
    }
    for (unsigned i = 0u; i < hooks.callCount; ++i) {
        const auto& hook = hooks.calls[i];
        const unsigned site = image + hook.siteRva;
        nativeCalls[i] = MatchesCode(image, hook.siteRva, CallTo(site, image + hook.nativeRva).bytes);
        if (!nativeCalls[i] && (!bound || !MatchesCode(image, hook.siteRva, CallTo(site, hook.replacement).bytes)))
            return false;
    }

    if (!bound) {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&ReceiveManagerEvent), &self)) return false;
        ownsLocalMatch = ownsMatch;
        ownsLocalProfileSave = ownsProfileSave;
        hookScope = scope;
        // Publish the immutable callback before any native slot can invoke it.
        InterlockedExchange(&hookImage, static_cast<LONG>(image));
    }

    // A partial installation forwards stock. A later Prepare can safely reuse
    // verified dormant hooks. The owner admits a local match only after readiness.
    for (unsigned i = 0u; i < hooks.slotCount; ++i)
        if (nativeSlots[i] && !InstallSlot(image, hooks.slots[i])) return false;
    for (unsigned i = 0u; i < hooks.callCount; ++i)
        if (nativeCalls[i] && !InstallCall(image, hooks.calls[i])) return false;
    return HooksInstalled(image, hooks);
}

} // namespace

bool PrepareNativeLocalLastStandProgression(unsigned image, OwnsNativeLocalLastStandMatch ownsMatch,
                                           NativeLastStandProgressionScope scope,
                                           OwnsNativeLocalLastStandMatch ownsProfileSave) {
    runtime::VerifiedGameImage verified;
    if (!ownsMatch || !image || image > UINT_MAX - kLastStandManagerRva - sizeof(unsigned) ||
        !runtime::GetVerifiedGameImage(&verified) || verified.image_base != image ||
        verified.module != GetModuleHandleW(nullptr) || std::strcmp(verified.sha256, LSS_SUPPORTED_GAME_SHA256) != 0)
        return false;

    if (InterlockedCompareExchange(&installing, 1, 0) != 0) return false;
    const bool ready = PrepareHooks(image, ownsMatch, scope, ownsProfileSave);
    InterlockedExchange(&installing, 0);
    return ready;
}

bool NativeLocalLastStandProgressionReady(unsigned image, OwnsNativeLocalLastStandMatch ownsMatch,
                                         NativeLastStandProgressionScope scope,
                                         OwnsNativeLocalLastStandMatch ownsProfileSave) {
    if (InterlockedCompareExchange(&installing, 1, 0) != 0) return false;
    const bool ready = image && BoundImage() == image && ownsMatch && ownsLocalMatch == ownsMatch &&
        ownsLocalProfileSave == ownsProfileSave && hookScope == scope && !unsafeInstallation &&
        HooksInstalled(image, HooksFor(scope));
    InterlockedExchange(&installing, 0);
    return ready;
}

} // namespace lss::dow2
