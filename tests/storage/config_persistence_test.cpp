#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../src/storage/config/config_service.h"
#include "../../src/storage/config/settings_codec.h"
#include "../../src/variants/lssfs/runtime/final_stand_settings.h"
#include "../../src/variants/lssfs/wargear/final_stand_host_equipment.h"

#include <windows.h>
#include <wincrypt.h>
#include <winioctl.h>
#include <winternl.h>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

// Build supplies the allowed fixture root as an absolute wide string.
// Artifacts are written inside a fresh direct child without cleanup.
#ifndef LSS_CONFIG_TEST_ALLOWED_ROOT
#error Define LSS_CONFIG_TEST_ALLOWED_ROOT as the authorized fixture root
#endif
#ifndef LSS_CONFIG_VERIFICATION
#error This fixture requires the verification-only configuration seam
#endif

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckNe;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

class Handle {
public:
    Handle() : value(INVALID_HANDLE_VALUE), guard(INVALID_HANDLE_VALUE) {}
    ~Handle() { Close(); }

    void Close() {
        if (guard != INVALID_HANDLE_VALUE) {
            CloseHandle(guard);
            guard = INVALID_HANDLE_VALUE;
        }
        if (value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
            value = INVALID_HANDLE_VALUE;
        }
    }

    HANDLE value;
    HANDLE guard;

private:
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

bool Join(wchar_t* out, unsigned cap, const wchar_t* parent, const wchar_t* leaf) {
    const int n = std::swprintf(out, cap, L"%ls\\%ls", parent, leaf);
    return n > 0 && static_cast<unsigned>(n) < cap;
}

bool Utf8(const wchar_t* input, char* output, unsigned cap) {
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input, -1, output,
                               static_cast<int>(cap), nullptr, nullptr) > 0;
}

bool NormalAbsolute(const wchar_t* path) {
    if (!path) {
        return false;
    }
    const unsigned n = static_cast<unsigned>(std::wcslen(path));
    if (n < 4u || n >= 380u ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || path[2] != L'\\' ||
        path[n - 1u] == L'\\' || path[n - 1u] == L'.' || path[n - 1u] == L' ') {
        return false;
    }
    for (unsigned i = 3u; i < n; ++i) {
        if (path[i] < L' ' || path[i] == L'/' || path[i] == L':' || path[i] == L'*' ||
            path[i] == L'?' || path[i] == L'<' || path[i] == L'>' || path[i] == L'|') {
            return false;
        }
        if (path[i] == L'\\' &&
            (i == 3u || path[i - 1u] == L'\\' || path[i - 1u] == L'.' || path[i - 1u] == L' ')) {
            return false;
        }
    }
    wchar_t full[lss::kSettingsPathMax] = {};
    const DWORD got = GetFullPathNameW(path, lss::kSettingsPathMax, full, nullptr);
    return got > 0u && got < lss::kSettingsPathMax && lstrcmpiW(path, full) == 0;
}

bool ValidFixtureRoot(const wchar_t* root, const wchar_t* candidate) {
    if (!NormalAbsolute(root) || !NormalAbsolute(candidate)) {
        return false;
    }
    const std::size_t n = std::wcslen(root);
    return std::wcslen(candidate) > n + 1u &&
           _wcsnicmp(root, candidate, n) == 0 &&
           candidate[n] == L'\\' &&
           std::wcschr(candidate + n + 1u, L'\\') == nullptr;
}

typedef NTSTATUS (NTAPI* NtCreateFileFn)(
    PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
    PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);

NtCreateFileFn g_ntCreate = nullptr;
HANDLE g_fixtureHandle = INVALID_HANDLE_VALUE;

NTSTATUS Relative(HANDLE parent, const wchar_t* leaf, ACCESS_MASK access, ULONG share,
                  ULONG disposition, ULONG options, HANDLE* out) {
    if (!g_ntCreate || !leaf || !*leaf || std::wcschr(leaf, L'\\') ||
        std::wcschr(leaf, L'/') || std::wcschr(leaf, L':') || !out) {
        return static_cast<NTSTATUS>(0xC000000Du);
    }
    const std::size_t n = std::wcslen(leaf);
    if (n >= lss::kSettingsPathMax) {
        return static_cast<NTSTATUS>(0xC000000Du);
    }
    UNICODE_STRING name = {};
    name.Buffer = const_cast<PWSTR>(leaf);
    name.Length = static_cast<USHORT>(n * sizeof(wchar_t));
    name.MaximumLength = name.Length;
    OBJECT_ATTRIBUTES object = {};
    object.Length = sizeof(object);
    object.RootDirectory = parent;
    object.ObjectName = &name;
    object.Attributes = OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE;
    IO_STATUS_BLOCK io = {};
    HANDLE result = INVALID_HANDLE_VALUE;
    const NTSTATUS status = g_ntCreate(
        &result, access | SYNCHRONIZE, &object, &io, nullptr, FILE_ATTRIBUTE_NORMAL,
        share, disposition, options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT,
        nullptr, 0);
    if (status >= 0) {
        *out = result;
    }
    return status;
}

bool RealDirectory(HANDLE h) {
    BY_HANDLE_FILE_INFORMATION info = {};
    return h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &info) &&
           (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
}

bool DirectoryHandle(const wchar_t* path, Handle* out) {
    if (!out || out->value != INVALID_HANDLE_VALUE) {
        return false;
    }
    out->value = CreateFileW(
        path, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (out->value == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info = {};
    if (!GetFileInformationByHandle(out->value, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        out->Close();
        return false;
    }
    return true;
}

class ParentGuards {
public:
    ParentGuards() : count_(0u) {
        std::memset(handles_, 0, sizeof(handles_));
    }
    ~ParentGuards() {
        while (count_ > 0u) {
            CloseHandle(handles_[--count_]);
        }
    }

    bool Acquire(const wchar_t* path) {
        if (!NormalAbsolute(path)) {
            return false;
        }
        wchar_t copy[lss::kSettingsPathMax] = {};
        std::wcscpy(copy, path);
        const unsigned n = static_cast<unsigned>(std::wcslen(copy));
        const wchar_t first = copy[3];
        copy[3] = 0;
        const bool rootOk = HoldRoot(copy);
        copy[3] = first;
        if (!rootOk) {
            return false;
        }
        unsigned start = 3u;
        for (unsigned i = 3u; i < n; ++i) {
            if (copy[i] == L'\\') {
                copy[i] = 0;
                const bool ok = HoldRelative(copy + start);
                copy[i] = L'\\';
                start = i + 1u;
                if (!ok) {
                    return false;
                }
            }
        }
        return HoldRelative(copy + start);
    }

    HANDLE Work() const { return count_ ? handles_[count_ - 1u] : INVALID_HANDLE_VALUE; }

private:
    bool HoldRoot(const wchar_t* path) {
        if (count_ >= lss::kSettingsPathMax) {
            return false;
        }
        Handle h;
        if (!DirectoryHandle(path, &h)) {
            return false;
        }
        handles_[count_++] = h.value;
        h.value = INVALID_HANDLE_VALUE;
        return true;
    }

    bool HoldRelative(const wchar_t* leaf) {
        if (!count_ || count_ >= lss::kSettingsPathMax) {
            return false;
        }
        HANDLE h = INVALID_HANDLE_VALUE;
        const NTSTATUS result = Relative(
            handles_[count_ - 1u], leaf,
            FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_DIRECTORY_FILE, &h);
        if (result < 0 || !RealDirectory(h)) {
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
            }
            return false;
        }
        handles_[count_++] = h;
        return true;
    }

    HANDLE handles_[lss::kSettingsPathMax];
    unsigned count_;

    ParentGuards(const ParentGuards&) = delete;
    ParentGuards& operator=(const ParentGuards&) = delete;
};

bool MakeFreshChildPath(const wchar_t* root, wchar_t* out, unsigned cap) {
    if (!root || !out || !cap) {
        return false;
    }
    HCRYPTPROV provider = 0;
    BYTE entropy[16] = {};
    if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        return false;
    }
    const BOOL got = CryptGenRandom(provider, sizeof(entropy), entropy);
    CryptReleaseContext(provider, 0);
    if (!got) {
        return false;
    }
    static constexpr wchar_t kDigits[] = L"0123456789ABCDEF";
    wchar_t hex[33] = {};
    for (unsigned i = 0u; i < 16u; ++i) {
        hex[i * 2u] = kDigits[entropy[i] >> 4u];
        hex[i * 2u + 1u] = kDigits[entropy[i] & 15u];
    }
    const int written = std::swprintf(out, cap, L"%ls\\case-%ls", root, hex);
    return written > 0 && static_cast<unsigned>(written) < cap;
}

struct FixtureEnvironment {
    ParentGuards parents;
    Handle fixture;
    wchar_t fixturePath[520];
    bool configured;
    bool initialized;
    bool ready;
    bool kindsOnly;

    FixtureEnvironment()
        : fixturePath{},
          configured(false),
          initialized(false),
          ready(false),
          kindsOnly(false) {}

    static FixtureEnvironment& Instance() {
        static FixtureEnvironment env;
        return env;
    }

    bool ConfigureFromPath(const wchar_t* explicitPath, bool onlyKinds) {
        const wchar_t* const allowed = LSS_CONFIG_TEST_ALLOWED_ROOT;
        if (!ValidFixtureRoot(allowed, explicitPath)) {
            return false;
        }
        const std::size_t len = std::wcslen(explicitPath);
        if (len >= sizeof(fixturePath) / sizeof(fixturePath[0])) {
            return false;
        }
        std::wcscpy(fixturePath, explicitPath);
        kindsOnly = onlyKinds;
        configured = true;
        return true;
    }

    bool EnsureReady() {
        if (initialized) {
            return ready;
        }
        initialized = true;

        const wchar_t* const allowed = LSS_CONFIG_TEST_ALLOWED_ROOT;
        if (!configured) {
            if (!MakeFreshChildPath(allowed, fixturePath, 520u) ||
                !ValidFixtureRoot(allowed, fixturePath)) {
                std::fprintf(stderr, "Failed to derive a fresh child under allowed root.\n");
                return false;
            }
            configured = true;
        }

        g_ntCreate = reinterpret_cast<NtCreateFileFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile")));
        if (!g_ntCreate) {
            std::fprintf(stderr, "NtCreateFile unavailable.\n");
            return false;
        }

        if (!parents.Acquire(allowed)) {
            std::fprintf(stderr, "Unsafe or inaccessible workspace ancestry.\n");
            return false;
        }

        const wchar_t* const leaf = fixturePath + std::wcslen(allowed) + 1u;
        if (Relative(parents.Work(), leaf,
                     FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                     FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_CREATE, FILE_DIRECTORY_FILE,
                     &fixture.value) < 0 ||
            !RealDirectory(fixture.value) ||
            Relative(fixture.value, L"fixture.guard",
                     GENERIC_READ | GENERIC_WRITE | DELETE,
                     FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_CREATE, FILE_NON_DIRECTORY_FILE,
                     &fixture.guard) < 0) {
            std::fprintf(stderr, "Fresh fixture root or guard creation failed.\n");
            return false;
        }

        g_fixtureHandle = fixture.value;
        ready = true;
        return true;
    }

private:
    FixtureEnvironment(const FixtureEnvironment&) = delete;
    FixtureEnvironment& operator=(const FixtureEnvironment&) = delete;
};

bool CreateCase(const wchar_t* fixture, const wchar_t* name, wchar_t* path,
                unsigned cap, Handle* custody) {
    if (!custody || !Join(path, cap, fixture, name) ||
        Relative(g_fixtureHandle, name,
                 FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                 FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_CREATE, FILE_DIRECTORY_FILE,
                 &custody->value) < 0 ||
        !RealDirectory(custody->value)) {
        return false;
    }
    // A held, non-delete-shared child makes this case nonempty before any
    // pathname-based test write, so an in-place mount-point change fails.
    return Relative(custody->value, L"fixture.guard",
                    GENERIC_READ | GENERIC_WRITE | DELETE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_CREATE, FILE_NON_DIRECTORY_FILE,
                    &custody->guard) >= 0;
}

bool ReopenCase(const wchar_t* name, Handle* custody) {
    if (!custody ||
        Relative(g_fixtureHandle, name,
                 FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                 FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_DIRECTORY_FILE,
                 &custody->value) < 0 ||
        !RealDirectory(custody->value)) {
        return false;
    }
    return Relative(custody->value, L"fixture.guard",
                    GENERIC_READ | GENERIC_WRITE | DELETE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_NON_DIRECTORY_FILE,
                    &custody->guard) >= 0;
}

bool NewFile(const wchar_t* path, const char* text, Handle* kept = nullptr) {
    Handle local;
    Handle* file = kept ? kept : &local;
    if (file->value != INVALID_HANDLE_VALUE) {
        return false;
    }
    file->value = CreateFileW(path, GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                              nullptr);
    if (file->value == INVALID_HANDLE_VALUE) {
        return false;
    }
    const DWORD size = static_cast<DWORD>(std::strlen(text));
    DWORD wrote = 0u;
    return WriteFile(file->value, text, size, &wrote, nullptr) &&
           wrote == size && FlushFileBuffers(file->value);
}

bool ReadHandle(HANDLE file, char* out, DWORD cap) {
    LARGE_INTEGER zero = {};
    DWORD got = 0u;
    if (file == INVALID_HANDLE_VALUE || cap < 2u ||
        !SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) ||
        !ReadFile(file, out, cap - 1u, &got, nullptr) || got >= cap - 1u) {
        return false;
    }
    out[got] = '\0';
    return true;
}

