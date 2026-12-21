#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include "package_install.h"
#include "install_manifest.h"
#include "uri_protocol_registration.h"
#include "wide_path_encoding.h"
#include <string>
#if !defined(LSS_LAUNCHER_FINAL_STAND)
#include "../../storage/config/config_service.h"
#include <winternl.h>
#endif
#if defined(LSS_LAUNCHER_FINAL_STAND)
#include "../../variants/lssfs/match/host/final_stand_native_map_stage.h"
#include <memory>
#include <new>
#endif
#include <tlhelp32.h>
#include <string.h>
#include <wchar.h>

namespace lss_package_install {
namespace {

bool Fail(Result* result, Refusal refusal, unsigned index = kNoFileIndex,
          bool pending = false) {
    if (result) { result->refusal = refusal; result->file_index = index; result->recovery_pending = pending; }
    return false;
}
bool Success(Result* result) {
    if (!result) return false;
    result->refusal = kSuccess; result->file_index = kNoFileIndex; result->recovery_pending = false;
    return true;
}
bool Owner(const lss_install::Context& context) {
    return context.compiled_recovery && !context.compiled_closed && context.mutex &&
        context.compiled_owner_thread && WaitForSingleObject(context.compiled_owner_thread, 0) == WAIT_TIMEOUT &&
        GetThreadId(context.compiled_owner_thread) == GetCurrentThreadId();
}

// The context normalizes its input. Reject lexical aliases before that happens.
bool CanonicalRoot(const wchar_t* root) {
    if (!root) return false;
    const size_t count = wcslen(root);
    if (count < 4u || count >= MAX_PATH * 2u || root[1] != L':' || root[2] != L'\\') return false;
    wchar_t supplied[MAX_PATH * 2], normalized[MAX_PATH * 2];
    memcpy(supplied, root, (count + 1u) * sizeof(wchar_t));
    for (size_t i = 0; i < count; ++i) if (supplied[i] == L'/') return false;
    size_t length = count;
    while (length > 3u && supplied[length - 1u] == L'\\') supplied[--length] = 0;
    const DWORD n = GetFullPathNameW(supplied, MAX_PATH * 2u, normalized, 0);
    if (!n || n >= MAX_PATH * 2u) return false;
    size_t normal_length = n;
    while (normal_length > 3u && normalized[normal_length - 1u] == L'\\') normalized[--normal_length] = 0;
    return CompareStringOrdinal(supplied, -1, normalized, -1, TRUE) == CSTR_EQUAL;
}

#ifdef LSS_INSTALL_TESTING
CensusTestApi g_census = {};
bool g_have_census = false;
#endif
HANDLE CensusSnapshot() {
#ifdef LSS_INSTALL_TESTING
    if (g_have_census) return g_census.snapshot(TH32CS_SNAPPROCESS, 0);
#endif
    return CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
}
BOOL CensusFirst(HANDLE snapshot, PROCESSENTRY32W* entry) {
#ifdef LSS_INSTALL_TESTING
    if (g_have_census) return g_census.first(snapshot, entry);
#endif
    return Process32FirstW(snapshot, entry);
}
BOOL CensusNext(HANDLE snapshot, PROCESSENTRY32W* entry) {
#ifdef LSS_INSTALL_TESTING
    if (g_have_census) return g_census.next(snapshot, entry);
#endif
    return Process32NextW(snapshot, entry);
}
DWORD CensusLastError() {
#ifdef LSS_INSTALL_TESTING
    if (g_have_census) return g_census.last_error();
#endif
    return GetLastError();
}
bool CensusClose(HANDLE snapshot) {
#ifdef LSS_INSTALL_TESTING
    if (g_have_census) return g_census.close(snapshot) != FALSE;
#endif
    return CloseHandle(snapshot) != FALSE;
}
bool GameStopped() {
    HANDLE snapshot = CensusSnapshot();
    if (snapshot == INVALID_HANDLE_VALUE || !snapshot) return false;
    PROCESSENTRY32W entry = {}; entry.dwSize = sizeof(entry);
    bool stopped = CensusFirst(snapshot, &entry) != FALSE;
    if (stopped) {
        do {
            unsigned length = 0u;
            while (length < MAX_PATH && entry.szExeFile[length]) ++length;
            const int comparison = length < MAX_PATH ?
                CompareStringOrdinal(entry.szExeFile, -1, L"DOW2.exe", -1, TRUE) : 0;
            if (!comparison || comparison == CSTR_EQUAL) {
                stopped = false; break;
            }
        } while (CensusNext(snapshot, &entry));
        if (stopped && CensusLastError() != ERROR_NO_MORE_FILES) stopped = false;
    }
    return CensusClose(snapshot) && stopped;
}

#if !defined(LSS_LAUNCHER_FINAL_STAND)
// Hold the fixed LSS child relative to the context's already held root. This
// is observation only; ConfigurationService remains the sole INI owner.
typedef NTSTATUS (NTAPI *NtCreateFileFn)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
    PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
enum ParentState { kParentPresent, kParentAbsent, kParentUnsafe };
struct ParentHandle {
    HANDLE value;
    ParentHandle() : value(INVALID_HANDLE_VALUE) {}
    ~ParentHandle() { Close(); }
    void Close() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); value = INVALID_HANDLE_VALUE; }
private:
    ParentHandle(const ParentHandle&);
    ParentHandle& operator=(const ParentHandle&);
};

