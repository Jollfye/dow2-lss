#ifndef LSS_EMBEDDED_PACKAGE_H
#define LSS_EMBEDDED_PACKAGE_H

#include "portable_transaction.h"

namespace lss_package_install {

struct EmbeddedPackageFile {
    const char* relative_path;
    unsigned resource_id;
    unsigned byte_count;
    char sha256[lss_install::kHashChars];
};

// The resource view remains valid while its launcher module is loaded.
bool ReadEmbeddedPackageFile(HMODULE launcher, const EmbeddedPackageFile& file,
                             lss_install::Payload* payload);

} // namespace lss_package_install
#endif
