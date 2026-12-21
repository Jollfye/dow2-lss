#include "launcher_package_snapshot.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace lss_package_install {
namespace {

constexpr unsigned kMaximumLauncherSize = 128u * 1024u * 1024u;
#if defined(LSS_LAUNCHER_FINAL_STAND)
constexpr unsigned kEmbeddedCount = kPayloadCount - 2u;
#else
constexpr unsigned kEmbeddedCount = kPayloadCount - 1u;
#endif

} // namespace

bool LauncherPackageSnapshot::ReadLauncher(HMODULE launcher) {
    wchar_t path[520] = {};
    const DWORD length = GetModuleFileNameW(launcher, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return false;
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{};
    wchar_t actual[524] = {};
    const DWORD name_length = GetFinalPathNameByHandleW(file, actual, ARRAYSIZE(actual),
                                                        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    const wchar_t* expected = path;
    if (wcsncmp(expected, L"\\\\?\\", 4u) == 0) expected += 4;
    bool valid = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        name_length > 4u && name_length < ARRAYSIZE(actual) && wcsncmp(actual, L"\\\\?\\", 4u) == 0 &&
        CompareStringOrdinal(actual + 4, -1, expected, -1, TRUE) == CSTR_EQUAL &&
        GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= kMaximumLauncherSize;
    const unsigned count = valid ? static_cast<unsigned>(size.QuadPart) : 0;
    std::unique_ptr<unsigned char[]> bytes;
    if (valid) {
        bytes.reset(new (std::nothrow) unsigned char[count]);
        valid = bytes != nullptr;
        DWORD offset = 0;
        while (valid && offset < count) {
            DWORD read = 0;
            if (!ReadFile(file, bytes.get() + offset, count - offset, &read, nullptr) || !read) {
                valid = false;
                break;
            }
            offset += read;
        }
    }
    if (!CloseHandle(file) || !valid) return false;
    launcher_ = std::move(bytes);
    launcher_size_ = count;
    return true;
}

bool LauncherPackageSnapshot::Load(HMODULE launcher, const EmbeddedPackageFile* resources,
                                   unsigned count, unsigned generation) {
    release_ = {};
    if (!launcher || !resources || count != kEmbeddedCount || !generation || !ReadLauncher(launcher))
        return false;

    for (unsigned index = 0; index < kPayloadCount; ++index) {
        std::string name(InstallPath(index));
        auto& file = files_[index];
        auto& payload = payloads_[index];
        paths_[index].assign(name.begin(), name.end());
        file.file_index = index;
        file.stage_relative_path = paths_[index].c_str();
#if defined(LSS_LAUNCHER_FINAL_STAND)
        if (index == kBorrowedPatchIndex) {
            const auto pin = lss_install::FinalStandStockPatch();
            payload = {};
            file.byte_count = pin.size;
            std::memcpy(file.sha256, pin.sha256, sizeof(file.sha256));
            continue;
        }
#endif
        if (index == kLauncherIndex) {
            payload = {launcher_.get(), launcher_size_};
            if (!lss_install::HashBytes(payload.bytes, payload.byte_count, file.sha256)) return false;
        } else {
            std::replace(name.begin(), name.end(), '\\', '/');
            const auto* resource = std::find_if(resources, resources + count,
                [&](const EmbeddedPackageFile& item) { return name == item.relative_path; });
            if (resource == resources + count || !ReadEmbeddedPackageFile(launcher, *resource, &payload))
                return false;
            std::memcpy(file.sha256, resource->sha256, sizeof(file.sha256));
        }
        file.byte_count = payload.byte_count;
    }
    release_ = {kConsumerManifest, generation, kPayloadCount, files_};
    return true;
}

#if defined(LSS_LAUNCHER_FINAL_STAND)
bool LauncherPackageSnapshot::BindBorrowedPatch(const lss_install::StockPatchIdentity& patch) {
    if (!release_.files || !patch.size || patch.size > 16u * 1024u * 1024u ||
        !IsUpperHex(patch.sha256, 64u)) return false;
    files_[kBorrowedPatchIndex].byte_count = patch.size;
    std::memcpy(files_[kBorrowedPatchIndex].sha256, patch.sha256, sizeof(files_[kBorrowedPatchIndex].sha256));
    payloads_[kBorrowedPatchIndex] = {};
    return true;
}
#endif

StageIdentity LauncherPackageSnapshot::Stage() const {
    return {nullptr, release_.files ? &release_ : nullptr, payloads_, kPathCount};
}

} // namespace lss_package_install