HANDLE HeldRoot(const lss_install::Context& context) {
    for (unsigned i = 0; i < context.directory_count; ++i)
        if (!strcmp(context.directory_paths[i], context.root_utf8)) return context.directories[i];
    return INVALID_HANDLE_VALUE;
}
bool SettingsPath(const lss_install::Context& context, char path[lss::kSettingsPathMax]) {
    static const char suffix[] = "\\LSS\\LSS.ini";
    const size_t count = strlen(context.root_utf8);
    if (!count || count + sizeof(suffix) > lss::kSettingsPathMax) return false;
    memcpy(path, context.root_utf8, count);
    memcpy(path + count, suffix, sizeof(suffix));
    return true;
}
bool ParentFinalPath(HANDLE parent, const lss_install::Context& context) {
    wchar_t root[MAX_PATH * 2], actual[MAX_PATH * 2 + 8], expected[MAX_PATH * 2 + 8];
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, context.root_utf8, -1,
                                      root, MAX_PATH * 2);
    if (!n || static_cast<unsigned>(n) + 8u > MAX_PATH * 2u + 8u) return false;
    expected[0] = L'\\'; expected[1] = L'\\'; expected[2] = L'?'; expected[3] = L'\\';
    memcpy(expected + 4, root, static_cast<size_t>(n - 1) * sizeof(wchar_t));
    const unsigned at = static_cast<unsigned>(n - 1) + 4u;
    expected[at] = L'\\'; expected[at + 1u] = L'L'; expected[at + 2u] = L'S';
    expected[at + 3u] = L'S'; expected[at + 4u] = 0;
    const DWORD length = GetFinalPathNameByHandleW(parent, actual, MAX_PATH * 2u + 8u,
                                                   FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    return length && length < MAX_PATH * 2u + 8u &&
        CompareStringOrdinal(actual, -1, expected, -1, TRUE) == CSTR_EQUAL;
}
ParentState OpenSettingsParent(const lss_install::Context& context, ParentHandle* parent) {
    if (!parent) return kParentUnsafe;
    parent->Close();
    HANDLE root = HeldRoot(context);
    BY_HANDLE_FILE_INFORMATION root_info = {};
    if (root == INVALID_HANDLE_VALUE || GetFileType(root) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(root, &root_info) ||
        !(root_info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (root_info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(root_info.nFileIndexHigh || root_info.nFileIndexLow)) return kParentUnsafe;
    const NtCreateFileFn create = reinterpret_cast<NtCreateFileFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile"));
    if (!create) return kParentUnsafe;
    wchar_t leaf[] = L"LSS";
    UNICODE_STRING name = {}; name.Buffer = leaf; name.Length = 3u * sizeof(wchar_t); name.MaximumLength = name.Length;
    OBJECT_ATTRIBUTES object = {}; object.Length = sizeof(object); object.RootDirectory = root;
    object.ObjectName = &name; object.Attributes = OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE;
    IO_STATUS_BLOCK io = {}; HANDLE handle = INVALID_HANDLE_VALUE;
    const NTSTATUS status = create(&handle, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        &object, &io, 0, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT, 0, 0);
    if (status == static_cast<NTSTATUS>(0xC0000034u)) return kParentAbsent; // STATUS_OBJECT_NAME_NOT_FOUND
    if (status < 0 || handle == INVALID_HANDLE_VALUE) return kParentUnsafe;
    parent->value = handle;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(info.nFileIndexHigh || info.nFileIndexLow) || info.dwVolumeSerialNumber != root_info.dwVolumeSerialNumber ||
        !ParentFinalPath(handle, context)) { parent->Close(); return kParentUnsafe; }
    return kParentPresent;
}
#endif

Refusal EngineRefusal(const char* why) {
    if (!strcmp(why, "INSTALL_BUSY") || !strcmp(why, "INSTALL_CONTEXT_THREAD_MISMATCH")) return kBusy;
    if (!strcmp(why, "RECOVERY_REQUIRED_DRY_RUN") || !strcmp(why, "RECOVERY_RESERVED_SETTINGS_OWNER"))
        return kPendingRecovery;
    if (!strncmp(why, "RECOVERY_", 9)) return kInvalidJournal;
    return kUnsafePathOrIdentity;
}
#if !defined(LSS_LAUNCHER_FINAL_STAND)
Refusal SettingsRefusal(lss::SettingsStatus status) {
    if (status == lss::CONFIG_RECOVERY_REQUIRED) return kSettingsRecoveryRequired;
    if (status == lss::CONFIG_FUTURE_VERSION || status == lss::CONFIG_MALFORMED) return kSettingsUnsupported;
    if (status == lss::CONFIG_CONFLICT) return kBusy;
    if (status == lss::CONFIG_UNSAFE_PATH || status == lss::CONFIG_UNREADABLE) return kUnsafePathOrIdentity;
    return kTransactionFailure;
}
bool CleanSettings(lss::SettingsStatus status) { return status == lss::CONFIG_OK || status == lss::CONFIG_ABSENT; }
bool ExistingSettingsOnly(lss::SettingsStatus status) {
    return status == lss::CONFIG_OK || status == lss::CONFIG_MALFORMED || status == lss::CONFIG_FUTURE_VERSION;
}
#endif

} // namespace