bool ReadText(const wchar_t* path, char* out, DWORD cap) {
    Handle file;
    file.value = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION info = {};
    return file.value != INVALID_HANDLE_VALUE &&
           GetFileInformationByHandle(file.value, &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           ReadHandle(file.value, out, cap);
}

bool Missing(const wchar_t* path) {
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES &&
           GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool Exists(const wchar_t* path) {
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

bool RenameHeld(HANDLE file, const wchar_t* path) {
    struct Payload {
        FILE_RENAME_INFO info;
        wchar_t extra[lss::kSettingsPathMax];
    } data = {};
    const unsigned n = static_cast<unsigned>(std::wcslen(path));
    if (n >= lss::kSettingsPathMax) {
        return false;
    }
    data.info.ReplaceIfExists = FALSE;
    data.info.FileNameLength = n * sizeof(wchar_t);
    const std::size_t offset = offsetof(FILE_RENAME_INFO, FileName);
    std::memcpy(reinterpret_cast<unsigned char*>(&data) + offset, path,
                (n + 1u) * sizeof(wchar_t));
    return SetFileInformationByHandle(
               file, FileRenameInfo, &data,
               static_cast<DWORD>(offset + (n + 1u) * sizeof(wchar_t))) != 0;
}

enum HookMode {
    HOOK_NONE,
    HOOK_PARENT,
    HOOK_FILE,
    HOOK_GAP_FOREIGN,
    HOOK_GAP_STOP,
    HOOK_FAIL_PUBLISHED,
    HOOK_ROLLBACK_FOREIGN,
    HOOK_NEW_FOREIGN,
    HOOK_REPARSE_EMPTY,
    HOOK_REPARSE_GUARDED,
    HOOK_REPARSE_LEAF
};

HookMode g_hookMode = HOOK_NONE;
bool g_hookSeen = false;
bool g_hookChecksPassed = true;
char g_hookFailureReason[256] = {};
wchar_t g_hookCase[520] = {};
wchar_t g_hookMoved[520] = {};
wchar_t g_hookTarget[520] = {};
wchar_t g_hookForeignName[520] = {};
wchar_t g_hookMountTarget[520] = {};
HANDLE g_hookSource = INVALID_HANDLE_VALUE;
bool g_hookMountSet = false;
DWORD g_hookMountError = 0u;
Handle g_foreignFile;

constexpr char kForeign[] = "independent destination bytes\n";
constexpr char kSeed[] = "[lss]\nversion=1\n[lobby]\nglobal_mode=SOLO\n[ai]\nai1.level=7\n";
constexpr char kSeedJournal[] =
    "old_sha256=0BFE575B8E87E06D8E728A2A597E73B0F89D453EC45F8DD4F3E21D1CFA654382\n";

bool RecordHookCheck(bool ok, const char* reason) {
    if (!ok && g_hookChecksPassed) {
        g_hookChecksPassed = false;
        std::snprintf(g_hookFailureReason, sizeof(g_hookFailureReason), "%s", reason);
    }
    return ok;
}

void SetHook(HookMode mode, const wchar_t* dir, const wchar_t* target) {
    g_hookMode = mode;
    g_hookSeen = false;
    g_hookChecksPassed = true;
    g_hookFailureReason[0] = '\0';
    g_foreignFile.Close();
    std::wcscpy(g_hookCase, dir);
    std::wcscpy(g_hookTarget, target);
    std::swprintf(g_hookMoved, 520, L"%ls-moved", dir);
    std::swprintf(g_hookForeignName, 520, L"%ls-foreign", target);
}

void SetReparseHook(HookMode mode, const wchar_t* dir, const wchar_t* path,
                    const wchar_t* target, HANDLE source) {
    SetHook(mode, dir, path);
    std::wcscpy(g_hookMountTarget, target);
    g_hookSource = source;
    g_hookMountSet = false;
    g_hookMountError = 0u;
}

struct NativeTrace {
    unsigned calls;
    unsigned wrong;
};

lss::SettingsValidation ValidateFirstCustom(void* context, unsigned hero, unsigned level,
                                            const lss::HeroGear&) {
    NativeTrace* trace = static_cast<NativeTrace*>(context);
    ++trace->calls;
    if (hero != 0u || level != 7u) {
        ++trace->wrong;
    }
    return lss::CONFIG_VALID;
}

lss::SettingsValidation ValidateAnyGear(void*, unsigned, unsigned, const lss::HeroGear&) {
    return lss::CONFIG_VALID;
}

lss::SettingsValidation ValidateHostGear(void*, unsigned, unsigned level, const lss::HeroGear&) {
    return level == 19u ? lss::CONFIG_REJECTED : lss::CONFIG_VALID;
}

lss::SettingsValidation ValidateAnyPaint(void*, unsigned, const lss::HeroPaint&) {
    return lss::CONFIG_VALID;
}

struct KindStore {
    lss::ConfigurationService* service;
    lss::NativeSettingsValidation native;
    unsigned copies;
    unsigned commits;
};

bool KindCopy(void* raw, lss::LastStandSettings* value, unsigned* revision) {
    KindStore& store = *static_cast<KindStore*>(raw);
    ++store.copies;
    const lss::SettingsStatus state = store.service->status();
    lss::SettingsReport report = {};
    if ((state == lss::CONFIG_OK || state == lss::CONFIG_ABSENT) &&
        store.service->RevalidatePending(&store.native, &report) != lss::CONFIG_OK) {
        return false;
    }
    lss::LastStandSettingsOrigins origins = {};
    if (!store.service->CopySnapshotWithOrigins(value, &origins, revision)) {
        if (state == lss::CONFIG_OK) {
            return false;
        }
        *value = store.service->snapshot();
        *revision = store.service->revision();
    }
    return true;
}

bool KindCommit(void* raw, const lss::LastStandSettings& value, unsigned revision, const char** why) {
    KindStore& store = *static_cast<KindStore*>(raw);
    ++store.commits;
    lss::SettingsReport report = {};
    const lss::SettingsStatus result = store.service->Commit(value, revision, &report);
    if (result == lss::CONFIG_OK) {
        return true;
    }
    if (why) {
        *why = "configuration_refused";
    }
    return false;
}

lss::ui::CompanionKindPersistenceResult ObserveKind(
    lss::ui::CompanionKindPersistence& binding, unsigned form,
    const unsigned items[2], bool enabled, KindStore& store) {
    const lss::ui::CompanionKindPersistencePorts ports = {&store, KindCopy, KindCommit};
    const char* why = nullptr;
#if defined(LSS_COMPANION_KIND_MODELED_NO_WRITE)
    // Negative control: suppress writes to model a missing poll binding,
    // without compiling or executing a different interface.
    (void)enabled;
    return binding.Observe(form, items, false, ports, &why);
#else
    return binding.Observe(form, items, enabled, ports, &why);
#endif
}

bool SetMount(HANDLE source, const wchar_t* target, DWORD* error) {
    struct MountPoint {
        DWORD tag;
        WORD dataLength;
        WORD reserved;
        WORD substituteOffset;
        WORD substituteLength;
        WORD printOffset;
        WORD printLength;
        wchar_t names[2 * lss::kSettingsPathMax + 8];
    } data = {};
    const int count = std::swprintf(
        data.names, sizeof(data.names) / sizeof(data.names[0]), L"\\??\\%ls", target);
    if (count < 0) {
        *error = ERROR_BUFFER_OVERFLOW;
        return false;
    }
    const unsigned substitute = static_cast<unsigned>(count);
    const unsigned print = static_cast<unsigned>(std::wcslen(target));
    if (substitute + 1u + print + 1u > sizeof(data.names) / sizeof(data.names[0])) {
        *error = ERROR_BUFFER_OVERFLOW;
        return false;
    }
    std::memcpy(data.names + substitute + 1u, target, (print + 1u) * sizeof(wchar_t));
    data.tag = IO_REPARSE_TAG_MOUNT_POINT;
    data.substituteLength = static_cast<WORD>(substitute * sizeof(wchar_t));
    data.printOffset = static_cast<WORD>((substitute + 1u) * sizeof(wchar_t));
    data.printLength = static_cast<WORD>(print * sizeof(wchar_t));
    data.dataLength = static_cast<WORD>(8u + (substitute + 1u + print + 1u) * sizeof(wchar_t));
    DWORD returned = 0u;
    const bool ok = DeviceIoControl(
        source, FSCTL_SET_REPARSE_POINT, &data, 8u + data.dataLength, nullptr, 0, &returned, nullptr) != 0;
    *error = ok ? ERROR_SUCCESS : GetLastError();
    return ok;
}

bool MakeJunction(const wchar_t* junction, const wchar_t* target) {
    const wchar_t* slash = std::wcsrchr(junction, L'\\');
    if (!slash || !slash[1]) {
        return false;
    }
    Handle h;
    if (Relative(g_fixtureHandle, slash + 1, FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES, 0,
                 FILE_CREATE, FILE_DIRECTORY_FILE, &h.value) < 0 ||
        !RealDirectory(h.value)) {
        return false;
    }
    DWORD error = 0u;
    return SetMount(h.value, target, &error);
}

bool SameObject(HANDLE a, HANDLE b) {
    BY_HANDLE_FILE_INFORMATION x = {};
    BY_HANDLE_FILE_INFORMATION y = {};
    return GetFileInformationByHandle(a, &x) && GetFileInformationByHandle(b, &y) &&
           x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh &&
           x.nFileIndexLow == y.nFileIndexLow;
}

bool NoTargetArtifacts(const wchar_t* target) {
    wchar_t path[520] = {};
    wchar_t journal[550] = {};
    wchar_t temp[550] = {};
    wchar_t backup[550] = {};
    if (!Join(path, 520, target, L"LSS.ini")) {
        return false;
    }
    std::swprintf(journal, 550, L"%ls.lss-journal", path);
    std::swprintf(temp, 550, L"%ls.lss-tmp", path);
    std::swprintf(backup, 550, L"%ls.lss-backup", path);
    return Missing(path) && Missing(journal) && Missing(temp) && Missing(backup);
}

bool ProjectHostGear(lss::final_stand::FinalStandHostProfile& row) {
    constexpr char nativeWeapon[] = "wargear/executioner";
    constexpr char starter[] = "wargear/starter_pistol";
    constexpr char armour[] = "wargear/armour";
    const char* current = row.hasGear ? row.desiredGear[5] : nativeWeapon;
    if (!std::strcmp(current, nativeWeapon) && row.level < 19u) {
        std::strcpy(row.desiredGear[5], starter);
    } else if (!row.hasGear) {
        std::strcpy(row.desiredGear[5], nativeWeapon);
    }
    if (!row.hasGear) {
        std::strcpy(row.desiredGear[3], armour);
    }
    row.hasGear = true;
    return true;
}

class ConfigPersistenceTest : public ::testing::Test {
public:
    static void SetUpTestSuite() {
        ASSERT_TRUE(FixtureEnvironment::Instance().EnsureReady());
    }

    void SetUp() override {
        ASSERT_TRUE(FixtureEnvironment::Instance().EnsureReady());
    }

protected:
    static const wchar_t* FixtureRoot() {
        return FixtureEnvironment::Instance().fixturePath;
    }
};

void RunCompanionKindPersistence(const wchar_t* fixture) {
    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(fixture, L"companion-kinds-\u00C9\u793E-100%", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));

    const char* seed =
        "[lss]\nversion=1\n[lobby]\nglobal_mode=AI\n[ai]\n"
        "ai1.kind=HUMAN\nai1.level=11\nai1.profile.tacmarine.level=12\n"
        "ai1.profile.tacmarine.wargear=none\nai1.profile.farseer.paint_race=4\n"
        "ai2.kind=AI_RANDOM\nai2.level=20\n";
    ASSERT_TRUE(NewFile(path, seed));
    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));

    const lss::NativeSettingsValidation native = {nullptr, ValidateAnyGear, ValidateAnyPaint};
    lss::ConfigurationService service(p, &native);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_OK);

    KindStore store = {&service, native, 0u, 0u};
    lss::ui::CompanionKindPersistence binding;
    unsigned items[2] = {1u, 1u};
    char text[8192] = {};
    const unsigned initialRevision = service.revision();

    allure::step("Verify initial HUMAN fallback and guard invalid selector states", [&]() {
        CheckEq("Runtime HUMAN defaults saved lobby kind to AI_RANDOM",
                static_cast<unsigned>(service.snapshot().companions[0].kind),
                static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
        CheckEq("Companion 1 level 11 preserved", service.snapshot().companions[0].level, 11u);
        CheckEq("Companion 1 Captain profile level 12 preserved",
                service.snapshot().companions[0].hero_loadouts[2].level, 12u);

        auto invalid = service.snapshot();
        invalid.companions[1].kind = LSS_SLOT_HUMAN;
        CheckEq("Commit rejects LSS_SLOT_HUMAN with CONFIG_INVALID_UPDATE",
                static_cast<unsigned>(service.Commit(invalid, initialRevision, &report)),
                static_cast<unsigned>(lss::CONFIG_INVALID_UPDATE));
        CheckTrue("On-disk INI remains unchanged after HUMAN commit rejection",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, seed) == 0);

        CheckEq("Unarmed control returns Unarmed",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Unarmed));
        CheckEq("Unarmed poll triggers 0 copies", store.copies, 0u);
        CheckEq("Unarmed poll triggers 0 commits", store.commits, 0u);

        binding.Arm(71u, 0u, 1u);
        binding.Arm(71u, 1u, 1u);
        CheckEq("Armed unchanged poll returns Unchanged",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Unchanged));
        CheckEq("Unchanged poll does not advance revision", service.revision(), initialRevision);
        CheckTrue("Unchanged poll leaves disk INI intact",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, seed) == 0);

        items[0] = 0xFFFFFFFFu;
        CheckEq("Unreadable selector 0xFFFFFFFF returns Invalid",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Invalid));

        items[0] = 3u;
        items[1] = 3u;
        CheckEq("Duplicate EMPTY returns Invalid without committing",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Invalid));
        CheckEq("Duplicate EMPTY triggers 0 copies", store.copies, 0u);
        CheckEq("Duplicate EMPTY triggers 0 commits", store.commits, 0u);

        items[0] = 1u;
        items[1] = 2u;
        CheckEq("Disabled persistence returns Disabled",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, false, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Disabled));
        CheckEq("Disabled persistence triggers 0 commits", store.commits, 0u);

        items[1] = 1u;
        CheckEq("Returning to saved choice returns Unchanged",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Unchanged));
        CheckEq("Return to saved choice triggers 0 commits", store.commits, 0u);
    });

    allure::step("Persist and reload all 4 slot kinds across both companion seats", [&]() {
        const unsigned choices[4] = {2u, 3u, 4u, 1u};
        const LssSlotKindV1 kinds[4] = {
            LSS_SLOT_AI_CUSTOM, LSS_SLOT_EMPTY, LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM
        };
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            for (unsigned i = 0u; i < 4u; ++i) {
                items[slot] = choices[i];
                const unsigned before = store.commits;
                ASSERT_EQ(ObserveKind(binding, 71u, items, true, store),
                          lss::ui::CompanionKindPersistenceResult::Saved);
                CheckEq("Explicit selector change commits once", store.commits, before + 1u);

                lss::ConfigurationService reloaded(p, &native);
                lss::LastStandSettings value = {};
                lss::LastStandSettingsOrigins origins = {};
                unsigned revision = 0u;
                ASSERT_EQ(reloaded.Load(&report), lss::CONFIG_OK);
                ASSERT_TRUE(reloaded.CopySnapshotWithOrigins(&value, &origins, &revision));

                CheckEq("Game mode stays LSS_MODE_AI",
                        static_cast<unsigned>(value.game_mode),
                        static_cast<unsigned>(LSS_MODE_AI));
                CheckEq("Target slot kind persisted",
                        static_cast<unsigned>(value.companions[slot].kind),
                        static_cast<unsigned>(kinds[i]));
                CheckEq("Other slot kind remains AI_RANDOM",
                        static_cast<unsigned>(value.companions[1u - slot].kind),
                        static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
                CheckEq("Slot 1 level 11 preserved", value.companions[0].level, 11u);
                CheckEq("Slot 2 level 20 preserved", value.companions[1].level, 20u);
                CheckTrue("Slot 1 Captain loadout preserved",
                          value.companions[0].hero_loadouts[2].has_loadout);
                CheckEq("Slot 1 Captain loadout level 12 preserved",
                        value.companions[0].hero_loadouts[2].level, 12u);
                CheckEq("Slot 1 Farseer invalid paint quarantine preserved",
                        static_cast<unsigned>(origins.companions[0].hero_profiles[0].paint),
                        static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
                CheckFalse("Slot 2 does not invent hero", value.companions[1].has_hero);
                CheckFalse("Slot 2 does not invent gear", value.companions[1].selected_gear.present);
                CheckEq("Slot 2 Farseer loadout stays ABSENT",
                        static_cast<unsigned>(origins.companions[1].hero_profiles[0].loadout),
                        static_cast<unsigned>(lss::CONFIG_ORIGIN_ABSENT));

                const unsigned copies = store.copies;
                const unsigned committedRevision = service.revision();
                CheckEq("Subsequent unchanged poll returns Unchanged",
                        static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                        static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Unchanged));
                CheckEq("Unchanged poll does not copy snapshot", store.copies, copies);
                CheckEq("Unchanged poll does not advance revision",
                        service.revision(), committedRevision);
            }
        }
    });

    allure::step("Persist paired slot deltas (CUSTOM+EMPTY, OPEN+EMPTY, OPEN+OPEN) and Reset", [&]() {
        items[0] = 2u;
        items[1] = 3u;
        const unsigned beforePair = store.commits;
        ASSERT_EQ(ObserveKind(binding, 71u, items, true, store),
                  lss::ui::CompanionKindPersistenceResult::Saved);
        CheckEq("Two-slot delta publishes as a single commit", store.commits, beforePair + 1u);
        ASSERT_TRUE(ReadText(path, text, sizeof(text)));
        CheckTrue("INI contains ai1.kind=AI_CUSTOM", std::strstr(text, "ai1.kind=AI_CUSTOM") != nullptr);
        CheckTrue("INI contains ai2.kind=EMPTY", std::strstr(text, "ai2.kind=EMPTY") != nullptr);
        CheckFalse("INI invents no ai2.profile", std::strstr(text, "ai2.profile.") != nullptr);
        CheckFalse("INI invents no ai2.hero", std::strstr(text, "ai2.hero=") != nullptr);

        for (unsigned openSlot = 0u; openSlot < 2u; ++openSlot) {
            items[openSlot] = 4u;
            items[1u - openSlot] = 3u;
            const unsigned before = store.commits;
            ASSERT_EQ(ObserveKind(binding, 71u, items, true, store),
                      lss::ui::CompanionKindPersistenceResult::Saved);
            CheckEq("OPEN + EMPTY commits once", store.commits, before + 1u);

            lss::ConfigurationService reloaded(p, &native);
            lss::LastStandSettings value = {};
            lss::LastStandSettingsOrigins origins = {};
            unsigned revision = 0u;
            ASSERT_EQ(reloaded.Load(&report), lss::CONFIG_OK);
            ASSERT_TRUE(reloaded.CopySnapshotWithOrigins(&value, &origins, &revision));
            CheckEq("OPEN slot persisted",
                    static_cast<unsigned>(value.companions[openSlot].kind),
                    static_cast<unsigned>(LSS_SLOT_OPEN));
            CheckEq("EMPTY slot persisted",
                    static_cast<unsigned>(value.companions[1u - openSlot].kind),
                    static_cast<unsigned>(LSS_SLOT_EMPTY));
            CheckEq("Slot 1 level preserved", value.companions[0].level, 11u);
            CheckEq("Slot 2 level preserved", value.companions[1].level, 20u);
        }

        items[0] = 4u;
        items[1] = 4u;
        const unsigned beforeDualOpen = store.commits;
        ASSERT_EQ(ObserveKind(binding, 71u, items, true, store),
                  lss::ui::CompanionKindPersistenceResult::Saved);
        CheckEq("OPEN + OPEN commits once", store.commits, beforeDualOpen + 1u);
        {
            lss::ConfigurationService reloaded(p, &native);
            lss::LastStandSettings value = {};
            lss::LastStandSettingsOrigins origins = {};
            unsigned revision = 0u;
            ASSERT_EQ(reloaded.Load(&report), lss::CONFIG_OK);
            ASSERT_TRUE(reloaded.CopySnapshotWithOrigins(&value, &origins, &revision));
            CheckEq("Slot 1 OPEN persisted",
                    static_cast<unsigned>(value.companions[0].kind),
                    static_cast<unsigned>(LSS_SLOT_OPEN));
            CheckEq("Slot 2 OPEN persisted",
                    static_cast<unsigned>(value.companions[1].kind),
                    static_cast<unsigned>(LSS_SLOT_OPEN));
        }

        const unsigned beforeReset = store.commits;
        binding.Reset(0u);
        items[0] = 1u;
        CheckEq("Reset disarms control",
                static_cast<unsigned>(ObserveKind(binding, 71u, items, true, store)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Unarmed));
        CheckEq("Disarmed control after Reset performs 0 commits", store.commits, beforeReset);
    });

    allure::step("Verify future-schema INI refuses selector write without retrying every poll", [&]() {
        wchar_t futureDir[520] = {};
        wchar_t futurePath[520] = {};
        Handle futureCustody;
        ASSERT_TRUE(CreateCase(fixture, L"companion-kinds-future", futureDir, 520, &futureCustody));
        ASSERT_TRUE(Join(futurePath, 520, futureDir, L"LSS.ini"));

        const char* future = "[lss]\nversion=2\n[ai]\nai1.kind=AI_RANDOM\n";
        ASSERT_TRUE(NewFile(futurePath, future));
        ASSERT_TRUE(Utf8(futurePath, p, sizeof(p)));

        lss::ConfigurationService futureService(p, &native);
        ASSERT_EQ(futureService.Load(&report), lss::CONFIG_FUTURE_VERSION);

        KindStore futureStore = {&futureService, native, 0u, 0u};
        lss::ui::CompanionKindPersistence futureBinding;
        futureBinding.Arm(72u, 0u, 1u);
        futureBinding.Arm(72u, 1u, 1u);
        items[0] = 1u;
        items[1] = 2u;

        CheckEq("Future schema returns Refused on first changed poll",
                static_cast<unsigned>(ObserveKind(futureBinding, 72u, items, true, futureStore)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Refused));
        CheckEq("Future schema attempts commit once", futureStore.commits, 1u);
        CheckTrue("Future schema file bytes stay unmodified",
                  ReadText(futurePath, text, sizeof(text)) && std::strcmp(text, future) == 0);
        CheckEq("Subsequent identical poll returns Unchanged without retrying commit",
                static_cast<unsigned>(ObserveKind(futureBinding, 72u, items, true, futureStore)),
                static_cast<unsigned>(lss::ui::CompanionKindPersistenceResult::Unchanged));
        CheckEq("Future schema commit count stays 1", futureStore.commits, 1u);
    });
}

