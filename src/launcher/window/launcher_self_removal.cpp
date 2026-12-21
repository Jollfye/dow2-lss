#include "launcher_self_removal.h"

#include "../install/uri_protocol_registration.h"

#include <windows.h>
#include <objbase.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <vector>

namespace lss_launcher {
namespace {

constexpr wchar_t kWorkerMode[] = L"--lss-launcher-maintenance-worker";
constexpr wchar_t kWorkerPrefix[] = L"LastStandLauncher-";
constexpr wchar_t kWorkerName[] = L"launcher.exe";
constexpr size_t kPathLimit = 2 * MAX_PATH;
constexpr unsigned kLauncherSizeLimit = 128u * 1024u * 1024u;
constexpr DWORD kRequestVersion = 1;

class Handle {
public:
    explicit Handle(HANDLE value = nullptr) : value_(value) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    HANDLE get() const { return value_; }
    explicit operator bool() const { return value_ && value_ != INVALID_HANDLE_VALUE; }
    void close() {
        if (*this) CloseHandle(value_);
        value_ = nullptr;
    }

private:
    HANDLE value_;
};

struct FileIdentity {
    DWORD volume, index_high, index_low;
};

struct WorkerRequest {
    DWORD version;
    DWORD delete_settings;
    DWORD feedback;
    FileIdentity image;
    wchar_t game_root[kPathLimit];
    char launcher_sha256[65];
};

bool ReadFileIdentity(HANDLE file, FileIdentity& identity) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    identity = {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
    return true;
}

bool SameFile(const FileIdentity& a, const FileIdentity& b) {
    return a.volume == b.volume && a.index_high == b.index_high && a.index_low == b.index_low;
}

bool ValidDigest(const char* digest) {
    if (!digest || std::strlen(digest) != 64) return false;
    return std::all_of(digest, digest + 64, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    });
}

bool ValidRequest(const LauncherRemovalRequest& request) {
    return (!request.feedback || *request.feedback < LauncherLanguage::Count) &&
        request.game_root.size() > 3 && request.game_root.size() < kPathLimit &&
        request.game_root[1] == L':' && request.game_root[2] == L'\\' &&
        request.game_root.find(L'\0') == std::wstring::npos;
}

std::wstring TempDirectory() {
    wchar_t path[kPathLimit]{};
    const DWORD length = GetTempPathW(ARRAYSIZE(path), path);
    if (!length || length >= ARRAYSIZE(path)) return {};
    if (length > 3 && path[length - 1] == L'\\') path[length - 1] = 0;
    Handle directory(CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                 nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!directory || !GetFileInformationByHandle(directory.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) !=
            FILE_ATTRIBUTE_DIRECTORY) return {};
    const DWORD final_length = GetFinalPathNameByHandleW(directory.get(), path, ARRAYSIZE(path), FILE_NAME_NORMALIZED);
    if (final_length < 7 || final_length >= ARRAYSIZE(path) || path[5] != L':' || path[6] != L'\\') return {};
    std::wstring result(path + 4);
    if (result.back() != L'\\') result += L'\\';
    return result;
}

bool TempIsUnderGameRoot(const std::wstring& temp, const std::wstring& game_root) {
    const size_t length = game_root.back() == L'\\' ? game_root.size() - 1 : game_root.size();
    return temp.size() > length && temp[length] == L'\\' &&
        CompareStringOrdinal(temp.c_str(), static_cast<int>(length), game_root.c_str(),
                             static_cast<int>(length), TRUE) == CSTR_EQUAL;
}

bool CreatePrivateDirectory(const std::wstring& path) {
    HANDLE raw_token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token)) return false;
    const Handle token(raw_token);
    alignas(TOKEN_USER) unsigned char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    if (!GetTokenInformation(token.get(), TokenUser, buffer, sizeof(buffer), &size)) return false;
    wchar_t* sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &sid)) return false;
    const std::wstring dacl = std::wstring(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;") + sid + L')';
    LocalFree(sid);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(), SDDL_REVISION_1,
                                                              &descriptor, nullptr)) return false;
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
    const bool created = CreateDirectoryW(path.c_str(), &security) != 0;
    LocalFree(descriptor);
    return created;
}