#ifdef LSS_INSTALL_TESTING
void SetCensusTestApi(const CensusTestApi* api) {
    g_have_census = api && api->snapshot && api->first && api->next && api->close && api->last_error;
    if (g_have_census) g_census = *api;
    else g_census = CensusTestApi();
}
#endif

Session::Session() : context_(), open_(false) {}
Session::~Session() { Close(this); }

bool Open(Session* session, const wchar_t* game_root, Result* result) {
    if (!session || !result || !game_root || session->open_) return Fail(result, kInvalidArgument);
    if (!CanonicalRoot(game_root)) return Fail(result, kUnsafePathOrIdentity);
    char why[128] = {};
    if (!lss_install::OpenCompiledContextW(&session->context_, game_root, why, sizeof(why)))
        return Fail(result, EngineRefusal(why));
    session->open_ = true;
    return Success(result);
}
void Close(Session* session) {
    if (!session || !session->open_) return;
    char why[128] = {};
    // A wrong thread must leave the context and all held handles untouched.
    if (lss_install::CloseCompiledContext(&session->context_, why, sizeof(why))) session->open_ = false;
}

bool Recover(Session* session, bool read_only, Result* result) {
    if (!session || !result || !session->open_) return Fail(result, kInvalidArgument);
    lss_install::Context& context = session->context_;
    if (!Owner(context)) return Fail(result, kBusy);
    if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable);
#if defined(LSS_LAUNCHER_FINAL_STAND)
    char why[128] = {};
    if (!lss_install::RecoverCompiled(&context, read_only, why, sizeof(why)))
        return Fail(result, EngineRefusal(why), kNoFileIndex, true);
#else
    char path[lss::kSettingsPathMax];
    if (!SettingsPath(context, path)) return Fail(result, kUnsafePathOrIdentity);
    char why[128] = {};
    const bool package_clean = lss_install::RecoverCompiled(&context, true, why, sizeof(why));
    const bool package_pending = !package_clean && !strcmp(why, "RECOVERY_REQUIRED_DRY_RUN");
    if (!package_clean && !package_pending) return Fail(result, EngineRefusal(why), kNoFileIndex, true);

    ParentHandle parent;
    ParentState parent_state = OpenSettingsParent(context, &parent);
    if (parent_state == kParentUnsafe) return Fail(result, kUnsafePathOrIdentity, kConfigIndex, package_pending);
    lss::ConfigurationService service(path);
    lss::SettingsStatus settings = parent_state == kParentPresent ? service.Load(0) : lss::CONFIG_ABSENT;
    const bool settings_pending = settings == lss::CONFIG_RECOVERY_REQUIRED;
    if (!CleanSettings(settings) && !ExistingSettingsOnly(settings) && !settings_pending)
        return Fail(result, SettingsRefusal(settings), kConfigIndex, package_pending);
    if (package_pending && settings_pending) return Fail(result, kPendingRecovery, kNoFileIndex, true);
    if (read_only && package_pending) return Fail(result, kPendingRecovery, kNoFileIndex, true);
    if (read_only && settings_pending) return Fail(result, kSettingsRecoveryRequired, kConfigIndex, true);

    if (package_pending) {
        // Let the transaction owner release/remove any directory it created.
        parent.Close();
        if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable, kNoFileIndex, true);
        why[0] = 0;
        if (!lss_install::RecoverCompiled(&context, false, why, sizeof(why)))
            return Fail(result, EngineRefusal(why), kNoFileIndex, true);
        parent_state = OpenSettingsParent(context, &parent);
        if (parent_state == kParentUnsafe) return Fail(result, kUnsafePathOrIdentity, kConfigIndex);
        settings = parent_state == kParentPresent ? service.Load(0) : lss::CONFIG_ABSENT;
        // A newly appeared configuration journal belongs to its owner. Do not
        // combine this with package cleanup in the same recovery call.
        if (settings == lss::CONFIG_RECOVERY_REQUIRED) return Fail(result, kSettingsRecoveryRequired, kConfigIndex, true);
        if (!CleanSettings(settings) && !ExistingSettingsOnly(settings))
            return Fail(result, SettingsRefusal(settings), kConfigIndex);
    } else if (settings_pending) {
        if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable, kConfigIndex, true);
        lss::SettingsRecoveryOutcome outcome;
        settings = service.Recover(&outcome);
        if (settings != lss::CONFIG_OK) return Fail(result, SettingsRefusal(settings), kConfigIndex, true);
        settings = service.Load(0);
        if (!CleanSettings(settings) && !ExistingSettingsOnly(settings))
            return Fail(result, SettingsRefusal(settings), kConfigIndex, settings == lss::CONFIG_RECOVERY_REQUIRED);
    }