void RunFinalStandSlotKinds(const wchar_t* fixture) {
    namespace fs = lss::final_stand;
    using Status = fs::FinalStandSettingsStatus;

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(fixture, L"fs-\u00C9\u793E-100%", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSSFS.ini"));

    const char* seed =
        "[lssfs]\nversion=3\n[lobby]\nmode=AI\n"
        "[companion.1]\nkind=EMPTY\nlevel=8\n"
        "[companion.2]\nkind=EMPTY\nlevel=13\nhero=sbps/farseer\n"
        "[companion.2.loadout.1]\nhero=sbps/farseer\nlevel=10\n"
        "paint_race=4\npaint_ordinal=3\npaint_def=7\n"
        "[host.1]\nmode=SOLO\nhero=sbps/captain\nlevel=6\n"
        "[host.2]\nmode=AI\nhero=sbps/captain\nlevel=12\n";
    ASSERT_TRUE(NewFile(path, seed));

    fs::FinalStandSettings settings = {};
    allure::step("Load Final Stand settings and normalize persisted EMPTY+EMPTY pair", [&]() {
        ASSERT_EQ(fs::LoadFinalStandSettings(path, &settings), Status::Ok);
        CheckEq("Mode loaded as LSS_MODE_AI",
                static_cast<unsigned>(settings.mode), static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("Companion 1 remains LSS_SLOT_EMPTY",
                static_cast<unsigned>(settings.companions[0].kind),
                static_cast<unsigned>(LSS_SLOT_EMPTY));
        CheckEq("Companion 2 recovers to LSS_SLOT_AI_RANDOM",
                static_cast<unsigned>(settings.companions[1].kind),
                static_cast<unsigned>(LSS_SLOT_AI_RANDOM));

        settings.companions[1].kind = LSS_SLOT_EMPTY;
        char text[2048] = {};
        CheckEq("SaveFinalStandSettings rejects duplicate EMPTY edit",
                static_cast<unsigned>(fs::SaveFinalStandSettings(path, settings)),
                static_cast<unsigned>(Status::InvalidArgument));
        CheckTrue("On-disk LSSFS.ini stays unchanged after InvalidArgument",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, seed) == 0);
    });

    allure::step("Upgrade Final Stand slots to OPEN+OPEN and verify reload", [&]() {
        settings.companions[0].kind = LSS_SLOT_OPEN;
        settings.companions[1].kind = LSS_SLOT_OPEN;
        ASSERT_EQ(fs::SaveFinalStandSettings(path, settings), Status::Ok);
        ASSERT_EQ(fs::LoadFinalStandSettings(path, &settings), Status::Ok);

        const auto* solo = fs::FindFinalStandHostProfile(settings, LSS_MODE_SOLO, "sbps/captain");
        const auto* ai = fs::FindFinalStandHostProfile(settings, LSS_MODE_AI, "sbps/captain");
        const auto* companion = fs::FindFinalStandCompanionLoadout(settings, 1u);

        CheckEq("Mode remains LSS_MODE_AI",
                static_cast<unsigned>(settings.mode), static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("Slot 1 persisted as LSS_SLOT_OPEN",
                static_cast<unsigned>(settings.companions[0].kind),
                static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("Slot 2 persisted as LSS_SLOT_OPEN",
                static_cast<unsigned>(settings.companions[1].kind),
                static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("Slot 1 level 8 preserved", settings.companions[0].level, 8u);
        CheckEq("Slot 2 level 13 preserved", settings.companions[1].level, 13u);
        ASSERT_TRUE(solo != nullptr);
        CheckEq("SOLO Captain host level 6 preserved", solo->level, 6u);
        ASSERT_TRUE(ai != nullptr);
        CheckEq("AI Captain host level 12 preserved", ai->level, 12u);
        ASSERT_TRUE(companion != nullptr);
        CheckEq("Companion 2 hero preserved",
                std::string(companion->hero), std::string("sbps/farseer"));
        CheckEq("Companion 2 loadout level 10 preserved", companion->level, 10u);
        CheckTrue("Companion 2 paint present", companion->paint.present);
        CheckEq("Companion 2 paint race 4 preserved", companion->paint.race, 4u);
        CheckEq("Companion 2 paint ordinal 3 preserved", companion->paint.ordinal, 3u);
        CheckEq("Companion 2 paint definition 7 preserved", companion->paint.definition, 7u);
    });

    allure::step("Verify locked read prevents overwriting profiles from fallback defaults", [&]() {
        char text[2048] = {};
        ASSERT_TRUE(ReadText(path, text, sizeof(text)));
        Handle lock;
        lock.value = CreateFileW(path, GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        ASSERT_NE(lock.value, INVALID_HANDLE_VALUE);
        const Status lockedStatus = fs::LoadFinalStandSettings(path, &settings);
        lock.Close();

        settings.mode = LSS_MODE_SOLO;
        const Status saveAfterLock = fs::SaveFinalStandSettings(path, settings);
        char after[2048] = {};

        CheckEq("Exclusive lock causes LoadFinalStandSettings to return IoFailed",
                static_cast<unsigned>(lockedStatus), static_cast<unsigned>(Status::IoFailed));
        CheckNe("Save from unreadable fallback defaults is refused",
                static_cast<unsigned>(saveAfterLock), static_cast<unsigned>(Status::Ok));
        CheckTrue("Existing LSSFS.ini bytes remain intact after locked read refusal",
                  ReadText(path, after, sizeof(after)) && std::strcmp(text, after) == 0);

        ASSERT_EQ(fs::LoadFinalStandSettings(path, &settings), Status::Ok);
        settings.mode = LSS_MODE_SOLO;
        ASSERT_EQ(fs::SaveFinalStandSettings(path, settings), Status::Ok);
        ASSERT_EQ(fs::LoadFinalStandSettings(path, &settings), Status::Ok);
        CheckEq("Retried edit persists mode LSS_MODE_SOLO",
                static_cast<unsigned>(settings.mode), static_cast<unsigned>(LSS_MODE_SOLO));
        CheckTrue("Retried edit preserves AI Captain host profile",
                  fs::FindFinalStandHostProfile(settings, LSS_MODE_AI, "sbps/captain") != nullptr);
        CheckTrue("Retried edit preserves Companion 2 Farseer loadout",
                  fs::FindFinalStandCompanionLoadout(settings, 1u) != nullptr);
    });
}

TEST(ConfigPersistenceFixtureSecurityTest, RejectsUnsafeFixtureRootPaths) {
    allure::test()
        .name("Fixture root validator accepts direct children and rejects traversal, relative, device, and foreign paths")
        .description(
            "To guarantee on-disk persistence tests never write outside the authorized build workspace directory, the fixture root validator enforces strict drive-absolute direct-child checks.\n\n"
            "This test verifies that:\n\n"
            "1. a clean direct child under `LSS_CONFIG_TEST_ALLOWED_ROOT` is accepted;\n"
            "2. dot-dot traversal, relative paths, `\\\\?\\` device paths, foreign drive paths, nested grandchildren, and the bare root itself are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_CONFIG_TEST_ALLOWED_ROOT` — compile-time authorized workspace root path.\n"
            "2. `ValidFixtureRoot` — path validator verifying direct single-segment child ancestry.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Workspace fixture path confinement")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    const wchar_t* const allowed = LSS_CONFIG_TEST_ALLOWED_ROOT;
    wchar_t validChild[520] = {};
    wchar_t traversal[520] = {};
    wchar_t nested[520] = {};
    wchar_t foreign[] = L"C:\\work\\outside";
    if (allowed[0] == L'C' || allowed[0] == L'c') {
        foreign[0] = L'D';
    }

    ASSERT_TRUE(Join(validChild, 520, allowed, L"case-00000000000000000000000000000000"));
    ASSERT_GT(std::swprintf(traversal, 520, L"%ls\\..\\outside", allowed), 0);
    ASSERT_GT(std::swprintf(nested, 520, L"%ls\\child\\grandchild", allowed), 0);

    allure::step("Evaluate ValidFixtureRoot across valid and unsafe candidate paths", [&]() {
        const bool acceptDirect = ValidFixtureRoot(allowed, validChild);
        const bool rejectTraversal = !ValidFixtureRoot(allowed, traversal);
        const bool rejectRelative = !ValidFixtureRoot(allowed, L"relative\\work\\outside");
        const bool rejectDevice = !ValidFixtureRoot(allowed, L"\\\\?\\C:\\work\\outside");
        const bool rejectForeign = !ValidFixtureRoot(allowed, foreign);
        const bool rejectRootItself = !ValidFixtureRoot(allowed, allowed);
        const bool rejectNested = !ValidFixtureRoot(allowed, nested);

        std::ostringstream json;
        json << "{\n"
             << "  \"direct_child_accepted\": " << (acceptDirect ? "true" : "false") << ",\n"
             << "  \"traversal_rejected\": " << (rejectTraversal ? "true" : "false") << ",\n"
             << "  \"relative_rejected\": " << (rejectRelative ? "true" : "false") << ",\n"
             << "  \"device_path_rejected\": " << (rejectDevice ? "true" : "false") << ",\n"
             << "  \"foreign_drive_rejected\": " << (rejectForeign ? "true" : "false") << ",\n"
             << "  \"bare_root_rejected\": " << (rejectRootItself ? "true" : "false") << ",\n"
             << "  \"nested_grandchild_rejected\": " << (rejectNested ? "true" : "false") << "\n"
             << "}";
        AttachJson("Fixture root path confinement checks", json.str());

        allure::step("Verify all path confinement assertions", [&]() {
            CheckTrue("Direct child under allowed root is accepted", acceptDirect);
            CheckTrue("Dot-dot traversal path is rejected", rejectTraversal);
            CheckTrue("Relative path is rejected", rejectRelative);
            CheckTrue("Win32 device namespace path is rejected", rejectDevice);
            CheckTrue("Foreign drive path is rejected", rejectForeign);
            CheckTrue("Allowed root without child leaf is rejected", rejectRootItself);
            CheckTrue("Nested grandchild path is rejected", rejectNested);
        });
    });
}

TEST_F(ConfigPersistenceTest, FinalStandHostLevelAndGearPersistence) {
    allure::test()
        .name("Final Stand host level changes save and reload worn pistol and armour across unlock boundaries")
        .description(
            "In Final Stand mode, changing a host hero's level across wargear unlock thresholds updates ineligible gear while preserving worn compatible gear on disk.\n\n"
            "This test verifies that:\n\n"
            "1. a level-only Farseer row (`level=5`) loads cleanly and projects starter pistol + armour across `20 -> 6 -> 20` save/reload cycles;\n"
            "2. equipping the level-19 `executioner` weapon retains it at level 19 and replaces it with `starter_pistol` when lowered to level 18.\n\n"
            "**Technical terms:**\n\n"
            "1. `LoadFinalStandSettings` / `SaveFinalStandSettings` — INI persistence API for `LSSFS.ini`.\n"
            "2. `ChangeHostLevel` — host progression transition mutating `desiredGear` against unlock requirements.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Final Stand host level and equipment persistence")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    namespace fs = lss::final_stand;
    using Status = fs::FinalStandSettingsStatus;

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"fs-host-level", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSSFS.ini"));

    const char seed[] =
        "[lssfs]\nversion=3\n[lobby]\nmode=SOLO\n"
        "[host.1]\nmode=SOLO\nhero=sbps/farseer\nlevel=5\n";
    ASSERT_TRUE(NewFile(path, seed));

    fs::FinalStandSettings settings = {};
    ASSERT_EQ(fs::LoadFinalStandSettings(path, &settings), Status::Ok);

    constexpr char hero[] = "sbps/farseer";
    constexpr char nativeWeapon[] = "wargear/executioner";
    constexpr char starter[] = "wargear/starter_pistol";
    constexpr char armour[] = "wargear/armour";

    const auto* saved = fs::FindFinalStandHostProfile(settings, LSS_MODE_SOLO, hero);
    ASSERT_TRUE(saved != nullptr);
    CheckEq("Farseer starts at level 5", saved->level, 5u);
    CheckFalse("Farseer starts without gear override", saved->hasGear);

    allure::step("Cycle host level 20 -> 6 -> 20 across disk saves", [&]() {
        constexpr unsigned levels[] = {20u, 6u, 20u};
        for (const unsigned target : levels) {
            auto draft = *saved;
            ASSERT_TRUE(fs::ChangeHostLevel(draft, target, ProjectHostGear));
            ASSERT_TRUE(fs::StoreFinalStandHostProfile(settings, draft));
            ASSERT_EQ(fs::SaveFinalStandSettings(path, settings), Status::Ok);
            ASSERT_EQ(fs::LoadFinalStandSettings(path, &settings), Status::Ok);

            saved = fs::FindFinalStandHostProfile(settings, LSS_MODE_SOLO, hero);
            ASSERT_TRUE(saved != nullptr);
            CheckEq("Reloaded level matches target", saved->level, target);
            CheckTrue("Reloaded profile hasGear is true", saved->hasGear);
            CheckEq("Worn starter pistol preserved across unlock cycle",
                    std::string(saved->desiredGear[5]), std::string(starter));
            CheckEq("Worn armour preserved across unlock cycle",
                    std::string(saved->desiredGear[3]), std::string(armour));
        }
    });

    allure::step("Verify level-19 equipped weapon stays at 19 and downgrades at 18", [&]() {
        auto equipped = *saved;
        std::strcpy(equipped.desiredGear[5], nativeWeapon);
        ASSERT_TRUE(fs::ChangeHostLevel(equipped, 19u, ProjectHostGear));
        CheckEq("Equipped executioner retained at unlock level 19",
                std::string(equipped.desiredGear[5]), std::string(nativeWeapon));
        ASSERT_TRUE(fs::ChangeHostLevel(equipped, 18u, ProjectHostGear));
        CheckEq("Lowering to level 18 replaces executioner with starter pistol",
                std::string(equipped.desiredGear[5]), std::string(starter));
    });
}

TEST_F(ConfigPersistenceTest, RetentionChoicesAndReinstall) {
    allure::test()
        .name("Uninstall retention keeps settings untouched, delete removes observed file, and reinstall seeds defaults")
        .description(
            "During uninstallation, players can either keep `LSS.ini` or delete the exact observed file; a subsequent reinstall must create fresh default settings cleanly.\n\n"
            "This test verifies that:\n\n"
            "1. loading an existing `LSS.ini` preserves exact on-disk bytes without rewriting;\n"
            "2. `ObserveForRemoval` + `RemoveSettings` deletes the observed file;\n"
            "3. reinstalling into the empty slot sees `CONFIG_ABSENT`, commits defaults, and reloads `LSS_MODE_VANILLA`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ObserveForRemoval` — captures file/parent identity and SHA-256 hash prior to uninstall deletion.\n"
            "2. `RemoveSettings` — deletes `LSS.ini` only if the observed identity and bytes still match.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Uninstall retention and reinstall lifecycle")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"settings-retention", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));
    ASSERT_TRUE(NewFile(path, kSeed));

    char p[520] = {};
    char text[8192] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::SettingsReport report = {};

    allure::step("Load kept settings without modifying disk bytes", [&]() {
        lss::ConfigurationService kept(p);
        ASSERT_EQ(kept.Load(&report), lss::CONFIG_OK);
        CheckEq("Loaded mode is LSS_MODE_SOLO",
                static_cast<unsigned>(kept.snapshot().game_mode),
                static_cast<unsigned>(LSS_MODE_SOLO));
        CheckTrue("On-disk bytes match original seed",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, kSeed) == 0);

        lss::SettingsObservation expected = {};
        ASSERT_EQ(kept.ObserveForRemoval(&expected), lss::CONFIG_OK);
        ASSERT_EQ(kept.RemoveSettings(expected), lss::CONFIG_OK);
        CheckTrue("RemoveSettings deletes observed LSS.ini", Missing(path));
    });

    allure::step("Reinstall defaults after removal and verify reload", [&]() {
        lss::ConfigurationService reinstall(p);
        ASSERT_EQ(reinstall.Load(&report), lss::CONFIG_ABSENT);
        ASSERT_EQ(reinstall.Commit(lss::DefaultLastStandSettings(), reinstall.revision(), &report),
                  lss::CONFIG_OK);

        lss::ConfigurationService reloaded(p);
        ASSERT_EQ(reloaded.Load(&report), lss::CONFIG_OK);
        CheckEq("Freshly installed settings reload as LSS_MODE_VANILLA",
                static_cast<unsigned>(reloaded.snapshot().game_mode),
                static_cast<unsigned>(LSS_MODE_VANILLA));
    });
}

TEST_F(ConfigPersistenceTest, FutureVersionRefusalAndBytePreservation) {
    allure::test()
        .name("Future-version LSS.ini refuses downgrade commits and exposes no trusted origins")
        .description(
            "If a user downgrades the mod or shares an `LSS.ini` from a newer schema version, the configuration service must fail closed without overwriting the file.\n\n"
            "This test verifies that:\n\n"
            "1. `Load` on `version=2` returns `CONFIG_FUTURE_VERSION`;\n"
            "2. `CopySnapshotWithOrigins` returns `false` and leaves caller outputs unchanged;\n"
            "3. `Commit` fails and leaves the on-disk `version=2` bytes untouched.\n\n"
            "**Technical terms:**\n\n"
            "1. `CONFIG_FUTURE_VERSION` — non-writable refusal state for unrecognized newer INI versions.\n"
            "2. `CopySnapshotWithOrigins` — origin-checked accessor returning `false` when no verified snapshot exists.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Future schema protection on disk")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"future", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));

    const char* future = "[lss]\nversion=2\n[ai]\nai1.level=4\n";
    ASSERT_TRUE(NewFile(path, future));
    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));

    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_FUTURE_VERSION);

    allure::step("Verify no origins are exposed and Commit leaves disk file untouched", [&]() {
        lss::LastStandSettings unavailable = {};
        lss::LastStandSettingsOrigins unavailableOrigins = {};
        unsigned unavailableRevision = 0x12345678u;
        const bool copied = service.CopySnapshotWithOrigins(
            &unavailable, &unavailableOrigins, &unavailableRevision);
        const lss::SettingsStatus commitStatus =
            service.Commit(lss::DefaultLastStandSettings(), service.revision(), &report);
        char text[8192] = {};

        CheckFalse("CopySnapshotWithOrigins returns false on future schema", copied);
        CheckEq("Caller revision sentinel remains untouched", unavailableRevision, 0x12345678u);
        CheckNe("Commit is refused on future schema",
                static_cast<unsigned>(commitStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckTrue("On-disk future INI bytes remain identical",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, future) == 0);
    });
}

