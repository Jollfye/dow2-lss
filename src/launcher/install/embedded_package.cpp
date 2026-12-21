#include "embedded_package.h"

#include <cstring>

namespace lss_package_install {

bool ReadEmbeddedPackageFile(HMODULE launcher, const EmbeddedPackageFile& file,
                             lss_install::Payload* payload) {
    if (!launcher || !payload || !file.resource_id || file.resource_id > 65535u || !file.byte_count)
        return false;
    const HRSRC resource = FindResourceW(launcher, MAKEINTRESOURCEW(file.resource_id),
                                         reinterpret_cast<LPCWSTR>(RT_RCDATA));
    if (!resource || SizeofResource(launcher, resource) != file.byte_count) return false;
    const HGLOBAL loaded = LoadResource(launcher, resource);
    if (!loaded) return false;
    const void* bytes = LockResource(loaded);
    char digest[lss_install::kHashChars] = {};
    if (!bytes || !lss_install::HashBytes(bytes, file.byte_count, digest) ||
        std::memcmp(digest, file.sha256, sizeof(digest)) != 0) return false;
    *payload = {bytes, file.byte_count};
    return true;
}

} // namespace lss_package_install