#endif
    return Success(result);
}

namespace {

const unsigned kStageFileLimit = 128u * 1024u * 1024u;

#if defined(LSS_LAUNCHER_FINAL_STAND)
bool InspectRawSettings(lss_install::Context& context, bool* exists, Result* result) {
    char hash[lss_install::kHashChars], why[128] = {};
    if (!lss_install::Inspect(&context, kConfigIndex, exists, hash, nullptr, why, sizeof(why)))
        return Fail(result, kUnsafePathOrIdentity, kConfigIndex);
    return true;
}
#endif

bool ValidateReleaseFiles(const CompiledRelease& release, const CompiledStageFile* out[kPayloadCount], Result* result) {
    if (release.manifest != kConsumerManifest || !release.generation || !release.files ||
        release.file_count != kPayloadCount)
        return Fail(result, kUnsupportedManifestOrRelease);
    for (unsigned i = 0; i < kPayloadCount; ++i) out[i] = nullptr;
    for (unsigned i = 0; i < release.file_count; ++i) {
        const CompiledStageFile& file = release.files[i];
        if (!PayloadIndex(file.file_index) || out[file.file_index] ||
            file.byte_count > kStageFileLimit || !IsUpperHex(file.sha256, 64u))
            return Fail(result, kStageIdentityMismatch, file.file_index);
        out[file.file_index] = &file;
    }
    return true;
}

bool InspectContext(lss_install::Context& context, const InspectionPolicy& policy,
                    Inspection* inspection, Result* result) {
    if (!Owner(context)) return Fail(result, kBusy);
    if (!policy.release) return Fail(result, kUnsupportedManifestOrRelease);
    const CompiledStageFile* expected[kPayloadCount] = {};
    if (!ValidateReleaseFiles(*policy.release, expected, result)) return false;
    if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable);

#if !defined(LSS_LAUNCHER_FINAL_STAND)
    char path[lss::kSettingsPathMax];
    if (!SettingsPath(context, path)) return Fail(result, kUnsafePathOrIdentity);
#endif
    char why[128] = {};
    const bool package_clean = lss_install::RecoverCompiled(&context, true, why, sizeof(why));
    const bool package_pending = !package_clean && !strcmp(why, "RECOVERY_REQUIRED_DRY_RUN");
    if (!package_clean && !package_pending) {
        return Fail(result, EngineRefusal(why), kNoFileIndex, true);
    }

    Inspection report = {};
    report.first_drift_index = kNoFileIndex;
#if defined(LSS_LAUNCHER_FINAL_STAND)
    if (package_pending) return Fail(result, kPendingRecovery, kNoFileIndex, true);
    bool settings_present = false;
    if (!InspectRawSettings(context, &settings_present, result)) return false;
    report.settings = settings_present ? kSettingsPresent : kSettingsAbsent;
#else
    ParentHandle parent;
    const ParentState parent_state = OpenSettingsParent(context, &parent);
    if (parent_state == kParentUnsafe)
        return Fail(result, kUnsafePathOrIdentity, kConfigIndex, package_pending);
    lss::ConfigurationService service(path); lss::SettingsReport settings_report = {};
    const lss::SettingsStatus settings = parent_state == kParentPresent ?
        service.Load(&settings_report) : lss::CONFIG_ABSENT;
    const bool settings_pending = settings == lss::CONFIG_RECOVERY_REQUIRED;
    if (!CleanSettings(settings) && !ExistingSettingsOnly(settings) && !settings_pending)
        return Fail(result, SettingsRefusal(settings), kConfigIndex, package_pending);
    if (package_pending) return Fail(result, kPendingRecovery, kNoFileIndex, true);
    if (settings_pending) return Fail(result, kSettingsRecoveryRequired, kConfigIndex, true);
    if (settings == lss::CONFIG_ABSENT) report.settings = kSettingsAbsent;
    else if (settings == lss::CONFIG_MALFORMED || settings == lss::CONFIG_FUTURE_VERSION)
        report.settings = kSettingsInvalid;
    else report.settings = kSettingsPresent;
    report.defaulted_fields = settings_report.defaulted_fields;
    report.defaulted_groups = settings_report.defaulted_groups;
    report.pending_groups = settings_report.pending_groups;
#endif

    if (!lss_install::SelectConsumerManifest(&context, why, sizeof(why)))
        return Fail(result, EngineRefusal(why));