TEST_F(ConfigPersistenceTest, CompanionKindPersistence) {
    allure::test()
        .name("Companion slot kind UI persistence commits valid deltas and guards invalid/future states")
        .description(
            "In the AI lobby, changing companion slot selectors (`Random AI`, `Custom AI`, `Empty`, `Open`) persists user choices to `LSS.ini` without inventing profiles or overwriting future schemas.\n\n"
            "This test verifies that:\n\n"
            "1. unarmed controls, unchanged polls, unreadable `0xFFFFFFFF` items, duplicate `EMPTY`, and disabled bindings do not commit;\n"
            "2. every valid slot kind reloads across both companion seats with existing profiles and quarantine preserved;\n"
            "3. paired deltas (`CUSTOM+EMPTY`, `OPEN+EMPTY`, `OPEN+OPEN`), `Reset()`, and future `version=2` refusals behave deterministically on disk.\n\n"
            "**Technical terms:**\n\n"
            "1. `CompanionKindPersistence` — UI binding adapter polling lobby dropdown selections.\n"
            "2. `LSS_COMPANION_KIND_MODELED_NO_WRITE` — compile-time negative control flag suppressing writes.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Companion slot selector disk persistence")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    RunCompanionKindPersistence(FixtureRoot());
}

TEST_F(ConfigPersistenceTest, FinalStandSlotKindsAndLockRecovery) {
    allure::test()
        .name("Final Stand slot kinds normalize EMPTY+EMPTY, persist OPEN+OPEN, and survive exclusive file locks")
        .description(
            "Final Stand (`LSSFS.ini`) supports non-ASCII installation paths and must recover safely when another process briefly locks the settings file.\n\n"
            "This test verifies that:\n\n"
            "1. `EMPTY + EMPTY` recovers slot 2 to `AI_RANDOM` on load while rejecting a duplicate `EMPTY` save;\n"
            "2. `OPEN + OPEN` persists alongside host profiles, companion level, and paint metadata in a non-ASCII `%` directory;\n"
            "3. an exclusive Win32 read lock returns `IoFailed`, refuses later fallback saves, and allows retry after unlock without data loss.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSSFS.ini` — Final Stand add-on settings file.\n"
            "2. `FinalStandSettingsStatus::IoFailed` — status returned when file sharing blocks a read.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Final Stand slot kind persistence and lock recovery")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    RunFinalStandSlotKinds(FixtureRoot());
}

