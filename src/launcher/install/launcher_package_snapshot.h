#ifndef LSS_LAUNCHER_PACKAGE_SNAPSHOT_H
#define LSS_LAUNCHER_PACKAGE_SNAPSHOT_H

#include "package_install.h"
#include "embedded_package.h"
#include "install_manifest.h"

#include <memory>
#include <string>

namespace lss_package_install {

class LauncherPackageSnapshot {
public:
    LauncherPackageSnapshot() = default;
    LauncherPackageSnapshot(const LauncherPackageSnapshot&) = delete;
    LauncherPackageSnapshot& operator=(const LauncherPackageSnapshot&) = delete;

    bool Load(HMODULE launcher, const EmbeddedPackageFile* resources, unsigned count, unsigned generation);
#if defined(LSS_LAUNCHER_FINAL_STAND)
    bool BindBorrowedPatch(const lss_install::StockPatchIdentity& patch);
#endif
    StageIdentity Stage() const;

private:
    bool ReadLauncher(HMODULE launcher);

    std::unique_ptr<unsigned char[]> launcher_;
    unsigned launcher_size_ = 0;
    std::wstring paths_[kPayloadCount];
    CompiledStageFile files_[kPayloadCount]{};
    lss_install::Payload payloads_[kPathCount]{};
    CompiledRelease release_{};
};

} // namespace lss_package_install
#endif