    for (unsigned index = 0; index < kPayloadCount; ++index) {
        bool exists = false;
        char actual[lss_install::kHashChars] = {};
        why[0] = 0;
        if (!lss_install::Inspect(&context, index, &exists, actual, 0, why, sizeof(why)))
            return Fail(result, kUnsafePathOrIdentity, index);
        ++report.package_files_checked;
        if (exists) ++report.package_files_present;
        const bool match = exists && strcmp(actual, expected[index]->sha256) == 0;
        if (match) {
            ++report.package_files_matching;
        } else {
            if (!report.package_files_mismatched) report.first_drift_index = index;
            ++report.package_files_mismatched;
        }
        if (index == kLauncherIndex) {
            report.launcher_present = exists;
            report.launcher_matches = match;
        }
    }
    *inspection = report;
    return Success(result);
}

bool StageRelativePath(const wchar_t* relative) {
    if (!relative || !*relative || *relative == L'\\' || *relative == L'/') return false;
    unsigned component = 0u;
    wchar_t prior = 0;
    for (unsigned i = 0; ; ++i) {
        if (i >= MAX_PATH * 2u) return false;
        const wchar_t ch = relative[i];
        if (!ch || ch == L'\\' || ch == L'/') {
            if (!component || prior == L'.' || prior == L' ') return false;
            if (!ch) return true;
            component = 0u;
        } else {
            if (ch < 32 || ch == L':' || ch == L'*' || ch == L'?' || ch == L'"' ||
                ch == L'<' || ch == L'>' || ch == L'|') return false;
            ++component;
        }
        prior = ch;
    }
}

bool StagePath(const wchar_t* root, const wchar_t* relative, wchar_t out[MAX_PATH * 2 + 8]) {
    if (!CanonicalRoot(root) || !StageRelativePath(relative)) return false;
    size_t root_length = wcslen(root);
    while (root_length > 3u && root[root_length - 1u] == L'\\') --root_length;
    const size_t relative_length = wcslen(relative);
    const bool separator = root[root_length - 1u] != L'\\';
    if (4u + root_length + (separator ? 1u : 0u) + relative_length + 1u > MAX_PATH * 2u + 8u)
        return false;
    out[0] = L'\\'; out[1] = L'\\'; out[2] = L'?'; out[3] = L'\\';
    memcpy(out + 4u, root, root_length * sizeof(wchar_t));
    size_t position = 4u + root_length;
    if (separator) out[position++] = L'\\';
    for (size_t i = 0; i < relative_length; ++i)
        out[position++] = relative[i] == L'/' ? L'\\' : relative[i];
    out[position] = 0;
    for (wchar_t* p = out + 7u; *p; ++p) {
        if (*p != L'\\') continue;
        *p = 0;
        const DWORD attributes = GetFileAttributesW(out);
        *p = L'\\';
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    }
    return true;
}

bool OnlyDefaultStream(const wchar_t* path) {
    WIN32_FIND_STREAM_DATA stream;
    HANDLE find = FindFirstStreamW(path, FindStreamInfoStandard, &stream, 0);
    if (find == INVALID_HANDLE_VALUE) return false;
    bool ok = !wcscmp(stream.cStreamName, L"::$DATA");
    if (ok && FindNextStreamW(find, &stream)) ok = false;
    else if (ok && GetLastError() != ERROR_HANDLE_EOF) ok = false;
    return FindClose(find) && ok;
}

class StagePayloads {
public:
    StagePayloads() = default;
    ~StagePayloads() {
        for (unsigned i = 0; i < kPathCount; ++i)
            if (owned_[i]) HeapFree(GetProcessHeap(), 0, owned_[i]);
    }
    const void* bytes(unsigned index) const { return data_[index]; }
    bool Read(const StageIdentity& stage, const CompiledStageFile& file) {
        if (stage.payloads) {
            if (file.file_index >= stage.payload_count) return false;
            const auto& payload = stage.payloads[file.file_index];
            if (!Matches(payload.bytes, payload.byte_count, file)) return false;
            data_[file.file_index] = payload.bytes;
            return true;
        }
        wchar_t path[MAX_PATH * 2 + 8], actual[MAX_PATH * 2 + 8];
        if (!StagePath(stage.root, file.stage_relative_path, path)) return false;
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, 0);
        if (h == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info = {};
        LARGE_INTEGER length = {};
        const DWORD name_length = GetFinalPathNameByHandleW(h, actual, MAX_PATH * 2u + 8u,
                                                            FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        bool ok = GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
            info.nNumberOfLinks == 1u && !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY |
            FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_COMPRESSED |
            FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_TEMPORARY)) &&
            name_length && name_length < MAX_PATH * 2u + 8u &&
            CompareStringOrdinal(actual, -1, path, -1, TRUE) == CSTR_EQUAL &&
            GetFileSizeEx(h, &length) && length.QuadPart >= 0 &&
            static_cast<unsigned long long>(length.QuadPart) == file.byte_count &&
            OnlyDefaultStream(path);
        const unsigned size = static_cast<unsigned>(file.byte_count);
        unsigned char* data = ok ? static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, size ? size : 1u)) : 0;
        if (ok && !data) ok = false;
        unsigned offset = 0u;
        while (ok && offset < size) {
            DWORD got = 0u;
            if (!ReadFile(h, data + offset, size - offset, &got, 0) || !got) ok = false;
            else offset += got;
        }
        if (ok) ok = Matches(data, size, file);
        if (!CloseHandle(h)) ok = false;
        if (!ok) { if (data) HeapFree(GetProcessHeap(), 0, data); return false; }
        data_[file.file_index] = data;
        owned_[file.file_index] = data;
        return true;
    }