TEST_F(ConfigPersistenceTest, ContentIdentityConflictPreservesNewerBytes) {
    allure::test()
        .name("External file replacement between Load and Commit triggers CONFIG_CONFLICT")
        .description(
            "If another process or editor replaces `LSS.ini` after the service loaded it, committing stale in-memory state must abort with `CONFIG_CONFLICT` rather than overwriting newer user settings.\n\n"
            "This test verifies that:\n\n"
            "1. renaming the loaded file object aside and creating a new `version=2` file at the target path is detected;\n"
            "2. `Commit` returns `CONFIG_CONFLICT` and preserves the newly placed file bytes.\n\n"
            "**Technical terms:**\n\n"
            "1. `FILE_RENAME_INFO` — Win32 handle-based rename simulating external file replacement.\n"
            "2. `CONFIG_CONFLICT` — conflict status when observed file identity or hash changed.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Concurrent modification and identity conflict detection")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    wchar_t oldName[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"identity", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));
    ASSERT_TRUE(Join(oldName, 520, dir, L"original-seed.ini"));

    Handle seeded;
    BY_HANDLE_FILE_INFORMATION owned = {};
    ASSERT_TRUE(NewFile(path, kSeed, &seeded));
    ASSERT_TRUE(GetFileInformationByHandle(seeded.value, &owned));
    seeded.Close();

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_OK);

    allure::step("Swap LSS.ini object for a newer version=2 file and attempt Commit", [&]() {
        Handle old;
        old.value = CreateFileW(path, GENERIC_READ | DELETE, 0, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION current = {};
        ASSERT_NE(old.value, INVALID_HANDLE_VALUE);
        ASSERT_TRUE(GetFileInformationByHandle(old.value, &current));
        ASSERT_EQ(current.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT), 0u);
        ASSERT_EQ(owned.dwVolumeSerialNumber, current.dwVolumeSerialNumber);
        ASSERT_EQ(owned.nFileIndexHigh, current.nFileIndexHigh);
        ASSERT_EQ(owned.nFileIndexLow, current.nFileIndexLow);
        ASSERT_TRUE(RenameHeld(old.value, oldName));
        old.Close();

        const char* future = "[lss]\nversion=2\n[ai]\nai1.level=12\n";
        ASSERT_TRUE(NewFile(path, future));

        lss::LastStandSettings candidate = service.snapshot();
        candidate.game_mode = LSS_MODE_AI;
        const lss::SettingsStatus status = service.Commit(candidate, service.revision(), &report);
        char text[8192] = {};

        CheckEq("Commit returns CONFIG_CONFLICT",
                static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_CONFLICT));
        CheckTrue("Newer destination bytes remain intact",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, future) == 0);
    });
}

TEST_F(ConfigPersistenceTest, LockedTargetPreservesOriginalBytes) {
    allure::test()
        .name("Exclusive target file handle forces CONFIG_CONFLICT without corrupting LSS.ini")
        .description(
            "When an external reader holds `LSS.ini` open without write or delete sharing, transactional replacement must abort cleanly.\n\n"
            "This test verifies that:\n\n"
            "1. holding `LSS.ini` with `FILE_SHARE_READ` causes `Commit` to return `CONFIG_CONFLICT`;\n"
            "2. the service revision stays unchanged and the original INI bytes survive intact.\n\n"
            "**Technical terms:**\n\n"
            "1. `FILE_SHARE_READ` — Win32 sharing mode blocking `DELETE` / `WRITE` during replacement.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Concurrent modification and identity conflict detection")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("normal")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"locked", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));
    ASSERT_TRUE(NewFile(path, kSeed));

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_OK);

    allure::step("Hold read-only non-delete handle during Commit", [&]() {
        Handle lock;
        lock.value = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        ASSERT_NE(lock.value, INVALID_HANDLE_VALUE);

        const unsigned revision = service.revision();
        lss::LastStandSettings candidate = service.snapshot();
        candidate.game_mode = LSS_MODE_AI;
        const lss::SettingsStatus result = service.Commit(candidate, revision, &report);
        lock.Close();

        char text[8192] = {};
        CheckEq("Commit returns CONFIG_CONFLICT",
                static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_CONFLICT));
        CheckEq("Service revision stays unchanged", service.revision(), revision);
        CheckTrue("Original INI bytes remain intact",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, kSeed) == 0);
    });
}

TEST_F(ConfigPersistenceTest, AbsentTargetPostPublishFailureRestoresAbsence) {
    allure::test()
        .name("Post-publish failure while creating a new LSS.ini rolls back to absence with zero stray files")
        .description(
            "When creating `LSS.ini` for the first time fails after staging/publication (at verification point 4), rollback must restore file absence and clean up temporary artifacts.\n\n"
            "This test verifies that:\n\n"
            "1. injecting `HOOK_FAIL_PUBLISHED` during initial creation returns `CONFIG_IO_FAILED`;\n"
            "2. service revision stays unchanged and `LSS.ini`, `.lss-journal`, and `.lss-tmp` are all absent afterward.\n\n"
            "**Technical terms:**\n\n"
            "1. `LssConfigVerifyPoint` — verification-only hook seam injected at transactional commit stages.\n"
            "2. `HOOK_FAIL_PUBLISHED` — hook mode failing commit point `4` after publication.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Transactional rollback on absent target")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    wchar_t journal[550] = {};
    wchar_t temp[550] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"new-rollback", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));
    std::swprintf(journal, 550, L"%ls.lss-journal", path);
    std::swprintf(temp, 550, L"%ls.lss-tmp", path);

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_ABSENT);

    allure::step("Inject HOOK_FAIL_PUBLISHED on absent destination Commit", [&]() {
        const unsigned revision = service.revision();
        lss::LastStandSettings candidate = lss::DefaultLastStandSettings();
        candidate.game_mode = LSS_MODE_AI;
        SetHook(HOOK_FAIL_PUBLISHED, dir, path);
        const lss::SettingsStatus result = service.Commit(candidate, revision, &report);
        g_hookMode = HOOK_NONE;

        CheckTrue("Verification hook executed", g_hookSeen);
        CheckTrue("Verification hook internal checks passed", g_hookChecksPassed);
        CheckEq("Commit returns CONFIG_IO_FAILED",
                static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_IO_FAILED));
        CheckEq("Revision remains unchanged", service.revision(), revision);
        CheckTrue("LSS.ini remains absent after rollback", Missing(path));
        CheckTrue("Journal artifact removed after rollback", Missing(journal));
        CheckTrue("Temp artifact removed after rollback", Missing(temp));
    });
}

TEST_F(ConfigPersistenceTest, FirstCustomValidationLifecycle) {
    allure::test()
        .name("Absent destination enforces revision and native validation before first custom commit")
        .description(
            "When no `LSS.ini` exists yet, the service must refuse stale revisions and unvalidated custom companion gear until a native validator accepts them.\n\n"
            "This test verifies that:\n\n"
            "1. absent state exposes no origins and rejects stale revisions with `CONFIG_CONFLICT`;\n"
            "2. committing a new custom slot without native validation returns `CONFIG_VALIDATION_REQUIRED` without writing to disk;\n"
            "3. `RevalidatePending` on absent state changes nothing, after which `Commit` validates level 7, writes `LSS.ini`, and reloads cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `CONFIG_ABSENT` — initial state when no `LSS.ini` exists on disk.\n"
            "2. `CONFIG_VALIDATION_REQUIRED` — commit rejection when candidate contains unvalidated custom gear.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("First custom companion validation and disk creation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"first-custom", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_ABSENT);

    const unsigned revision = service.revision();
    const lss::LastStandSettings before = service.snapshot();

    allure::step("Verify absent origin guard, stale revision conflict, and validation requirement", [&]() {
        lss::LastStandSettings copied = {};
        lss::LastStandSettingsOrigins copiedOrigins = {};
        unsigned copiedRevision = 0x12345678u;
        CheckFalse("Absent state returns false from CopySnapshotWithOrigins",
                   service.CopySnapshotWithOrigins(&copied, &copiedOrigins, &copiedRevision));
        CheckEq("Revision sentinel stays untouched", copiedRevision, 0x12345678u);
        CheckTrue("No LSS.ini written yet", Missing(path));

        CheckEq("Stale revision commit returns CONFIG_CONFLICT",
                static_cast<unsigned>(service.Commit(before, revision + 1u, &report)),
                static_cast<unsigned>(lss::CONFIG_CONFLICT));
        CheckEq("Revision stays unchanged after conflict", service.revision(), revision);
        CheckTrue("No LSS.ini written on conflict", Missing(path));
    });

    lss::LastStandSettings candidate = before;
    candidate.game_mode = LSS_MODE_AI;
    candidate.companions[0].kind = LSS_SLOT_AI_CUSTOM;
    candidate.companions[0].level = 7u;
    candidate.companions[0].has_hero = true;
    candidate.companions[0].hero = 0u;
    candidate.companions[0].selected_gear.present = true;
    candidate.companions[0].selected_gear.count = 0u;

    allure::step("Verify unvalidated custom commit fails, then RevalidatePending + Commit succeeds", [&]() {
        CheckEq("Unvalidated custom commit returns CONFIG_VALIDATION_REQUIRED",
                static_cast<unsigned>(service.Commit(candidate, revision, &report)),
                static_cast<unsigned>(lss::CONFIG_VALIDATION_REQUIRED));
        CheckTrue("No LSS.ini written before validation", Missing(path));

        NativeTrace trace = {};
        const lss::NativeSettingsValidation native = {&trace, ValidateFirstCustom, nullptr};
        report.pending_groups = 99u;
        CheckEq("RevalidatePending on absent state returns CONFIG_OK",
                static_cast<unsigned>(service.RevalidatePending(&native, &report)),
                static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Status remains CONFIG_ABSENT",
                static_cast<unsigned>(service.status()), static_cast<unsigned>(lss::CONFIG_ABSENT));
        CheckEq("Revision remains unchanged", service.revision(), revision);
        CheckEq("Pending groups reset to 0", report.pending_groups, 0u);
        CheckEq("Zero native validator calls on absent state", trace.calls, 0u);
        CheckTrue("Still no LSS.ini on disk", Missing(path));

        ASSERT_EQ(service.Commit(candidate, revision, &report), lss::CONFIG_OK);
        CheckTrue("First custom commit invokes native validator", trace.calls > 0u);
        CheckEq("Native validator sees zero wrong hero/level calls", trace.wrong, 0u);
        CheckEq("Selected gear transitions to CONFIG_VALID",
                static_cast<unsigned>(service.snapshot().companions[0].selected_gear.validation),
                static_cast<unsigned>(lss::CONFIG_VALID));

        lss::ConfigurationService reloaded(p, &native);
        ASSERT_EQ(reloaded.Load(&report), lss::CONFIG_OK);
        CheckEq("Reloaded validator sees zero wrong hero/level calls", trace.wrong, 0u);
        CheckEq("Reloaded level is 7", reloaded.snapshot().companions[0].level, 7u);
        CheckTrue("Reloaded selected_gear is present",
                  reloaded.snapshot().companions[0].selected_gear.present);
        CheckEq("Reloaded selected_gear is CONFIG_VALID",
                static_cast<unsigned>(reloaded.snapshot().companions[0].selected_gear.validation),
                static_cast<unsigned>(lss::CONFIG_VALID));
    });
}