std::wstring RunningImagePath() {
    wchar_t path[kPathLimit]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return length && length < ARRAYSIZE(path) ? std::wstring(path, length) : std::wstring();
}

bool WriteBytes(HANDLE file, const void* bytes, DWORD size) {
    DWORD written = 0;
    return WriteFile(file, bytes, size, &written, nullptr) && written == size;
}

bool ReadBytes(HANDLE file, void* bytes, DWORD size) {
    auto* output = static_cast<unsigned char*>(bytes);
    while (size) {
        DWORD read = 0;
        if (!ReadFile(file, output, size, &read, nullptr) || !read) return false;
        output += read;
        size -= read;
    }
    return true;
}

bool VerifyCopy(HANDLE file, const unsigned char* expected, unsigned size, FileIdentity& identity) {
    LARGE_INTEGER length{};
    if (!ReadFileIdentity(file, identity) || !GetFileSizeEx(file, &length) || length.QuadPart != size) return false;
    std::array<unsigned char, 64 * 1024> buffer{};
    for (unsigned offset = 0; offset < size;) {
        const unsigned chunk = std::min<unsigned>(buffer.size(), size - offset);
        if (!ReadBytes(file, buffer.data(), chunk) || std::memcmp(buffer.data(), expected + offset, chunk)) return false;
        offset += chunk;
    }
    return true;
}

bool IsWorkerDirectoryName(const wchar_t* leaf) {
    constexpr size_t prefix_length = ARRAYSIZE(kWorkerPrefix) - 1;
    if (std::wcslen(leaf) != prefix_length + 38 || leaf[prefix_length] != L'{' ||
        std::wcsncmp(leaf, kWorkerPrefix, prefix_length)) return false;
    GUID guid{};
    return SUCCEEDED(CLSIDFromString(leaf + prefix_length, &guid));
}

bool SameImageBytes(HANDLE running, HANDLE candidate) {
    LARGE_INTEGER source_size{}, candidate_size{}, start{};
    if (!GetFileSizeEx(running, &source_size) || source_size.QuadPart <= 0 ||
        source_size.QuadPart > kLauncherSizeLimit || !GetFileSizeEx(candidate, &candidate_size) ||
        source_size.QuadPart != candidate_size.QuadPart || !SetFilePointerEx(running, start, nullptr, FILE_BEGIN))
        return false;
    std::array<unsigned char, 64 * 1024> source{}, copy{};
    for (auto remaining = source_size.QuadPart; remaining;) {
        const DWORD chunk = static_cast<DWORD>(std::min<LONGLONG>(source.size(), remaining));
        if (!ReadBytes(running, source.data(), chunk) || !ReadBytes(candidate, copy.data(), chunk) ||
            std::memcmp(source.data(), copy.data(), chunk)) return false;
        remaining -= chunk;
    }
    return true;
}