private:
    static bool Matches(const void* bytes, unsigned count, const CompiledStageFile& file) {
        char hash[lss_install::kHashChars] = {};
        return bytes && count == file.byte_count && lss_install::HashBytes(bytes, count, hash) &&
            !strcmp(hash, file.sha256);
    }
    StagePayloads(const StagePayloads&);
    StagePayloads& operator=(const StagePayloads&);
    const void* data_[kPathCount] = {};
    void* owned_[kPathCount] = {};
};

bool EnsureConfiguration(lss_install::Context& context, Result* result) {
#if defined(LSS_LAUNCHER_FINAL_STAND)
    // The runtime owns this INI. Installation needs no defaults written here.
    static_cast<void>(context);
#else
    if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable);
    char path[lss::kSettingsPathMax];
    if (!SettingsPath(context, path)) return Fail(result, kUnsafePathOrIdentity, kConfigIndex);
    ParentHandle parent;
    if (OpenSettingsParent(context, &parent) != kParentPresent)
        return Fail(result, kUnsafePathOrIdentity, kConfigIndex);
    lss::ConfigurationService service(path);
    lss::SettingsStatus status = service.Load(0);
    if (status == lss::CONFIG_ABSENT) {
#if defined(LSS_ENABLE_DEVELOPMENT_PROFILE) && LSS_ENABLE_DEVELOPMENT_PROFILE
        const lss::SettingsSeedProfile profile = lss::SETTINGS_DEVELOPMENT;
#else
        const lss::SettingsSeedProfile profile = lss::SETTINGS_RELEASE;
#endif
        const lss::LastStandSettings defaults = lss::DefaultLastStandSettings(profile);
        status = service.Commit(defaults, service.revision(), 0);
    }
    if (!ExistingSettingsOnly(status))
        return Fail(result, SettingsRefusal(status), kConfigIndex,
                    status == lss::CONFIG_RECOVERY_REQUIRED);
#endif
    return Success(result);
}

// Protect unchanged owned files only for this operation. The context may be
// reused for a later operation on the same thread after these handles close.
class ScopedProtectedInputs {
public:
    explicit ScopedProtectedInputs(lss_install::Context& context)
        : context_(context), first_(context.protected_count) {}
    ~ScopedProtectedInputs() {
        while (context_.protected_count > first_)
            CloseHandle(context_.protected_files[--context_.protected_count]);
    }
private:
    ScopedProtectedInputs(const ScopedProtectedInputs&);
    ScopedProtectedInputs& operator=(const ScopedProtectedInputs&);
    lss_install::Context& context_;
    unsigned first_;
};

bool ApplyPackage(lss_install::Context& context, const lss_install::Plan& plan, Result* result) {
    if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable);
    char why[128] = {};
    if (lss_install::Apply(&context, &plan, false, why, sizeof(why))) return true;
    char recovery_why[128] = {};
    const bool clean = lss_install::RecoverCompiled(&context, true, recovery_why, sizeof(recovery_why));
    return Fail(result, kTransactionFailure, kNoFileIndex, !clean);
}

bool FinishIdleCleanup(lss_install::Context& context, Result* result) {
    char why[128] = {};
    if (!lss_install::ClearIdleStateMarker(&context, why, sizeof(why)))
        return Fail(result, EngineRefusal(why));
    lss_install::CleanupLegacyStateDirectory(&context);
    return Success(result);
}

#if !defined(LSS_PUBLIC_ROOT) && !defined(LSS_INSTALL_TESTING) && !defined(LSS_PACKAGE_LIFECYCLE_FIXTURE)
lss_network::InviteModTarget CurrentInstallModTarget() {
#if defined(LSS_LAUNCHER_FINAL_STAND)
    return lss_network::InviteModTarget::kLssFs;
#else
    return lss_network::InviteModTarget::kLss;
#endif
}

std::wstring InstalledLauncherPathFromContext(const lss_install::Context& context) {
    wchar_t root_wide[MAX_PATH * 2u] = {};
    if (!lss_install::StrictUtf8ToWide(context.root_utf8, root_wide, ARRAYSIZE(root_wide))) {
        return {};
    }
    std::wstring path(root_wide);
    if (path.empty()) return {};
    if (path.back() != L'\\') path += L'\\';
    const char* relative = InstallPath(kLauncherIndex);
    if (!relative || !*relative) return {};
    for (const char* p = relative; *p; ++p) {
        path += (*p == '/') ? L'\\' : static_cast<wchar_t>(static_cast<unsigned char>(*p));
    }
    return path;
}
#endif