TEST_F(ConfigPersistenceTest, OriginAndQuarantineDiskPersistence) {
    allure::test()
        .name("Invalid companion groups persist quarantined across disk commits until replaced by valid edits")
        .description(
            "When an on-disk `LSS.ini` contains malformed companion fields alongside valid pending siblings, unrelated mode commits must preserve the `[lss-invalid-v1]` quarantine on disk until explicitly replaced.\n\n"
            "This test verifies that:\n\n"
            "1. `ConfigurationService::Load` captures invalid and pending origins from disk;\n"
            "2. committing an unrelated `game_mode` change writes quarantine markers to disk and preserves them on reload;\n"
            "3. `RevalidatePending` advances revision and validates pending siblings, and a full native-validated replacement clears only the replaced invalid groups on disk.\n\n"
            "**Technical terms:**\n\n"
            "1. `CopySnapshotWithOrigins` — service method exposing owner-computed `SettingsOrigin` provenance.\n"
            "2. `RevalidatePending` — service transition validating pending groups and advancing revision.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("On-disk quarantine preservation and selective replacement")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"origins", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));

    const char* text =
        "[lss]\nversion=1\n[ai]\nai1.kind=AI_CUSTOM\nai1.level=bad\n"
        "ai1.hero=bad\nai1.custom.hero=farseer\nai1.custom.wargear=bad\n"
        "ai1.profile.farseer.level=7\nai1.profile.farseer.wargear=bad\n"
        "ai1.profile.farseer.paint_race=4\nai2.kind=OPEN\nai2.level=13\n"
        "ai2.profile.mekboy.level=12\nai2.profile.mekboy.wargear=none\n"
        "ai2.profile.tau_commander.paint_race=3\n";
    ASSERT_TRUE(NewFile(path, text));

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));

    lss::LastStandSettings value = {};
    lss::LastStandSettingsOrigins origins = {};
    unsigned revision = 0u;
    lss::SettingsReport report = {};

    allure::step("Load malformed INI, commit unrelated mode change, and verify quarantine on disk", [&]() {
        lss::ConfigurationService service(p);
        ASSERT_EQ(service.Load(&report), lss::CONFIG_OK);
        ASSERT_TRUE(service.CopySnapshotWithOrigins(&value, &origins, &revision));
        CheckEq("Loaded slot 1 selected_gear origin is INVALID",
                static_cast<unsigned>(origins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Loaded slot 2 Mekboy loadout origin is PENDING",
                static_cast<unsigned>(origins.companions[1].hero_profiles[1].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));

        value.game_mode = LSS_MODE_SOLO;
        ASSERT_EQ(service.Commit(value, revision, &report), lss::CONFIG_OK);
    });

    const lss::NativeSettingsValidation native = {nullptr, ValidateAnyGear, ValidateAnyPaint};
    allure::step("Reload quarantined INI, revalidate pending sibling, and replace slot 1 invalid groups", [&]() {
        lss::ConfigurationService reload(p);
        ASSERT_EQ(reload.Load(&report), lss::CONFIG_OK);
        ASSERT_TRUE(reload.CopySnapshotWithOrigins(&value, &origins, &revision));

        CheckEq("Reloaded slot 1 hero_identity remains INVALID",
                static_cast<unsigned>(origins.companions[0].hero_identity),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Reloaded slot 1 Farseer loadout remains INVALID",
                static_cast<unsigned>(origins.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Reloaded slot 2 Tau Commander paint remains INVALID",
                static_cast<unsigned>(origins.companions[1].hero_profiles[6].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Reloaded slot 2 level remains 13", value.companions[1].level, 13u);

        const unsigned beforeRefresh = revision;
        ASSERT_EQ(reload.RevalidatePending(&native, &report), lss::CONFIG_OK);
        ASSERT_TRUE(reload.CopySnapshotWithOrigins(&value, &origins, &revision));
        CheckEq("RevalidatePending advances revision by 1", revision, beforeRefresh + 1u);
        CheckEq("Slot 2 Mekboy loadout becomes VALID",
                static_cast<unsigned>(origins.companions[1].hero_profiles[1].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Slot 1 selected_gear stays INVALID",
                static_cast<unsigned>(origins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));

        lss::CompanionSettings& slot = value.companions[0];
        slot.has_hero = true;
        slot.hero = 0u;
        slot.selected_gear.present = true;
        slot.selected_gear.count = 0u;
        lss::HeroLoadout& profile = slot.hero_loadouts[0];
        profile.has_loadout = true;
        profile.level = 20u;
        profile.gear.present = true;
        profile.gear.count = 0u;
        profile.paint.present = true;
        profile.paint.race = 4u;
        profile.paint.ordinal = 1u;
        profile.paint.definition = 7u;
        ASSERT_EQ(reload.Commit(value, revision, &report), lss::CONFIG_OK);
    });

    allure::step("Verify replacement and untouched sibling after final disk reload", [&]() {
        lss::ConfigurationService finalService(p, &native);
        ASSERT_EQ(finalService.Load(&report), lss::CONFIG_OK);
        ASSERT_TRUE(finalService.CopySnapshotWithOrigins(&value, &origins, &revision));

        CheckEq("Replaced slot 1 hero_identity is VALID",
                static_cast<unsigned>(origins.companions[0].hero_identity),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Replaced slot 1 selected_gear is VALID",
                static_cast<unsigned>(origins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Replaced slot 1 Farseer loadout is VALID",
                static_cast<unsigned>(origins.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Replaced slot 1 Farseer paint is VALID",
                static_cast<unsigned>(origins.companions[0].hero_profiles[0].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Untouched slot 2 Tau Commander paint remains INVALID",
                static_cast<unsigned>(origins.companions[1].hero_profiles[6].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 2 level remains 13", value.companions[1].level, 13u);
    });
}

TEST_F(ConfigPersistenceTest, HostProfileDiskPersistenceAndSelectiveQuarantine) {
    allure::test()
        .name("Host profiles enforce commit gates, persist selective native rejections to disk, and survive reload")
        .description(
            "Host `SOLO` and `AI` loadouts in `LSS.ini` must uphold validation and revision guards on disk, quarantining only rejected mode/hero entries.\n\n"
            "This test verifies that:\n\n"
            "1. unvalidated new host profiles return `CONFIG_VALIDATION_REQUIRED` and stale revisions return `CONFIG_CONFLICT` without modifying disk bytes;\n"
            "2. unrelated mode updates preserve pending and invalid `[host]` groups across reload;\n"
            "3. native rejection of AI Farseer (`level=19`) writes `ai.profile.farseer.loadout=invalid` to disk while allowing replacement of AI Captain.\n\n"
            "**Technical terms:**\n\n"
            "1. `ValidateHostGear` — test validator rejecting level 19 host gear only.\n"
            "2. `[host]` — INI section storing per-mode host loadouts.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Host profile disk persistence and selective quarantine")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"host-profiles", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));

    const char* seed =
        "[lss]\nversion=1\n[lobby]\nglobal_mode=VANILLA\n[ai]\nai1.level=11\n"
        "[host]\nsolo.profile.farseer.level=7\nsolo.profile.farseer.wargear=none\n"
        "solo.profile.tacmarine.level=2\nsolo.profile.tacmarine.wargear=none\n"
        "ai.profile.farseer.level=19\nai.profile.farseer.wargear=none\n"
        "ai.profile.tacmarine.level=bad\nai.profile.tacmarine.wargear=none\n";
    ASSERT_TRUE(NewFile(path, seed));

    char p[520] = {};
    char text[8192] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));

    lss::LastStandSettings value = {};
    lss::LastStandSettingsOrigins origins = {};
    unsigned revision = 0u;
    lss::SettingsReport report = {};

    allure::step("Verify host commit guards and unrelated update persistence", [&]() {
        lss::ConfigurationService service(p);
        ASSERT_EQ(service.Load(&report), lss::CONFIG_OK);
        ASSERT_TRUE(service.CopySnapshotWithOrigins(&value, &origins, &revision));

        CheckEq("SOLO Farseer starts CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_SOLO, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));
        CheckEq("AI Captain starts CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_AI, lss::HERO_CAPTAIN)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));

        lss::LastStandSettings candidate = value;
        lss::HostHeroProfile* added =
            lss::HostProfileForMode(candidate, LSS_MODE_AI, lss::HERO_MEKBOY);
        added->has_loadout = true;
        added->level = 4u;
        added->gear.present = true;

        CheckEq("Unvalidated new host profile returns CONFIG_VALIDATION_REQUIRED",
                static_cast<unsigned>(service.Commit(candidate, revision, &report)),
                static_cast<unsigned>(lss::CONFIG_VALIDATION_REQUIRED));
        CheckEq("Stale revision returns CONFIG_CONFLICT",
                static_cast<unsigned>(service.Commit(value, revision + 1u, &report)),
                static_cast<unsigned>(lss::CONFIG_CONFLICT));
        CheckTrue("On-disk INI remains unchanged",
                  ReadText(path, text, sizeof(text)) && std::strcmp(text, seed) == 0);

        value.game_mode = LSS_MODE_SOLO;
        ASSERT_EQ(service.Commit(value, revision, &report), lss::CONFIG_OK);
    });

    const lss::NativeSettingsValidation native = {nullptr, ValidateHostGear, nullptr};

    allure::step("Reload, reject level-19 AI Farseer, and replace AI Captain on disk", [&]() {
        lss::ConfigurationService reload(p);
        ASSERT_EQ(reload.Load(&report), lss::CONFIG_OK);
        ASSERT_TRUE(reload.CopySnapshotWithOrigins(&value, &origins, &revision));
        CheckEq("Reloaded mode is LSS_MODE_SOLO",
                static_cast<unsigned>(value.game_mode), static_cast<unsigned>(LSS_MODE_SOLO));
        CheckEq("Reloaded companion 1 level is 11", value.companions[0].level, 11u);
        CheckEq("Reloaded AI Farseer level is 19",
                lss::HostProfileForMode(value, LSS_MODE_AI, lss::HERO_FARSEER)->level, 19u);

        const unsigned beforeRefresh = revision;
        ASSERT_EQ(reload.RevalidatePending(&native, &report), lss::CONFIG_OK);
        ASSERT_TRUE(reload.CopySnapshotWithOrigins(&value, &origins, &revision));
        CheckEq("RevalidatePending advances revision by 1", revision, beforeRefresh + 1u);
        CheckEq("SOLO Farseer transitions to CONFIG_ORIGIN_VALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_SOLO, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("AI Farseer (level 19) transitions to CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_AI, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckFalse("Rejected AI Farseer loadout cleared",
                   lss::HostProfileForMode(value, LSS_MODE_AI, lss::HERO_FARSEER)->has_loadout);

        lss::HostHeroProfile* replacement =
            lss::HostProfileForMode(value, LSS_MODE_AI, lss::HERO_CAPTAIN);
        replacement->has_loadout = true;
        replacement->level = 4u;
        replacement->gear.present = true;
        ASSERT_EQ(reload.Commit(value, revision, &report), lss::CONFIG_OK);
    });

    allure::step("Verify final disk reload and quarantine line in LSS.ini", [&]() {
        lss::ConfigurationService finalService(p, &native);
        ASSERT_EQ(finalService.Load(&report), lss::CONFIG_OK);
        ASSERT_TRUE(finalService.CopySnapshotWithOrigins(&value, &origins, &revision));

        CheckEq("AI Captain replaced at level 4",
                lss::HostProfileForMode(value, LSS_MODE_AI, lss::HERO_CAPTAIN)->level, 4u);
        CheckEq("AI Captain origin is CONFIG_ORIGIN_VALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_AI, lss::HERO_CAPTAIN)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("AI Farseer remains quarantined as CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_AI, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("SOLO Farseer stays level 7",
                lss::HostProfileForMode(value, LSS_MODE_SOLO, lss::HERO_FARSEER)->level, 7u);
        CheckEq("SOLO Captain stays level 2",
                lss::HostProfileForMode(value, LSS_MODE_SOLO, lss::HERO_CAPTAIN)->level, 2u);
        CheckTrue("LSS.ini contains quarantined ai.profile.farseer.loadout=invalid",
                  ReadText(path, text, sizeof(text)) &&
                  std::strstr(text, "ai.profile.farseer.loadout=invalid\n") != nullptr);
    });
}

TEST_F(ConfigPersistenceTest, AbsentTargetForeignCreationConflict) {
    allure::test()
        .name("Foreign file appearing before absent-target publication triggers CONFIG_CONFLICT")
        .description(
            "When `LSS.ini` is absent during `Load` and another actor creates a file at `LSS.ini` right before publication, `Commit` must refuse replacement.\n\n"
            "This test verifies that:\n\n"
            "1. injecting `HOOK_NEW_FOREIGN` at point 2 causes `Commit` to return `CONFIG_CONFLICT`;\n"
            "2. the foreign file's exact bytes survive and `.lss-journal` and `.lss-tmp` are cleaned up.\n\n"
            "**Technical terms:**\n\n"
            "1. `HOOK_NEW_FOREIGN` — verification hook creating a foreign destination file prior to new-file publication.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Concurrent modification and identity conflict detection")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    wchar_t journal[550] = {};
    wchar_t temp[550] = {};
    Handle custody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"new-foreign", dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));
    std::swprintf(journal, 550, L"%ls.lss-journal", path);
    std::swprintf(temp, 550, L"%ls.lss-tmp", path);

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_ABSENT);

    allure::step("Inject HOOK_NEW_FOREIGN before publication", [&]() {
        const unsigned revision = service.revision();
        lss::LastStandSettings candidate = lss::DefaultLastStandSettings();
        candidate.game_mode = LSS_MODE_AI;
        SetHook(HOOK_NEW_FOREIGN, dir, path);
        const lss::SettingsStatus result = service.Commit(candidate, revision, &report);
        g_hookMode = HOOK_NONE;

        char text[8192] = {};
        CheckTrue("Verification hook executed", g_hookSeen);
        CheckTrue("Verification hook internal checks passed", g_hookChecksPassed);
        CheckEq("Commit returns CONFIG_CONFLICT",
                static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_CONFLICT));
        CheckEq("Revision stays unchanged", service.revision(), revision);
        CheckTrue("Foreign destination bytes remain intact",
                  ReadHandle(g_foreignFile.value, text, sizeof(text)) &&
                  std::strcmp(text, kForeign) == 0);
        CheckTrue("Journal artifact removed", Missing(journal));
        CheckTrue("Temp artifact removed", Missing(temp));
        g_foreignFile.Close();
    });
}

struct TransactionHookCase {
    const char* caseId;
    const char* title;
    const wchar_t* caseDir;
    const char* hookName;
    HookMode mode;
};

inline void PrintTo(const TransactionHookCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct TransactionParamName {
    std::string operator()(const ::testing::TestParamInfo<TransactionHookCase>& info) const {
        return info.param.caseId;
    }
};

std::vector<TransactionHookCase> BuildTransactionHookCases() {
    return {
        {
            "HookParentLock",
            "Held parent directory guard blocks concurrent rename and completes commit",
            L"parent-lock", "HOOK_PARENT", HOOK_PARENT
        },
        {
            "HookFileLock",
            "Held original file handle blocks concurrent write/rename and completes commit",
            L"file-lock", "HOOK_FILE", HOOK_FILE
        },
        {
            "HookGapForeign",
            "Foreign file appearing in backup-to-publish gap triggers recovery without clobbering either file",
            L"gap-foreign", "HOOK_GAP_FOREIGN", HOOK_GAP_FOREIGN
        },
        {
            "HookGapStop",
            "Interruption after backup retains preimage, staged temp, and journal for recovery",
            L"gap-interrupted", "HOOK_GAP_STOP", HOOK_GAP_STOP
        },
        {
            "HookFailPublished",
            "Failure after publication rolls back original LSS.ini bytes and cleans artifacts",
            L"rollback", "HOOK_FAIL_PUBLISHED", HOOK_FAIL_PUBLISHED
        },
        {
            "HookRollbackForeign",
            "Foreign file appearing during rollback preserves both original backup and foreign destination",
            L"rollback-foreign", "HOOK_ROLLBACK_FOREIGN", HOOK_ROLLBACK_FOREIGN
        }
    };
}

class TransactionHookSuite : public ::testing::TestWithParam<TransactionHookCase> {
public:
    static void SetUpTestSuite() {
        ASSERT_TRUE(FixtureEnvironment::Instance().EnsureReady());
    }

    void SetUp() override {
        ASSERT_TRUE(FixtureEnvironment::Instance().EnsureReady());
    }
};

TEST_P(TransactionHookSuite, HandlesInterleavedFilesystemHazards) {
    const TransactionHookCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "Saving `LSS.ini` executes a crash-safe Win32 transaction using directory custody, backup, journal, and staged temp files.\n\n"
            "This test verifies that:\n\n"
            "1. when parent or source locks hold (`HOOK_PARENT`, `HOOK_FILE`), concurrent renames fail and the transaction commits cleanly;\n"
            "2. when interrupted or raced mid-transaction (`HOOK_GAP_STOP`, `HOOK_GAP_FOREIGN`, `HOOK_ROLLBACK_FOREIGN`), `CONFIG_RECOVERY_REQUIRED` preserves both the original preimage and any foreign destination;\n"
            "3. when post-publication fails cleanly (`HOOK_FAIL_PUBLISHED`), rollback restores original bytes and deletes temporary artifacts.\n\n"
            "**Technical terms:**\n\n"
            "1. `.lss-backup` / `.lss-journal` / `.lss-tmp` — transactional recovery and staging sidecar files.\n"
            "2. `CONFIG_RECOVERY_REQUIRED` — fail-closed state refusing reload until conflict artifacts are resolved.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Transactional hook injection and crash recovery")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp")
        .parameter("hook_mode", tc.hookName)
        .hiddenParameter("value", tc.caseId);

    const wchar_t* fixture = FixtureEnvironment::Instance().fixturePath;
    wchar_t dir[520] = {};
    wchar_t path[520] = {};
    wchar_t backup[550] = {};
    wchar_t journal[550] = {};
    wchar_t temp[550] = {};
    Handle custody;

    ASSERT_TRUE(CreateCase(fixture, tc.caseDir, dir, 520, &custody));
    ASSERT_TRUE(Join(path, 520, dir, L"LSS.ini"));
    std::swprintf(backup, 550, L"%ls.lss-backup", path);
    std::swprintf(journal, 550, L"%ls.lss-journal", path);
    std::swprintf(temp, 550, L"%ls.lss-tmp", path);
    ASSERT_TRUE(NewFile(path, kSeed));

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_OK);

    lss::LastStandSettings candidate = service.snapshot();
    candidate.game_mode = LSS_MODE_AI;
    const unsigned beforeRevision = service.revision();

    SetHook(tc.mode, dir, path);
    if (tc.mode == HOOK_PARENT) {
        custody.Close();
        ASSERT_TRUE(MoveFileExW(dir, g_hookMoved, 0) != 0 &&
                    MoveFileExW(g_hookMoved, dir, 0) != 0);
    } else if (tc.mode == HOOK_FILE) {
        Handle writable;
        writable.value = CreateFileW(path, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        ASSERT_NE(writable.value, INVALID_HANDLE_VALUE);
        writable.Close();
        ASSERT_TRUE(MoveFileExW(path, g_hookForeignName, 0) != 0 &&
                    MoveFileExW(g_hookForeignName, path, 0) != 0);
    }

    allure::step("Execute transactional Commit with injected hook interleaving", [&]() {
        const lss::SettingsStatus result = service.Commit(candidate, beforeRevision, &report);
        g_hookMode = HOOK_NONE;
        if (tc.mode == HOOK_PARENT) {
            ASSERT_TRUE(ReopenCase(tc.caseDir, &custody));
        }

        std::ostringstream json;
        json << "{\n"
             << "  \"hook_mode\": \"" << tc.hookName << "\",\n"
             << "  \"hook_seen\": " << (g_hookSeen ? "true" : "false") << ",\n"
             << "  \"hook_checks_passed\": " << (g_hookChecksPassed ? "true" : "false") << ",\n"
             << "  \"commit_status\": " << static_cast<unsigned>(result) << ",\n"
             << "  \"backup_exists\": " << (Exists(backup) ? "true" : "false") << ",\n"
             << "  \"journal_exists\": " << (Exists(journal) ? "true" : "false") << ",\n"
             << "  \"temp_exists\": " << (Exists(temp) ? "true" : "false") << "\n"
             << "}";
        AttachJson("Transaction interleaving outcome", json.str());

        CheckTrue("Requested hook interleaving executed", g_hookSeen);
        CheckTrue(std::string("Hook internal assertion passed: ") + g_hookFailureReason,
                  g_hookChecksPassed);

        char text[8192] = {};
        if (tc.mode == HOOK_PARENT || tc.mode == HOOK_FILE) {
            lss::ConfigurationService retry(p);
            CheckEq("Held namespace commits with CONFIG_OK",
                    static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_OK));
            CheckEq("Service revision incremented by 1", service.revision(), beforeRevision + 1u);
            CheckEq("Reload succeeds with CONFIG_OK",
                    static_cast<unsigned>(retry.Load(&report)), static_cast<unsigned>(lss::CONFIG_OK));
            CheckEq("Reloaded mode matches LSS_MODE_AI",
                    static_cast<unsigned>(retry.snapshot().game_mode),
                    static_cast<unsigned>(LSS_MODE_AI));
            CheckTrue("Backup file cleaned up", Missing(backup));
            CheckTrue("Journal file cleaned up", Missing(journal));
            CheckTrue("Temp file cleaned up", Missing(temp));
        } else if (tc.mode == HOOK_FAIL_PUBLISHED) {
            CheckEq("Post-publish failure returns CONFIG_IO_FAILED",
                    static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_IO_FAILED));
            CheckEq("Revision remains unchanged", service.revision(), beforeRevision);
            CheckTrue("Original LSS.ini bytes restored",
                      ReadText(path, text, sizeof(text)) && std::strcmp(text, kSeed) == 0);
            CheckTrue("Backup file cleaned up", Missing(backup));
            CheckTrue("Journal file cleaned up", Missing(journal));
            CheckTrue("Temp file cleaned up", Missing(temp));
        } else if (tc.mode == HOOK_GAP_STOP) {
            CheckEq("Gap interruption returns CONFIG_RECOVERY_REQUIRED",
                    static_cast<unsigned>(result),
                    static_cast<unsigned>(lss::CONFIG_RECOVERY_REQUIRED));
            CheckEq("Revision remains unchanged", service.revision(), beforeRevision);
            CheckTrue("Target LSS.ini remains absent during gap", Missing(path));
            CheckTrue("Backup retains exact preimage seed",
                      ReadText(backup, text, sizeof(text)) && std::strcmp(text, kSeed) == 0);
            CheckTrue("Staged temp file survives", Exists(temp));
            CheckTrue("Journal retains preimage SHA-256 record",
                      ReadText(journal, text, sizeof(text)) &&
                      std::strstr(text, kSeedJournal) != nullptr);

            lss::ConfigurationService retry(p);
            CheckEq("Subsequent Load refuses with CONFIG_RECOVERY_REQUIRED",
                    static_cast<unsigned>(retry.Load(&report)),
                    static_cast<unsigned>(lss::CONFIG_RECOVERY_REQUIRED));
        } else {
            CheckEq("Foreign conflict returns CONFIG_RECOVERY_REQUIRED",
                    static_cast<unsigned>(result),
                    static_cast<unsigned>(lss::CONFIG_RECOVERY_REQUIRED));
            CheckEq("Revision remains unchanged", service.revision(), beforeRevision);
            CheckTrue("Foreign destination bytes survive intact",
                      ReadHandle(g_foreignFile.value, text, sizeof(text)) &&
                      std::strcmp(text, kForeign) == 0);
            CheckTrue("Backup retains exact preimage seed",
                      ReadText(backup, text, sizeof(text)) && std::strcmp(text, kSeed) == 0);
            if (tc.mode == HOOK_GAP_FOREIGN) {
                CheckTrue("Staged temp survives in HOOK_GAP_FOREIGN", Exists(temp));
            } else {
                CheckTrue("Staged temp removed in HOOK_ROLLBACK_FOREIGN", Missing(temp));
            }
            CheckTrue("Journal retains preimage SHA-256 record",
                      ReadText(journal, text, sizeof(text)) &&
                      std::strstr(text, kSeedJournal) != nullptr);

            lss::ConfigurationService retry(p);
            CheckEq("Subsequent Load refuses with CONFIG_RECOVERY_REQUIRED",
                    static_cast<unsigned>(retry.Load(&report)),
                    static_cast<unsigned>(lss::CONFIG_RECOVERY_REQUIRED));
        }
        g_foreignFile.Close();
    });
}

INSTANTIATE_TEST_SUITE_P(
    TransactionHooks,
    TransactionHookSuite,
    ::testing::ValuesIn(BuildTransactionHookCases()),
    TransactionParamName{});

struct ReparseBeforeCreateCase {
    const char* caseId;
    const char* title;
    bool guarded;
};

inline void PrintTo(const ReparseBeforeCreateCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct ReparseParamName {
    std::string operator()(const ::testing::TestParamInfo<ReparseBeforeCreateCase>& info) const {
        return info.param.caseId;
    }
};

class ReparseBeforeCreateSuite : public ::testing::TestWithParam<ReparseBeforeCreateCase> {
public:
    static void SetUpTestSuite() {
        ASSERT_TRUE(FixtureEnvironment::Instance().EnsureReady());
    }

    void SetUp() override {
        ASSERT_TRUE(FixtureEnvironment::Instance().EnsureReady());
    }
};

TEST_P(ReparseBeforeCreateSuite, RefusesOrBlocksInPlaceMountBeforeCreate) {
    const ReparseBeforeCreateCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "If an attacker attempts to turn the parent directory into an NTFS mount point right before `LSS.ini` is created, either the held nonempty directory blocks the mount or the service detects the reparse point before touching the target.\n\n"
            "This test verifies that:\n\n"
            "1. when a held guard file keeps the directory nonempty (`GuardedDirectory`), `FSCTL_SET_REPARSE_POINT` fails with `ERROR_DIR_NOT_EMPTY` and `Commit` succeeds;\n"
            "2. when an empty directory is converted into a mount point (`UnguardedEmptyDir`), `Commit` refuses publication and writes zero files to the mount target.\n\n"
            "**Technical terms:**\n\n"
            "1. `FSCTL_SET_REPARSE_POINT` — Win32 ioctl creating an NTFS junction on a directory handle.\n"
            "2. `ERROR_DIR_NOT_EMPTY` — NTFS error proving a held guard file prevents in-place mount replacement.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Reparse-point and junction security")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp")
        .parameter("guarded_dir", tc.guarded ? "true" : "false")
        .hiddenParameter("value", tc.caseId);

    const wchar_t* fixture = FixtureEnvironment::Instance().fixturePath;
    const wchar_t* sourceName = tc.guarded ? L"reparse-guarded" : L"reparse-empty";
    const wchar_t* targetName = tc.guarded ? L"reparse-guarded-target" : L"reparse-empty-target";
    wchar_t target[520] = {};
    wchar_t source[520] = {};
    wchar_t path[520] = {};
    Handle targetCustody;
    Handle sourceCustody;

    ASSERT_TRUE(CreateCase(fixture, targetName, target, 520, &targetCustody));
    ASSERT_TRUE(Join(source, 520, fixture, sourceName));
    ASSERT_TRUE(Join(path, 520, source, L"LSS.ini"));

    const bool made = tc.guarded
        ? CreateCase(fixture, sourceName, source, 520, &sourceCustody)
        : (Relative(g_fixtureHandle, sourceName,
                    FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_CREATE, FILE_DIRECTORY_FILE,
                    &sourceCustody.value) >= 0 &&
           RealDirectory(sourceCustody.value));
    ASSERT_TRUE(made);

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_ABSENT);

    const unsigned revision = service.revision();
    lss::LastStandSettings candidate = lss::DefaultLastStandSettings();
    candidate.game_mode = LSS_MODE_AI;
    SetReparseHook(tc.guarded ? HOOK_REPARSE_GUARDED : HOOK_REPARSE_EMPTY,
                   source, path, target, sourceCustody.value);

    allure::step("Run Commit while attempting in-place directory mount point", [&]() {
        const lss::SettingsStatus result = service.Commit(candidate, revision, &report);
        g_hookMode = HOOK_NONE;

        CheckTrue("Reparse hook executed", g_hookSeen);
        CheckTrue("Reparse hook checks passed", g_hookChecksPassed);
        if (tc.guarded) {
            CheckFalse("Mount attempt failed on guarded directory", g_hookMountSet);
            CheckEq("Mount error equals ERROR_DIR_NOT_EMPTY",
                    static_cast<unsigned>(g_hookMountError),
                    static_cast<unsigned>(ERROR_DIR_NOT_EMPTY));
            CheckEq("Commit succeeds with CONFIG_OK",
                    static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_OK));
            CheckEq("Revision increments by 1", service.revision(), revision + 1u);
            CheckTrue("Zero artifacts written to target directory", NoTargetArtifacts(target));
        } else {
            CheckTrue("Mount succeeded on unguarded empty directory", g_hookMountSet);
            CheckNe("Commit refused after reparse point detected",
                    static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_OK));
            CheckEq("Revision stays unchanged", service.revision(), revision);
            CheckTrue("Zero artifacts written through mount to target directory",
                      NoTargetArtifacts(target));
        }
    });
}

