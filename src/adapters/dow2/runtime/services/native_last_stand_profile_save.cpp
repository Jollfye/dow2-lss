#include "native_last_stand_profile_save.h"

#include "diagnostics_sink.h"
#include "../game_image/verified_game_image.h"
#include "../game_image/native_memory_guard.h"
#include "../game_image/native_last_stand_manager.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../storage/save/last_stand_profile_save.h"
#include <cstdio>
#include <cstring>

namespace lss::dow2 {
namespace {

using native_memory::RangeReadable;
using native_memory::ReadU32;
using native_memory::ReadU8;

static_assert(sizeof(void*) == 4u && sizeof(wchar_t) == 2u);
constexpr char kSaveName[] = "LastStand.sav";
constexpr wchar_t kWideSaveName[] = L"LastStand.sav";
constexpr unsigned kProfileManagerVtable = 0x00CCB0D0u;
constexpr unsigned kRequestProfile = 0x003A6340u;
constexpr unsigned kAcceptProfile = 0x003A5AE0u;
constexpr unsigned kDecodeProfile = 0x003A4A80u;
constexpr unsigned kNormalizeWargear = 0x003E17C0u;
constexpr unsigned kConstructWriteTask = 0x000E91E0u;
constexpr unsigned kWriteTaskVtable = 0x00C9E0ECu;
constexpr unsigned kCompleteWriteTask = 0x000E9420u;
constexpr unsigned kStorageAccessorSlot = 0x00B895B8u;
constexpr unsigned kManagerProfile = 0x10u;
constexpr unsigned kManagerPayload = 0x14u;
constexpr unsigned kManagerPayloadSize = 0x18u;
constexpr unsigned kTaskData = 0x30u;
constexpr unsigned kTaskSize = 0x34u;

enum class ProfileInput { Empty, Available, MissingHeroes, Unverified };
enum class SavePolicy { Waiting, Native, PreserveMissingHeroes, Refused };

struct SaveTask {
    unsigned address = 0u;
    unsigned data = 0u;
    unsigned size = 0u;
    unsigned generation = 0u;
};

struct SaveProfile {
    unsigned generation = 0u;
    unsigned manager = 0u;
    unsigned profile = 0u;
    DWORD thread = 0u;
    ProfileInput input = ProfileInput::Empty;
    SavePolicy policy = SavePolicy::Waiting;
    bool stagedPayloadMatches = false;
    bool incomplete = false;
    unsigned sourceBytes = 0u;
    void* storage = nullptr;
    std::array<SaveTask, 8> queued;
    std::array<std::string_view, kHeroCount> roster;
    std::array<char, kLastStandSaveSizeLimit> source;
    LastStandSaveWriteBuffer writeBuffer;
};

unsigned gameImage = 0u;
CRITICAL_SECTION profileLock;
SaveProfile profileSave;

struct ProfileLock {
    ProfileLock() { EnterCriticalSection(&profileLock); }
    ~ProfileLock() { LeaveCriticalSection(&profileLock); }
    ProfileLock(const ProfileLock&) = delete;
    ProfileLock& operator=(const ProfileLock&) = delete;
};

template <typename T>
unsigned Address(T* value) {
    return reinterpret_cast<unsigned>(value);
}

void ReportSave(const char* stage, unsigned task, unsigned status, unsigned size) {
    auto& sink = runtime::LastStandDiagnostics();
    if (!sink.ShouldLog()) return;
    char line[192];
    const int length = std::snprintf(line, sizeof(line),
        "{\"event\":\"last_stand_save\",\"stage\":\"%s\",\"generation\":%u,"
        "\"task\":%u,\"status\":%u,\"bytes\":%u}",
        stage, profileSave.generation, task, status, size);
    if (length > 0 && static_cast<unsigned>(length) < sizeof(line))
        sink.TryWriteLine(runtime::DiagnosticChannel::Log, runtime::ComponentId::LastStandInterface,
                          line, static_cast<unsigned>(length));
}

bool Executable(unsigned address) {
    MEMORY_BASIC_INFORMATION page = {};
    return VirtualQuery(reinterpret_cast<const void*>(address), &page, sizeof(page)) == sizeof(page) &&
        native_memory::PageExecutableInImage(address, Address(page.AllocationBase));
}

unsigned CurrentProfileManager() {
    unsigned manager = 0u, table = 0u;
    return ReadU32(gameImage + kLastStandManagerRva, &manager) &&
        ReadU32(manager, &table) && table == gameImage + kProfileManagerVtable ? manager : 0u;
}

unsigned CurrentProfile(unsigned manager) {
    unsigned profile = 0u;
    return manager && ReadU32(manager + kManagerProfile, &profile) ? profile : 0u;
}

void* CurrentStorage() {
    unsigned accessor = 0u;
    using AccessStorage = void* (__cdecl *)();
    return ReadU32(gameImage + kStorageAccessorSlot, &accessor) && Executable(accessor)
        ? reinterpret_cast<AccessStorage>(accessor)() : nullptr;
}

bool StagedPayloadMatches(unsigned manager) {
    constexpr unsigned envelopeBytes = 3u * sizeof(unsigned);
    unsigned payload = 0u, size = 0u;
    return profileSave.sourceBytes > envelopeBytes &&
        ReadU32(manager + kManagerPayload, &payload) &&
        ReadU32(manager + kManagerPayloadSize, &size) && size == profileSave.sourceBytes - envelopeBytes &&
        RangeReadable(payload, size) &&
        std::memcmp(profileSave.source.data() + sizeof(unsigned), reinterpret_cast<const void*>(payload), size) == 0;
}

void ResetProfile(unsigned manager) {
    ++profileSave.generation;
    profileSave.manager = manager;
    profileSave.thread = GetCurrentThreadId();
    profileSave.profile = profileSave.sourceBytes = 0u;
    profileSave.storage = nullptr;
    profileSave.input = ProfileInput::Empty;
    profileSave.policy = SavePolicy::Waiting;
    profileSave.stagedPayloadMatches = false;
    profileSave.queued.fill({});
    ReportSave("load_requested", 0u, 0u, 0u);
}

unsigned char __attribute__((force_align_arg_pointer)) __fastcall ReceiveProfile(
        void* result, void*, void* manager) {
    using AcceptProfile = unsigned char (__thiscall *)(void*, void*);
    const auto accept = reinterpret_cast<AcceptProfile>(gameImage + kAcceptProfile);
    const auto owner = Address(manager);
    if (!owner || CurrentProfileManager() != owner) return accept(result, manager);

    const ProfileLock lock;
    if (profileSave.manager != owner || profileSave.policy != SavePolicy::Waiting) ResetProfile(owner);
    unsigned data = 0u, size = 0u;
    unsigned char present = 0u;
    const auto event = Address(result);
    profileSave.sourceBytes = 0u;
    if (ReadU8(event + 0x0Cu, &present) && present && ReadU32(event + 0x20u, &data) &&
        ReadU32(event + 0x24u, &size) && size <= profileSave.source.size() && RangeReadable(data, size)) {
        std::memcpy(profileSave.source.data(), reinterpret_cast<const void*>(data), size);
        profileSave.sourceBytes = size;
    }

    const unsigned char accepted = accept(result, manager);
    profileSave.input = accepted ? ProfileInput::Unverified : ProfileInput::Empty;
    if (accepted && StagedPayloadMatches(owner)) {
        const std::string_view bytes(profileSave.source.data(), profileSave.sourceBytes);
        const auto roster = ClassifyLastStandSave(bytes, profileSave.roster.data(), profileSave.roster.size());
        if (roster == LastStandSaveRoster::Available) {
            profileSave.input = ProfileInput::Available;
            profileSave.incomplete = false;
        } else if (roster == LastStandSaveRoster::MissingHeroes) {
            profileSave.input = ProfileInput::MissingHeroes;
            profileSave.incomplete = true;
        }
    }
    ReportSave("load_finished", 0u, static_cast<unsigned>(profileSave.input), profileSave.sourceBytes);
    return accepted;
}

void __attribute__((force_align_arg_pointer)) __stdcall NormalizeLoadedWargear(
        const unsigned* blueprint, void* removedWargear) {
    unsigned pbg = 0u;
    if (ReadU32(Address(blueprint), &pbg) && pbg) {
        using Normalize = void (__stdcall *)(const unsigned*, void*);
        reinterpret_cast<Normalize>(gameImage + kNormalizeWargear)(blueprint, removedWargear);
        return;
    }
    const ProfileLock lock;
    profileSave.incomplete = true;
    if (profileSave.policy == SavePolicy::Native) profileSave.policy = SavePolicy::Refused;
}

bool IsProfileName(const void* name) {
    unsigned text = 0u;
    return ReadU32(Address(name), &text) && RangeReadable(text, sizeof(kWideSaveName)) &&
        std::memcmp(reinterpret_cast<const void*>(text), kWideSaveName, sizeof(kWideSaveName)) == 0;
}

SaveTask* FindSaveTask(unsigned address) {
    for (auto& task : profileSave.queued)
        if (task.address == address) return &task;
    return nullptr;
}

void* __attribute__((force_align_arg_pointer)) __stdcall ConstructProfileSaveTask(
        void* memory, const void* name, const char* bytes, unsigned size) {
    using Construct = void* (__stdcall *)(void*, const void*, const char*, unsigned);
    auto* task = reinterpret_cast<Construct>(gameImage + kConstructWriteTask)(memory, name, bytes, size);
    if (!task || !IsProfileName(name)) return task;

    const ProfileLock lock;
    const unsigned address = Address(task);
    if (auto* previous = FindSaveTask(address)) *previous = {};
    const unsigned owner = CurrentProfileManager();
    const unsigned current = CurrentProfile(owner);
    unsigned table = 0u, data = 0u, count = 0u;
    if (!owner || owner != profileSave.manager || !current || GetCurrentThreadId() != profileSave.thread ||
        (profileSave.policy != SavePolicy::Native &&
            (profileSave.policy != SavePolicy::PreserveMissingHeroes || current != profileSave.profile)) ||
        !ReadU32(address, &table) || table != gameImage + kWriteTaskVtable ||
        !ReadU32(address + kTaskData, &data) || !ReadU32(address + kTaskSize, &count) || count != size ||
        count > kLastStandSaveSizeLimit || !RangeReadable(data, count) ||
        !RangeReadable(Address(bytes), size) || std::memcmp(reinterpret_cast<const void*>(data), bytes, size) != 0)
        return task;

    if (auto* entry = FindSaveTask(0u)) {
        *entry = {address, data, count, profileSave.generation};
        ReportSave("queued", address, static_cast<unsigned>(profileSave.policy), count);
    }
    return task;
}

void __attribute__((force_align_arg_pointer)) __stdcall CompleteProfileSaveTask(void* task, unsigned success) {
    {
        const ProfileLock lock;
        if (auto* entry = FindSaveTask(Address(task))) {
            ReportSave("completed", entry->address, success & 0xFFu, entry->size);
            *entry = {};
        }
    }
    using Complete = void (__stdcall *)(void*, unsigned);
    reinterpret_cast<Complete>(gameImage + kCompleteWriteTask)(task, success);
}

struct ProfileStorage {
    void* receiver;
    const char* name;
};

unsigned StorageMethod(void* receiver, unsigned slot) {
    unsigned table = 0u, method = 0u;
    return ReadU32(Address(receiver), &table) && table && ReadU32(table + slot, &method) &&
        Executable(method) ? method : 0u;
}

std::size_t ReadProfileStorage(void* context, char* bytes, std::size_t capacity) {
    const auto& store = *static_cast<ProfileStorage*>(context);
    const unsigned sizeMethod = StorageMethod(store.receiver, 0x20u);
    const unsigned readMethod = StorageMethod(store.receiver, 0x04u);
    if (!sizeMethod || !readMethod) return 0u;
    using GetSize = int (__thiscall *)(void*, const char*);
    using Read = int (__thiscall *)(void*, const char*, void*, int);
    const int size = reinterpret_cast<GetSize>(sizeMethod)(store.receiver, store.name);
    if (size <= 0 || static_cast<std::size_t>(size) > capacity) return 0u;
    const int copied = reinterpret_cast<Read>(readMethod)(store.receiver, store.name, bytes, size);
    return copied == size ? static_cast<std::size_t>(size) : 0u;
}

bool WriteProfileStorage(void* context, std::string_view bytes) {
    const auto& store = *static_cast<ProfileStorage*>(context);
    const unsigned method = StorageMethod(store.receiver, 0u);
    using Write = unsigned char (__thiscall *)(void*, const char*, const void*, int);
    return method && reinterpret_cast<Write>(method)(store.receiver, store.name, bytes.data(),
                                                       static_cast<int>(bytes.size()));
}

} // namespace

extern "C" {
unsigned g_lastStandReadTarget = 0u;
unsigned g_lastStandDecodeTarget = 0u;
unsigned g_lastStandWriteReturn = 0u;

void __attribute__((force_align_arg_pointer)) __cdecl RequestLastStandSaveLoad(unsigned manager) {
    const ProfileLock lock;
    ResetProfile(manager);
}

void __attribute__((force_align_arg_pointer)) __cdecl BeginLastStandSaveDecode(unsigned manager) {
    const ProfileLock lock;
    if (manager != profileSave.manager || profileSave.policy != SavePolicy::Waiting) ResetProfile(manager);
    profileSave.profile = CurrentProfile(manager);
    unsigned payloadBytes = 0u;
    if (ReadU32(manager + kManagerPayloadSize, &payloadBytes) && payloadBytes &&
        profileSave.input == ProfileInput::Empty) profileSave.input = ProfileInput::Unverified;
    profileSave.stagedPayloadMatches = profileSave.input == ProfileInput::MissingHeroes && StagedPayloadMatches(manager);
}

void __attribute__((force_align_arg_pointer)) __cdecl FinishLastStandSaveDecode(unsigned manager, unsigned result) {
    const ProfileLock lock;
    if (profileSave.manager != manager || profileSave.thread != GetCurrentThreadId() ||
        profileSave.policy != SavePolicy::Waiting) return;
    const bool bound = CurrentProfileManager() == manager && profileSave.profile &&
        CurrentProfile(manager) == profileSave.profile;
    if (bound && (result & 0xFFu) && profileSave.stagedPayloadMatches) profileSave.storage = CurrentStorage();

    if (profileSave.storage) {
        profileSave.policy = SavePolicy::PreserveMissingHeroes;
    } else if (!bound || profileSave.incomplete || profileSave.input == ProfileInput::Unverified) {
        profileSave.policy = SavePolicy::Refused;
    } else {
        profileSave.policy = SavePolicy::Native;
    }
    ReportSave("profile_ready", 0u, static_cast<unsigned>(profileSave.policy), profileSave.sourceBytes);
}

unsigned __attribute__((force_align_arg_pointer)) __cdecl ExecuteLastStandSaveWrite(
        const char* name, const void* task, void* receiver) {
    const unsigned address = Address(task);
    unsigned data = 0u, size = 0u;
    if (!ReadU32(address + kTaskData, &data) || !ReadU32(address + kTaskSize, &size)) return 0u;
    ProfileStorage storage{receiver, name};
    const std::string_view update(reinterpret_cast<const char*>(data), size);
    const bool lastStand = RangeReadable(Address(name), sizeof(kSaveName)) &&
        std::memcmp(name, kSaveName, sizeof(kSaveName)) == 0;
    if (!lastStand) return WriteProfileStorage(&storage, update) ? 1u : 0u;

    const ProfileLock lock;
    const auto* entry = FindSaveTask(address);
    if (!entry || entry->generation != profileSave.generation || entry->data != data ||
        entry->size != size || !RangeReadable(data, size)) {
        ReportSave("unowned_write", address, 0u, size);
        return 0u;
    }
    if (profileSave.policy == SavePolicy::Native) return WriteProfileStorage(&storage, update) ? 1u : 0u;
    if (profileSave.policy != SavePolicy::PreserveMissingHeroes || receiver != profileSave.storage) return 0u;

    const LastStandSaveStorage access{&storage, &ReadProfileStorage, &WriteProfileStorage};
    const auto saved = WriteLastStandSave(std::string_view(profileSave.source.data(), profileSave.sourceBytes), update,
        profileSave.roster.data(), profileSave.roster.size(), access, profileSave.writeBuffer);
    ReportSave("write_checked", address, static_cast<unsigned>(saved.status),
               static_cast<unsigned>(saved.confirmedBytes));
    using Status = LastStandSaveWriteStatus;
    if (saved.status == Status::Stored) {
        std::memcpy(profileSave.source.data(), profileSave.writeBuffer.merged.data(), saved.confirmedBytes);
        profileSave.sourceBytes = static_cast<unsigned>(saved.confirmedBytes);
        return 1u;
    }
    if (saved.status == Status::SourceChanged || saved.status == Status::Unconfirmed)
        profileSave.policy = SavePolicy::Refused;
    return saved.status == Status::Unconfirmed ? 1u : 0u;
}

// ESI is the profile manager at the native request. The original call uses
// the same register and return address.
void __attribute__((naked)) LastStandSaveRequestBridge() {
    __asm__ volatile(
        "pushfl\n"
        "pushal\n"
        "pushl %esi\n"
        "call _RequestLastStandSaveLoad\n"
        "addl $4, %esp\n"
        "popal\n"
        "popfl\n"
        "jmp *_g_lastStandReadTarget\n");
}

// EDI owns the allocated profile. Preserve the native AL result and bind
// the profile only once the game has decoded it.
void __attribute__((naked)) LastStandSaveDecodeBridge() {
    __asm__ volatile(
        "pushfl\n"
        "pushal\n"
        "pushl %edi\n"
        "call _BeginLastStandSaveDecode\n"
        "addl $4, %esp\n"
        "popal\n"
        "popfl\n"
        "call *_g_lastStandDecodeTarget\n"
        "pushfl\n"
        "pushal\n"
        "pushl %eax\n"
        "pushl %edi\n"
        "call _FinishLastStandSaveDecode\n"
        "addl $8, %esp\n"
        "popal\n"
        "popfl\n"
        "ret\n");
}

// ESI is the queued task, EAX the storage receiver and [ESP+8] the filename.
void __attribute__((naked)) LastStandSaveWriteBridge() {
    __asm__ volatile(
        "pushl %eax\n"
        "pushl %esi\n"
        "leal 16(%esp), %eax\n"
        "pushl %eax\n"
        "call _ExecuteLastStandSaveWrite\n"
        "addl $12, %esp\n"
        "jmp *_g_lastStandWriteReturn\n");
}
}

namespace {

constexpr unsigned char kRequestCall[] = {0xE8, 0x87, 0x0D, 0, 0};
constexpr unsigned char kReceiveCall[] = {0xE8, 0xE8, 0x03, 0, 0};
constexpr unsigned char kDecodeCall[] = {0xE8, 0x76, 0x01, 0, 0};
constexpr unsigned char kWargearCall[] = {0xE8, 0x0B, 0x14, 0, 0};
constexpr unsigned char kConstructCall[] = {0xE8, 0xA1, 0xFC, 0xFF, 0xFF};
constexpr unsigned char kCompleteCall[] = {0xE8, 0x1C, 0, 0, 0};
constexpr unsigned char kWriteWindow[] = {
    0x8B, 0x4E, 0x34, 0x8B, 0x10, 0x8B, 0x12, 0x51, 0x8B, 0x4E, 0x30,
    0x51, 0x8D, 0x4C, 0x24, 0x10, 0x51, 0x8B, 0xC8, 0xFF, 0xD2
};
constexpr unsigned kWriteWindowRva = 0x000E93C2u;

struct Hook {
    unsigned rva, target, length;
    const unsigned char* original;
    unsigned char patch[sizeof(kWriteWindow)];
};

bool Match(unsigned address, const unsigned char* bytes, unsigned size) {
    return RangeReadable(address, size) && std::memcmp(reinterpret_cast<const void*>(address), bytes, size) == 0;
}

bool WriteHook(unsigned address, const unsigned char* patch, unsigned size) {
    auto* destination = reinterpret_cast<void*>(address);
    DWORD oldProtection = 0u, restoredProtection = 0u;
    if (!VirtualProtect(destination, size, PAGE_EXECUTE_READWRITE, &oldProtection)) return false;
    std::memcpy(destination, patch, size);
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), destination, size);
    const BOOL restored = VirtualProtect(destination, size, oldProtection, &restoredProtection);
    return flushed && restored && Match(address, patch, size);
}

} // namespace