void RegisterInstalledUriProtocol(const lss_install::Context& context) {
#if !defined(LSS_PUBLIC_ROOT) && !defined(LSS_INSTALL_TESTING) && !defined(LSS_PACKAGE_LIFECYCLE_FIXTURE)
    const std::wstring exe_path = InstalledLauncherPathFromContext(context);
    if (!exe_path.empty()) {
        (void)lss_launcher::EnsureUriProtocolRegistered(CurrentInstallModTarget(), exe_path);
    }
#else
    static_cast<void>(context);
#endif
}

void UnregisterInstalledUriProtocol(const lss_install::Context& context) {
#if !defined(LSS_PUBLIC_ROOT) && !defined(LSS_INSTALL_TESTING) && !defined(LSS_PACKAGE_LIFECYCLE_FIXTURE)
    const std::wstring exe_path = InstalledLauncherPathFromContext(context);
    if (!exe_path.empty()) {
        (void)lss_launcher::UnregisterUriProtocolIfOwned(CurrentInstallModTarget(), exe_path);
    }
#else
    static_cast<void>(context);
#endif
}

#if !defined(LSS_LAUNCHER_FINAL_STAND)
struct SettingsRemoval {
    lss::SettingsObservation current;
};

bool ObserveSettingsForRemoval(lss::ConfigurationService& service, SettingsRemoval* observed,
                               bool recover_current, Result* result) {
    lss::SettingsStatus status = service.ObserveForRemoval(&observed->current);
    if (status == lss::CONFIG_RECOVERY_REQUIRED && recover_current) {
        lss::SettingsRecoveryOutcome outcome;
        status = service.Recover(&outcome);
        if (status == lss::CONFIG_OK) status = service.ObserveForRemoval(&observed->current);
    }
    if (status != lss::CONFIG_OK && status != lss::CONFIG_ABSENT)
        return Fail(result, SettingsRefusal(status), kConfigIndex,
                    status == lss::CONFIG_RECOVERY_REQUIRED);
    return true;
}

bool RemoveObservedSettings(lss::ConfigurationService& service, const SettingsRemoval& observed, Result* result) {
    lss::SettingsStatus status = service.RemoveSettings(observed.current);
    if (status != lss::CONFIG_OK && status != lss::CONFIG_ABSENT)
        return Fail(result, status == lss::CONFIG_CONFLICT ? kSettingsIdentityChanged : SettingsRefusal(status),
                    kConfigIndex, status == lss::CONFIG_RECOVERY_REQUIRED);
    return true;
}
#endif

} // namespace

bool RecoverForWrite(Session* session, Result* result) {
    if (Recover(session, false, result)) return true;
    if (result->refusal != kInvalidJournal) return false;
    char why[128] = {};
    lss_install::Context& context = session->context_;
    if (!lss_install::ResetAbortedTransaction(&context, why, sizeof(why)))
        return Fail(result, EngineRefusal(why), kNoFileIndex, true);
    return Recover(session, false, result);
}

bool Inspect(Session* session, const InspectionPolicy& policy, Inspection* inspection, Result* result) {
    if (!session || !inspection || !result || !session->open_) return Fail(result, kInvalidArgument);
    return InspectContext(session->context_, policy, inspection, result);
}

