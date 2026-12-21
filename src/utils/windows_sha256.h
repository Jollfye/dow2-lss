#ifndef LSS_STORAGE_SHA256_H
#define LSS_STORAGE_SHA256_H

#include <windows.h>

namespace lss::ui {

// Writes the SHA-256 as 64 uppercase hex digits and a terminator.
bool Sha256HexOf(const unsigned char* data, unsigned len, char* out);
// Hashes the bytes from the current file offset through EOF.
bool Sha256HexOfFile(HANDLE file, char* out);

} // namespace lss::ui
#endif