void RemoveIdleCopy(const std::wstring& directory, HANDLE running) {
    Handle folder(CreateFileW(directory.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                              nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!folder || !GetFileInformationByHandle(folder.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) !=
            FILE_ATTRIBUTE_DIRECTORY) return;
    const std::wstring path = directory + L'\\' + kWorkerName;
    Handle candidate(CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FileIdentity identity{};
    if (!candidate || !ReadFileIdentity(candidate.get(), identity) || !SameImageBytes(running, candidate.get()))
        return;
    FILE_DISPOSITION_INFO disposition{TRUE};
    if (!SetFileInformationByHandle(candidate.get(), FileDispositionInfo, &disposition, sizeof(disposition))) return;
    candidate.close();
    SetFileInformationByHandle(folder.get(), FileDispositionInfo, &disposition, sizeof(disposition));
}

void ReapIdleWorkers() {
    const std::wstring temp = TempDirectory();
    if (temp.empty()) return;
    WIN32_FIND_DATAW entry{};
    const HANDLE scan = FindFirstFileW((temp + kWorkerPrefix + L'*').c_str(), &entry);
    if (scan == INVALID_HANDLE_VALUE) return;
    const std::wstring source = RunningImagePath();
    const Handle running(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (running) {
        do {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !IsWorkerDirectoryName(entry.cFileName))
                continue;
            RemoveIdleCopy(temp + entry.cFileName, running.get());
        } while (FindNextFileW(scan, &entry));
    }
    FindClose(scan);
}

bool StartWorker(const std::wstring& path, HANDLE parent, HANDLE request) {
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes) return false;
    std::vector<unsigned char> storage(bytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) return false;
    HANDLE inherited[] = {parent, request};
    bool started = false;
    if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                  sizeof(inherited), nullptr, nullptr)) {
        std::wstring command = std::wstring(kWorkerName) + L' ' + kWorkerMode + L' ' +
            std::to_wstring(reinterpret_cast<UINT_PTR>(parent)) + L' ' +
            std::to_wstring(reinterpret_cast<UINT_PTR>(request));
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION process{};
        started = CreateProcessW(path.c_str(), &command[0], nullptr, nullptr, TRUE,
                                 EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                                 &startup.StartupInfo, &process) != 0;
        if (started) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
    }
    DeleteProcThreadAttributeList(attributes);
    return started;
}

HANDLE ParseHandle(const wchar_t* argument) {
    for (const wchar_t* c = argument; *c; ++c) if (*c < L'0' || *c > L'9') return nullptr;
    const auto value = std::wcstoull(argument, nullptr, 10);
    if (!value || value >= static_cast<UINT_PTR>(-1)) return nullptr;
    HANDLE handle = reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(value));
    DWORD flags = 0;
    return GetHandleInformation(handle, &flags) && (flags & HANDLE_FLAG_INHERIT) ? handle : nullptr;
}

} // namespace