bool Install(Session* session, const StageIdentity& package, Result* result, InstallIntent intent) {
#if defined(LSS_LAUNCHER_FINAL_STAND)
    const bool valid_source = package.payloads && !package.root && package.payload_count == kPathCount;
#else
    const bool valid_source = package.payloads
        ? !package.root && package.payload_count == kPathCount
        : package.root && !package.payload_count;
#endif
    if (!session || !result || !session->open_ || !package.release || !valid_source ||
        (intent != kInstallNormally && intent != kRepairCurrent))
        return Fail(result, kInvalidArgument);
    if (!Owner(session->context_)) return Fail(result, kBusy);
    const CompiledRelease& release = *package.release;
    if (package.root && !CanonicalRoot(package.root)) return Fail(result, kUnsupportedManifestOrRelease);
    const CompiledStageFile* files[kPayloadCount] = {};
    if (!ValidateReleaseFiles(release, files, result)) return false;
    for (unsigned i = 0; i < kPayloadCount; ++i) {
        if (!StageRelativePath(files[i]->stage_relative_path))
            return Fail(result, kStageIdentityMismatch, i);
    }
    if (!RecoverForWrite(session, result)) return false;
    lss_install::Context& context = session->context_;
    char why[128] = {};
    if (!lss_install::SelectConsumerManifest(&context, why, sizeof(why)))
        return Fail(result, EngineRefusal(why));

#if defined(LSS_LAUNCHER_FINAL_STAND)
    const auto& patch_file = *files[kBorrowedPatchIndex];
    if (!patch_file.byte_count || patch_file.byte_count > 16u * 1024u * 1024u)
        return Fail(result, kStageIdentityMismatch, kBorrowedPatchIndex);
    const unsigned patch_bytes = static_cast<unsigned>(patch_file.byte_count);
    std::unique_ptr<unsigned char[]> patch(new (std::nothrow) unsigned char[patch_bytes]);
    if (!patch) return Fail(result, kTransactionFailure, kBorrowedPatchIndex);
    ScopedProtectedInputs stock(context);
    if (!lss_install::SnapshotFinalStandInputs(&context, patch.get(), patch_bytes, patch_file.sha256))
        return Fail(result, kOriginalMissingOrChanged);
    lss_install::Payload resolved[kPathCount];
    memcpy(resolved, package.payloads, sizeof(resolved));
    resolved[kBorrowedPatchIndex] = {patch.get(), patch_bytes};
    const StageIdentity stage{nullptr, package.release, resolved, kPathCount};
#else
    const StageIdentity& stage = package;
#endif

    lss_install::Plan plan = {};
    StagePayloads payloads;
    ScopedProtectedInputs protected_inputs(context);
    for (unsigned index = 0; index < kPayloadCount; ++index) {
        const CompiledStageFile& file = *files[index];
        bool exists = false;
        char actual[lss_install::kHashChars] = {};
        why[0] = 0;
        if (!lss_install::Inspect(&context, index, &exists, actual, 0, why, sizeof(why)))
            return Fail(result, kUnsafePathOrIdentity, index);
        if (exists && strcmp(actual, file.sha256) == 0) {
            if (!lss_install::ProtectUnchanged(&context, index, actual, why, sizeof(why)))
                return Fail(result, kOwnedFileDrift, index);
            continue;
        }
        if (!payloads.Read(stage, file)) return Fail(result, kStageIdentityMismatch, index);
        lss_install::Action& action = plan.action[plan.action_count];
        action.index = index;
        action.kind = lss_install::kReplace;
        action.before_exists = exists ? 1u : 0u;
        if (exists) memcpy(action.before_hash, actual, sizeof(action.before_hash));
        memcpy(action.after_hash, file.sha256, sizeof(action.after_hash));
        plan.payload[plan.action_count].bytes = payloads.bytes(index);
        plan.payload[plan.action_count].byte_count = static_cast<unsigned>(file.byte_count);
        ++plan.action_count;
    }
    if (plan.action_count && !ApplyPackage(context, plan, result)) return false;
    if (!FinishIdleCleanup(context, result)) return false;
    if (!EnsureConfiguration(context, result)) return false;
    RegisterInstalledUriProtocol(context);
    return true;
}

bool Uninstall(Session* session, RetentionChoice choice, Result* result, const CompiledRelease*) {
    if (!session || !result || !session->open_ ||
        (choice != kKeepSettings && choice != kDeleteSettings)) return Fail(result, kInvalidArgument);
    lss_install::Context& context = session->context_;
    if (!Owner(context)) return Fail(result, kBusy);
    if (!RecoverForWrite(session, result)) return false;
    char why[128] = {};
    if (!lss_install::SelectConsumerManifest(&context, why, sizeof(why)))
        return Fail(result, EngineRefusal(why));

    lss_install::Plan plan = {};
    for (unsigned index = 0; index < kPayloadCount; ++index) {
        bool exists = false;
        char actual[lss_install::kHashChars] = {};
        why[0] = 0;
        if (!lss_install::Inspect(&context, index, &exists, actual, 0, why, sizeof(why)))
            return Fail(result, kUnsafePathOrIdentity, index);
        if (!exists) continue;
        lss_install::Action& action = plan.action[plan.action_count++];
        action.index = index;
        action.kind = lss_install::kRemove;
        action.before_exists = 1u;
        memcpy(action.before_hash, actual, sizeof(action.before_hash));
    }

    if (choice == kDeleteSettings) {
#if defined(LSS_LAUNCHER_FINAL_STAND)
        if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable, kConfigIndex);
        if (!lss_install::RemoveFinalStandSettings(&context))
            return Fail(result, kSettingsIdentityChanged, kConfigIndex);
#else
        char path[lss::kSettingsPathMax];
        if (!SettingsPath(context, path)) return Fail(result, kUnsafePathOrIdentity, kConfigIndex);
        lss::ConfigurationService service(path); SettingsRemoval observed = {};
        if (!ObserveSettingsForRemoval(service, &observed, true, result)) return false;
        if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable, kConfigIndex);
        if (!RemoveObservedSettings(service, observed, result)) return false;
#endif
    }
    if (plan.action_count && !ApplyPackage(context, plan, result)) return false;
#if defined(LSS_LAUNCHER_FINAL_STAND)
    if (!GameStopped()) return Fail(result, kGameRunningOrCensusUnavailable);
    {
        wchar_t root_wide[MAX_PATH * 2u] = {};
        if (!lss_install::StrictUtf8ToWide(context.root_utf8, root_wide, ARRAYSIZE(root_wide)) ||
            !lss::final_stand::RemoveStagedNativeFinalStandDataTree(root_wide)) {
            return Fail(result, kUnsafePathOrIdentity);
        }
    }
#endif
    if (!FinishIdleCleanup(context, result)) return false;
    UnregisterInstalledUriProtocol(context);
    return true;
}

} // namespace lss_package_install