bool InstallNativeLastStandProfileSave(unsigned image) {
    runtime::VerifiedGameImage verified = {};
    if (!image || gameImage || !runtime::GetVerifiedGameImage(&verified) || verified.image_base != image ||
        std::strcmp(verified.sha256, LSS_SUPPORTED_GAME_SHA256) != 0) return false;

    Hook hooks[] = {
        {0x003A55B4u, Address(&LastStandSaveRequestBridge), sizeof(kRequestCall), kRequestCall, {}},
        {0x003A56F3u, Address(&ReceiveProfile), sizeof(kReceiveCall), kReceiveCall, {}},
        {0x003A4905u, Address(&LastStandSaveDecodeBridge), sizeof(kDecodeCall), kDecodeCall, {}},
        {0x000E953Au, Address(&ConstructProfileSaveTask), sizeof(kConstructCall), kConstructCall, {}},
        {kWriteWindowRva, Address(&LastStandSaveWriteBridge), sizeof(kWriteWindow), kWriteWindow, {}},
        {0x000E93FFu, Address(&CompleteProfileSaveTask), sizeof(kCompleteCall), kCompleteCall, {}},
        {0x003E03B0u, Address(&NormalizeLoadedWargear), sizeof(kWargearCall), kWargearCall, {}}
    };
    for (auto& hook : hooks) {
        const unsigned site = image + hook.rva;
        if (!native_memory::PageExecutableInImage(site, image) || !Match(site, hook.original, hook.length))
            return false;
        std::memset(hook.patch, 0x90, hook.length);
        hook.patch[0] = hook.original[0] == 0xE8u ? 0xE8u : 0xE9u;
        const unsigned relative = hook.target - (site + 5u);
        std::memcpy(hook.patch + 1u, &relative, sizeof(relative));
    }
    if (!InitializeCriticalSectionAndSpinCount(&profileLock, 0u)) return false;
    for (unsigned index = 0u; index < profileSave.roster.size(); ++index)
        profileSave.roster[index] = HeroBlueprint(index);
    gameImage = image;
    g_lastStandReadTarget = image + kRequestProfile;
    g_lastStandDecodeTarget = image + kDecodeProfile;
    g_lastStandWriteReturn = image + kWriteWindowRva + sizeof(kWriteWindow);
    for (std::size_t index = 0u; index < std::size(hooks); ++index) {
        const auto& hook = hooks[index];
        if (WriteHook(image + hook.rva, hook.patch, hook.length)) continue;
        for (std::size_t remaining = index + 1u; remaining > 0u; --remaining) {
            const auto& changed = hooks[remaining - 1u];
            if (Match(image + changed.rva, changed.patch, changed.length))
                (void)WriteHook(image + changed.rva, changed.original, changed.length);
        }
        return false;
    }
    return true;
}

} // namespace lss::dow2