INSTANTIATE_TEST_SUITE_P(
    ReparseBeforeCreate,
    ReparseBeforeCreateSuite,
    ::testing::Values(
        ReparseBeforeCreateCase{"UnguardedEmptyDir",
            "In-place mount on unguarded directory before create is refused without target writes", false},
        ReparseBeforeCreateCase{"GuardedDirectory",
            "Held guard blocks in-place mount and allows safe configuration publication", true}),
    ReparseParamName{});

TEST_F(ConfigPersistenceTest, LeafJunctionBeforeCreateRefusedWithoutTargetWrites) {
    allure::test()
        .name("Leaf junction appearing at LSS.ini before publication is refused with CONFIG_CONFLICT")
        .description(
            "If an external process creates a directory junction at the exact `LSS.ini` leaf path immediately before publication, the commit must refuse to follow it.\n\n"
            "This test verifies that:\n\n"
            "1. replacing the absent `LSS.ini` leaf with a mount point at point 2 causes `Commit` to return `CONFIG_CONFLICT`;\n"
            "2. zero files or sidecars are written inside the junction target.\n\n"
            "**Technical terms:**\n\n"
            "1. `HOOK_REPARSE_LEAF` — verification hook converting `LSS.ini` itself into a junction at point 2.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Reparse-point and junction security")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t target[520] = {};
    wchar_t source[520] = {};
    wchar_t path[520] = {};
    Handle targetCustody;
    Handle sourceCustody;
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"reparse-leaf-target", target, 520, &targetCustody));
    ASSERT_TRUE(CreateCase(FixtureRoot(), L"reparse-leaf", source, 520, &sourceCustody));
    ASSERT_TRUE(Join(path, 520, source, L"LSS.ini"));

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};
    ASSERT_EQ(service.Load(&report), lss::CONFIG_ABSENT);

    allure::step("Create leaf junction at LSS.ini before publication", [&]() {
        const unsigned revision = service.revision();
        lss::LastStandSettings candidate = lss::DefaultLastStandSettings();
        candidate.game_mode = LSS_MODE_AI;
        SetReparseHook(HOOK_REPARSE_LEAF, source, path, target, sourceCustody.value);
        const lss::SettingsStatus result = service.Commit(candidate, revision, &report);
        g_hookMode = HOOK_NONE;

        CheckTrue("Leaf reparse hook executed", g_hookSeen);
        CheckTrue("Leaf reparse hook checks passed", g_hookChecksPassed);
        CheckTrue("Leaf junction was created", g_hookMountSet);
        CheckEq("Commit returns CONFIG_CONFLICT",
                static_cast<unsigned>(result), static_cast<unsigned>(lss::CONFIG_CONFLICT));
        CheckEq("Revision stays unchanged", service.revision(), revision);
        CheckTrue("Zero artifacts written to junction target", NoTargetArtifacts(target));
    });
}

