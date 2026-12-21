#include "windows_sha256.h"
#include <wincrypt.h>

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif

namespace lss::ui {
namespace {

template <typename Feed>
bool WriteSha256Hex(const Feed& feed, char* out) {
    if (!out) return false;
    out[0] = '\0';
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) {
        BYTE digest[32];
        DWORD size = sizeof(digest);
        if (feed(hash) && CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0) && size == sizeof(digest)) {
            constexpr char hex[] = "0123456789ABCDEF";
            for (unsigned i = 0; i < sizeof(digest); ++i) {
                out[i * 2u] = hex[digest[i] >> 4u];
                out[i * 2u + 1u] = hex[digest[i] & 15u];
            }
            out[64] = '\0';
            ok = true;
        }
    }
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider,0);
    return ok;
}

} // namespace

bool Sha256HexOf(const unsigned char* data, unsigned len, char* out) {
    if (!out) return false;
    out[0] = '\0';
    if (!data && len > 0u) return false;
    return WriteSha256Hex([&](HCRYPTHASH hash) {
        return len == 0u || CryptHashData(hash, data, len, 0) != 0;
    }, out);
}

bool Sha256HexOfFile(HANDLE file, char* out) {
    if (!out) return false;
    out[0] = '\0';
    if (!file || file == INVALID_HANDLE_VALUE) return false;
    return WriteSha256Hex([&](HCRYPTHASH hash) {
        unsigned char buffer[32 * 1024];
        for (;;) {
            DWORD read = 0;
            if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) return false;
            if (!read) return true;
            if (!CryptHashData(hash, buffer, read, 0)) return false;
        }
    }, out);
}

} // namespace lss::ui