bool ScheduleLauncherSelfRemoval(const LauncherRemovalRequest& request,
                                 const unsigned char* launcher_bytes, unsigned launcher_size,
                                 const char* launcher_sha256) {
    if (!ValidRequest(request) || !launcher_bytes || !launcher_size || launcher_size > kLauncherSizeLimit ||
        !ValidDigest(launcher_sha256)) return false;
    const std::wstring temp = TempDirectory();
    if (temp.empty() || TempIsUnderGameRoot(temp, request.game_root)) return false;
    GUID guid{};
    wchar_t nonce[39]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, nonce, ARRAYSIZE(nonce))) return false;
    const std::wstring directory = temp + kWorkerPrefix + nonce;
    const std::wstring path = directory + L'\\' + kWorkerName;
    if (path.size() >= kPathLimit || !CreatePrivateDirectory(directory)) return false;
    Handle folder(CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                              nullptr));

    WorkerRequest data{};
    data.version = kRequestVersion;
    data.delete_settings = request.delete_settings;
    data.feedback = request.feedback ? static_cast<DWORD>(*request.feedback) + 1u : 0;
    std::wcscpy(data.game_root, request.game_root.c_str());
    std::memcpy(data.launcher_sha256, launcher_sha256, sizeof(data.launcher_sha256));

    bool started = false;
    Handle output(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    const bool written = folder && output && WriteBytes(output.get(), launcher_bytes, launcher_size);
    output.close();
    if (written) {
        Handle image(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        HANDLE raw_parent = nullptr;
        const HANDLE current = GetCurrentProcess();
        if (image && VerifyCopy(image.get(), launcher_bytes, launcher_size, data.image) &&
            DuplicateHandle(current, current, current, &raw_parent,
                            SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0)) {
            const Handle parent(raw_parent);
            HANDLE raw_read = nullptr, raw_write = nullptr;
            SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
            if (CreatePipe(&raw_read, &raw_write, &inherit, 4096)) {
                const Handle reader(raw_read);
                Handle writer(raw_write);
                if (SetHandleInformation(writer.get(), HANDLE_FLAG_INHERIT, 0) &&
                    WriteBytes(writer.get(), &data, sizeof(data))) {
                    writer.close();
                    started = StartWorker(path, parent.get(), reader.get());
                }
            }
        }
    }
    if (!started) {
        DeleteFileW(path.c_str());
        folder.close();
        RemoveDirectoryW(directory.c_str());
    }
    return started;
}

int RunLauncherSelfRemoval(int argc, wchar_t** argv,
                           const std::function<bool(const char*)>& snapshot,
                           const std::function<bool(const LauncherRemovalRequest&)>& apply) {
    if (argc < 2 || std::wcscmp(argv[1], kWorkerMode)) {
        // Windows can keep the last link of a mapped EXE until its process exits.
        ReapIdleWorkers();
        return -1;
    }
    if (argc != 4 || !snapshot || !apply) return 3;
    const std::wstring path = RunningImagePath();
    const std::wstring temp = TempDirectory();
    const std::wstring suffix = std::wstring(L"\\") + kWorkerName;
    if (temp.empty() || path.size() <= temp.size() + suffix.size() ||
        CompareStringOrdinal(path.c_str(), static_cast<int>(temp.size()), temp.c_str(), -1, TRUE) != CSTR_EQUAL ||
        path.compare(path.size() - suffix.size(), suffix.size(), suffix)) return 3;
    const auto leaf = path.substr(temp.size(), path.size() - temp.size() - suffix.size());
    if (!IsWorkerDirectoryName(leaf.c_str())) return 3;

    Handle parent(ParseHandle(argv[2]));
    const DWORD parent_id = parent ? GetProcessId(parent.get()) : 0;
    if (!parent_id || parent_id == GetCurrentProcessId()) return 3;
    Handle reader(ParseHandle(argv[3]));
    WorkerRequest data{};
    if (!reader || GetFileType(reader.get()) != FILE_TYPE_PIPE || !ReadBytes(reader.get(), &data, sizeof(data))) return 3;
    reader.close();
    if (data.version != kRequestVersion || data.delete_settings > 1 ||
        data.feedback > static_cast<DWORD>(LauncherLanguage::Count) ||
        !std::wmemchr(data.game_root, 0, ARRAYSIZE(data.game_root)) || data.launcher_sha256[64] ||
        !ValidDigest(data.launcher_sha256)) return 3;
    LauncherRemovalRequest request{data.game_root, data.delete_settings != 0, std::nullopt};
    if (data.feedback) request.feedback = static_cast<LauncherLanguage>(data.feedback - 1u);
    if (!ValidRequest(request)) return 3;

    Handle image(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    FileIdentity identity{};
    if (!image || !ReadFileIdentity(image.get(), identity) || !SameFile(identity, data.image) ||
        !snapshot(data.launcher_sha256)) return 3;
    image.close();
    if (WaitForSingleObject(parent.get(), INFINITE) != WAIT_OBJECT_0) return 3;
    parent.close();
    const bool removed = apply(request);
    if (removed) {
#if !defined(LSS_PUBLIC_ROOT) && !defined(LSS_INSTALL_TESTING) && !defined(LSS_PACKAGE_LIFECYCLE_FIXTURE)
        std::wstring installed_exe = request.game_root;
        if (!installed_exe.empty() && installed_exe.back() != L'\\') installed_exe += L'\\';
#if defined(LSS_LAUNCHER_FINAL_STAND)
        installed_exe += L"LSSFS\\LssFsLauncher.exe";
        const auto mod_target = lss_network::InviteModTarget::kLssFs;
#else
        installed_exe += L"LSS\\LssLauncher.exe";
        const auto mod_target = lss_network::InviteModTarget::kLss;
#endif
        (void)UnregisterUriProtocolIfOwned(mod_target, installed_exe);
#endif
    }
    return removed ? 0 : 3;
}

} // namespace lss_launcher