TEST_F(ConfigPersistenceTest, PreexistingJunctionRefusedBeforeWrite) {
    allure::test()
        .name("Preexisting directory junction in LSS.ini path fails with CONFIG_UNSAFE_PATH")
        .description(
            "When any directory component along the configured `LSS.ini` path is already an NTFS junction, `Load` must reject it before reading or writing.\n\n"
            "This test verifies that:\n\n"
            "1. a preexisting junction in the parent path returns `CONFIG_UNSAFE_PATH` from `Load`;\n"
            "2. zero files are created inside the junction target directory.\n\n"
            "**Technical terms:**\n\n"
            "1. `CONFIG_UNSAFE_PATH` — path safety error returned when a reparse point is encountered.")
        .epic("Storage, Launcher & Localization")
        .feature("Transactional On-Disk Configuration Persistence")
        .story("Reparse-point and junction security")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    wchar_t target[520] = {};
    wchar_t junction[520] = {};
    wchar_t path[520] = {};
    wchar_t targetPath[520] = {};
    Handle targetHandle;

    ASSERT_TRUE(CreateCase(FixtureRoot(), L"junction-target", target, 520, &targetHandle));
    ASSERT_TRUE(Join(junction, 520, FixtureRoot(), L"junction-link"));
    ASSERT_TRUE(MakeJunction(junction, target));
    ASSERT_TRUE(Join(path, 520, junction, L"LSS.ini"));
    ASSERT_TRUE(Join(targetPath, 520, target, L"LSS.ini"));

    char p[520] = {};
    ASSERT_TRUE(Utf8(path, p, sizeof(p)));
    lss::ConfigurationService service(p);
    lss::SettingsReport report = {};

    allure::step("Verify Load refuses preexisting junction path", [&]() {
        CheckEq("Load returns CONFIG_UNSAFE_PATH",
                static_cast<unsigned>(service.Load(&report)),
                static_cast<unsigned>(lss::CONFIG_UNSAFE_PATH));
        CheckTrue("Target LSS.ini remains absent", Missing(targetPath));
    });
}

int HandleConfigPersistenceCli(const std::vector<std::string>&) {
    const std::vector<std::wstring>& args = lss::test::ExtraWideArgs();
    if (args.empty()) {
        return -1;
    }

    bool kindsOnly = false;
    wchar_t generatedFixture[520] = {};
    const wchar_t* fixturePath = nullptr;

    if (args[0] == L"--fresh-under") {
        if (args.size() == 2u) {
            kindsOnly = false;
        } else if (args.size() == 3u && args[2] == L"--companion-kinds-only") {
            kindsOnly = true;
        } else {
            std::fprintf(stderr,
                         "Supply --fresh-under <authorized-fixture-root>, optionally followed by --companion-kinds-only.\n");
            return 2;
        }
        if (!MakeFreshChildPath(args[1].c_str(), generatedFixture, 520u)) {
            std::fprintf(stderr,
                         "Supply --fresh-under <authorized-fixture-root>, optionally followed by --companion-kinds-only.\n");
            return 2;
        }
        fixturePath = generatedFixture;
    } else if (args[0] == L"--companion-kinds-only") {
        if (args.size() != 1u) {
            std::fprintf(stderr,
                         "Supply --fresh-under <authorized-fixture-root>, optionally followed by --companion-kinds-only.\n");
            return 2;
        }
        if (!MakeFreshChildPath(LSS_CONFIG_TEST_ALLOWED_ROOT, generatedFixture, 520u)) {
            std::fprintf(stderr, "Failed to derive fresh fixture path.\n");
            return 2;
        }
        fixturePath = generatedFixture;
        kindsOnly = true;
    } else {
        if (args.size() == 1u) {
            kindsOnly = false;
        } else if (args.size() == 2u && args[1] == L"--companion-kinds-only") {
            kindsOnly = true;
        } else {
            std::fprintf(stderr,
                         "Supply a new direct child of the build-authorized fixture root, optionally followed by --companion-kinds-only.\n");
            return 2;
        }
        fixturePath = args[0].c_str();
    }

    if (!FixtureEnvironment::Instance().ConfigureFromPath(fixturePath, kindsOnly)) {
        std::fprintf(stderr,
                     "Supply a new direct child of the build-authorized fixture root, optionally followed by --companion-kinds-only.\n");
        return 2;
    }

    if (!kindsOnly) {
        return -1;
    }

#ifdef LSS_USE_ALLURE
    ::testing::GTEST_FLAG(filter) = "*CompanionKindPersistence*:*FinalStandSlotKinds*";
    return -1;
#else
    if (!FixtureEnvironment::Instance().EnsureReady()) {
        return 2;
    }
    RunCompanionKindPersistence(FixtureEnvironment::Instance().fixturePath);
    RunFinalStandSlotKinds(FixtureEnvironment::Instance().fixturePath);
    return lss::test::StandaloneFailureCount() ? 1 : 0;
#endif
}

struct CliHandlerRegistrar {
    CliHandlerRegistrar() {
        lss::test::RegisterCliHandler(&HandleConfigPersistenceCli);
    }
};

CliHandlerRegistrar g_cliHandlerRegistrar;

} // namespace

extern "C" unsigned LssConfigVerifyPoint(unsigned point) {
    if ((g_hookMode == HOOK_REPARSE_EMPTY || g_hookMode == HOOK_REPARSE_GUARDED) && point == 1u) {
        g_hookSeen = true;
        const wchar_t* slash = std::wcsrchr(g_hookCase, L'\\');
        Handle attacker;
        const bool opened = slash && slash[1] &&
            Relative(g_fixtureHandle, slash + 1, FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                     FILE_DIRECTORY_FILE, &attacker.value) >= 0 &&
            SameObject(attacker.value, g_hookSource);
        if (!RecordHookCheck(opened, "open exact held case for attribute-only reparse attempt")) {
            return 1u;
        }
        g_hookMountSet = SetMount(attacker.value, g_hookMountTarget, &g_hookMountError);
        const bool expected = g_hookMode == HOOK_REPARSE_EMPTY
            ? g_hookMountSet
            : (!g_hookMountSet && g_hookMountError == ERROR_DIR_NOT_EMPTY);
        if (!RecordHookCheck(expected, "in-place mount attempt had unexpected result")) {
            return 1u;
        }
    } else if (g_hookMode == HOOK_PARENT && point == 1u) {
        g_hookSeen = true;
        const bool moved = MoveFileExW(g_hookCase, g_hookMoved, 0) != 0;
        RecordHookCheck(!moved, "held parent was unexpectedly renamed during commit");
        if (moved) {
            MoveFileExW(g_hookMoved, g_hookCase, 0);
            return 1u;
        }
    } else if (g_hookMode == HOOK_REPARSE_LEAF && point == 2u) {
        g_hookSeen = true;
        Handle attacker;
        const bool created = Relative(g_hookSource, L"LSS.ini",
                                      FILE_WRITE_ATTRIBUTES | FILE_READ_ATTRIBUTES, 0,
                                      FILE_CREATE, FILE_DIRECTORY_FILE, &attacker.value) >= 0 &&
                             RealDirectory(attacker.value);
        if (!RecordHookCheck(created, "create owned leaf object before publication")) {
            return 1u;
        }
        g_hookMountSet = SetMount(attacker.value, g_hookMountTarget, &g_hookMountError);
        if (!RecordHookCheck(g_hookMountSet, "turn owned leaf into junction before publication")) {
            return 1u;
        }
    } else if (g_hookMode == HOOK_FILE && point == 2u) {
        g_hookSeen = true;
        Handle writer;
        writer.value = CreateFileW(g_hookTarget, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        const bool renamed = MoveFileExW(g_hookTarget, g_hookForeignName, 0) != 0;
        const bool locked = writer.value == INVALID_HANDLE_VALUE && !renamed;
        RecordHookCheck(locked, "held original allowed concurrent write or rename");
        if (renamed) {
            MoveFileExW(g_hookForeignName, g_hookTarget, 0);
        }
        if (!locked) {
            return 1u;
        }
    } else if (g_hookMode == HOOK_NEW_FOREIGN && point == 2u) {
        g_hookSeen = true;
        if (!RecordHookCheck(NewFile(g_hookTarget, kForeign, &g_foreignFile),
                             "foreign destination created before new publication")) {
            return 1u;
        }
    } else if ((g_hookMode == HOOK_GAP_FOREIGN || g_hookMode == HOOK_GAP_STOP) && point == 3u) {
        g_hookSeen = true;
        if (g_hookMode == HOOK_GAP_STOP) {
            return 2u;
        }
        if (!RecordHookCheck(NewFile(g_hookTarget, kForeign, &g_foreignFile),
                             "foreign destination created in gap")) {
            return 2u;
        }
    } else if ((g_hookMode == HOOK_FAIL_PUBLISHED || g_hookMode == HOOK_ROLLBACK_FOREIGN) &&
               point == 4u) {
        g_hookSeen = true;
        return 1u;
    } else if (g_hookMode == HOOK_ROLLBACK_FOREIGN && point == 5u) {
        if (!RecordHookCheck(NewFile(g_hookTarget, kForeign, &g_foreignFile),
                             "foreign destination created during rollback")) {
            return 2u;
        }
    }
    return 0u;
}
