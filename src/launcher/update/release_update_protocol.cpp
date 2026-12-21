#define ZLIB_CONST
#include "release_update_protocol.h"

#include <zlib.h>

#include <cstring>
#include <cwchar>

namespace lss_launcher::update {
namespace {

constexpr wchar_t kRepoBaseUrl[] = L"https://github.com/Jollfye/dow2-lss";
constexpr unsigned kMaxVersionComponent = 999999u;
constexpr size_t kMaxTagUrlChars = 512u;
constexpr size_t kMaxAssetFilenameChars = 128u;
constexpr size_t kMaxDownloadUrlChars = 2048u;

bool IsAsciiLowerAlpha(wchar_t ch) {
    return ch >= L'a' && ch <= L'z';
}

bool IsAsciiUpperAlpha(wchar_t ch) {
    return ch >= L'A' && ch <= L'Z';
}

wchar_t ToLowerAsciiW(wchar_t ch) {
    return IsAsciiUpperAlpha(ch) ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

bool EqualsIgnoreCaseAsciiW(const wchar_t* a, size_t a_len, const wchar_t* b) {
    if (!a || !b) return false;
    size_t i = 0u;
    while (i < a_len && b[i] != L'\0') {
        if (ToLowerAsciiW(a[i]) != ToLowerAsciiW(b[i])) return false;
        ++i;
    }
    return i == a_len && b[i] == L'\0';
}

bool StartsWithIgnoreCaseAsciiW(const wchar_t* text, const wchar_t* prefix) {
    if (!text || !prefix) return false;
    size_t i = 0u;
    while (prefix[i] != L'\0') {
        if (text[i] == L'\0' || ToLowerAsciiW(text[i]) != ToLowerAsciiW(prefix[i])) return false;
        ++i;
    }
    return true;
}

bool ParseStrictUintComponent(const wchar_t* start, const wchar_t* end, unsigned* out) {
    if (!start || !end || !out || start >= end) return false;
    const size_t digits = static_cast<size_t>(end - start);
    if (digits > 1u && start[0] == L'0') return false;
    unsigned value = 0u;
    for (const wchar_t* p = start; p < end; ++p) {
        if (*p < L'0' || *p > L'9') return false;
        const unsigned digit = static_cast<unsigned>(*p - L'0');
        if (value > (kMaxVersionComponent - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    *out = value;
    return true;
}

bool ParseBareTag(const wchar_t* text, size_t len, SemanticVersion* out) {
    if (!text || !out || len < 6u || text[0] != L'v') return false;
    const wchar_t* p = text + 1u;
    const wchar_t* end = text + len;
    const wchar_t* dot1 = nullptr;
    const wchar_t* dot2 = nullptr;
    for (const wchar_t* cur = p; cur < end; ++cur) {
        if (*cur == L'.') {
            if (!dot1) {
                dot1 = cur;
            } else if (!dot2) {
                dot2 = cur;
            } else {
                return false;
            }
        } else if (*cur < L'0' || *cur > L'9') {
            return false;
        }
    }
    if (!dot1 || !dot2) return false;
    SemanticVersion parsed{};
    if (!ParseStrictUintComponent(p, dot1, &parsed.major) ||
        !ParseStrictUintComponent(dot1 + 1u, dot2, &parsed.minor) ||
        !ParseStrictUintComponent(dot2 + 1u, end, &parsed.patch)) {
        return false;
    }
    *out = parsed;
    return true;
}

bool IsSafeAssetFilename(const wchar_t* filename) {
    if (!filename || !*filename) return false;
    size_t len = 0u;
    wchar_t prev = 0;
    for (const wchar_t* p = filename; *p; ++p) {
        if (++len > kMaxAssetFilenameChars) return false;
        const wchar_t ch = *p;
        const bool ok = IsAsciiLowerAlpha(ch) || IsAsciiUpperAlpha(ch) ||
                        (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'_' || ch == L'-';
        if (!ok) return false;
        if (ch == L'.' && prev == L'.') return false;
        prev = ch;
    }
    return filename[0] != L'.' && filename[len - 1u] != L'.';
}

bool NormalizeHexChar(char ch, char* out) {
    if (ch >= '0' && ch <= '9') {
        *out = ch;
        return true;
    }
    if (ch >= 'a' && ch <= 'f') {
        *out = static_cast<char>(ch - 'a' + 'A');
        return true;
    }
    if (ch >= 'A' && ch <= 'F') {
        *out = ch;
        return true;
    }
    return false;
}

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                 (static_cast<uint16_t>(p[1]) << 8u));
}

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

void SetError(std::wstring* error_code, const wchar_t* code) {
    if (error_code) *error_code = code ? code : L"";
}

bool ValidatePe32X86Executable(const uint8_t* bytes, size_t size, std::wstring* error_code) {
    if (!bytes || size < 0x40u || bytes[0] != 'M' || bytes[1] != 'Z') {
        SetError(error_code, L"PE_MISSING_MZ");
        return false;
    }
    const uint32_t pe_off = ReadLe32(bytes + 0x3Cu);
    if (pe_off < 0x40u || pe_off > size - 24u) {
        SetError(error_code, L"PE_BAD_LFANEW");
        return false;
    }
    if (bytes[pe_off] != 'P' || bytes[pe_off + 1u] != 'E' ||
        bytes[pe_off + 2u] != 0u || bytes[pe_off + 3u] != 0u) {
        SetError(error_code, L"PE_MISSING_SIGNATURE");
        return false;
    }
    const uint8_t* coff = bytes + pe_off + 4u;
    const uint16_t machine = ReadLe16(coff);
    const uint16_t opt_size = ReadLe16(coff + 16u);
    const uint16_t characteristics = ReadLe16(coff + 18u);
    if (machine != 0x014Cu) {
        SetError(error_code, L"PE_NOT_X86");
        return false;
    }
    if ((characteristics & 0x0002u) == 0u || (characteristics & 0x2000u) != 0u) {
        SetError(error_code, L"PE_NOT_EXECUTABLE");
        return false;
    }
    const size_t opt_off = static_cast<size_t>(pe_off) + 24u;
    if (opt_size < 0x60u || opt_off > size || opt_size > size - opt_off) {
        SetError(error_code, L"PE_TRUNCATED_OPT_HEADER");
        return false;
    }
    const uint16_t magic = ReadLe16(bytes + opt_off);
    if (magic != 0x010Bu) {
        SetError(error_code, L"PE_NOT_PE32");
        return false;
    }
    return true;
}

} // namespace

bool ParseReleaseTagVersion(const wchar_t* text, SemanticVersion* out) {
    if (!text || !out) return false;
    *out = SemanticVersion{};
    const size_t len = std::wcslen(text);
    if (len == 0u || len > kMaxTagUrlChars) return false;
    for (size_t i = 0u; i < len; ++i) {
        if (text[i] <= L' ' || text[i] == L'?' || text[i] == L'#' || text[i] == L'\\') {
            return false;
        }
    }

    if (text[0] == L'v') {
        return ParseBareTag(text, len, out);
    }

    const wchar_t* path = text;
    if (StartsWithIgnoreCaseAsciiW(text, L"https://")) {
        const wchar_t* host_start = text + 8u;
        const wchar_t* slash = std::wcschr(host_start, L'/');
        if (!slash || slash == host_start) return false;
        const size_t host_len = static_cast<size_t>(slash - host_start);
        if (!EqualsIgnoreCaseAsciiW(host_start, host_len, L"github.com")) return false;
        path = slash;
    } else if (text[0] != L'/') {
        return false;
    }

    constexpr wchar_t kMarker[] = L"/releases/tag/";
    constexpr size_t kMarkerLen = (sizeof(kMarker) / sizeof(kMarker[0])) - 1u;
    const wchar_t* found = std::wcsstr(path, kMarker);
    if (!found) return false;
    const wchar_t* tag_start = found + kMarkerLen;
    if (std::wcschr(tag_start, L'/') != nullptr) return false;
    return ParseBareTag(tag_start, std::wcslen(tag_start), out);
}

bool IsNewerVersion(const SemanticVersion& candidate, const SemanticVersion& current) {
    if (candidate.major != current.major) return candidate.major > current.major;
    if (candidate.minor != current.minor) return candidate.minor > current.minor;
    return candidate.patch > current.patch;
}

std::wstring FormatReleaseTag(const SemanticVersion& v) {
    return L"v" + std::to_wstring(v.major) + L"." +
           std::to_wstring(v.minor) + L"." +
           std::to_wstring(v.patch);
}

std::wstring ReleaseAssetUrl(const SemanticVersion& v, const wchar_t* filename) {
    if (!IsSafeAssetFilename(filename)) return {};
    return std::wstring(kRepoBaseUrl) + L"/releases/download/" + FormatReleaseTag(v) + L"/" + filename;
}

std::wstring ReleasePageUrl(const SemanticVersion& v) {
    return std::wstring(kRepoBaseUrl) + L"/releases/tag/" + FormatReleaseTag(v);
}

bool IsAllowedReleaseDownloadUrl(const wchar_t* url) {
    if (!url || !*url) return false;
    const size_t len = std::wcslen(url);
    if (len < 12u || len > kMaxDownloadUrlChars) return false;
    for (size_t i = 0u; i < len; ++i) {
        if (url[i] <= L' ' || url[i] == L'\\') return false;
    }
    if (!StartsWithIgnoreCaseAsciiW(url, L"https://")) return false;

    const wchar_t* authority_start = url + 8u;
    const wchar_t* path_start = std::wcschr(authority_start, L'/');
    if (!path_start || path_start == authority_start) return false;

    const wchar_t* host_end = path_start;
    for (const wchar_t* p = authority_start; p < path_start; ++p) {
        if (*p == L'@' || *p == L'?' || *p == L'#') return false;
        if (*p == L':') {
            if (host_end != path_start) return false;
            host_end = p;
        }
    }
    if (host_end != path_start) {
        const size_t port_len = static_cast<size_t>(path_start - (host_end + 1u));
        if (port_len != 3u || std::wcsncmp(host_end + 1u, L"443", 3u) != 0) return false;
    }

    const size_t host_len = static_cast<size_t>(host_end - authority_start);
    return EqualsIgnoreCaseAsciiW(authority_start, host_len, L"github.com") ||
           EqualsIgnoreCaseAsciiW(authority_start, host_len, L"release-assets.githubusercontent.com") ||
           EqualsIgnoreCaseAsciiW(authority_start, host_len, L"objects.githubusercontent.com") ||
           EqualsIgnoreCaseAsciiW(authority_start, host_len, L"github-releases.githubusercontent.com");
}

bool ParseSha256SumsLine(const char* text,
                         size_t bytes,
                         const char* target_filename,
                         char (*out_hex)[65]) {
    if (!out_hex) return false;
    (*out_hex)[0] = '\0';
    if (!text || !target_filename || !*target_filename || bytes == 0u || bytes > kMaxSha256SumsBytes) {
        return false;
    }
    const size_t target_len = std::strlen(target_filename);
    if (target_len == 0u || target_len > kMaxAssetFilenameChars) return false;

    size_t pos = 0u;
    if (bytes >= 3u &&
        static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu &&
        static_cast<unsigned char>(text[2]) == 0xBFu) {
        pos = 3u;
    }

    bool found = false;
    char matched_hex[65] = {};

    while (pos < bytes) {
        size_t line_end = pos;
        while (line_end < bytes && text[line_end] != '\n') ++line_end;
        size_t content_end = line_end;
        if (content_end > pos && text[content_end - 1u] == '\r') --content_end;

        const size_t line_len = content_end - pos;
        const char* line = text + pos;
        pos = (line_end < bytes) ? (line_end + 1u) : bytes;

        if (line_len == 0u) continue;
        if (line_len < 66u) continue;

        char hex[65] = {};
        bool hex_ok = true;
        for (size_t i = 0u; i < 64u; ++i) {
            if (!NormalizeHexChar(line[i], &hex[i])) {
                hex_ok = false;
                break;
            }
        }
        if (!hex_ok) continue;
        hex[64] = '\0';

        if (line[64] != ' ') continue;
        size_t name_off = 65u;
        if (name_off < line_len && (line[name_off] == ' ' || line[name_off] == '*')) {
            ++name_off;
        }
        if (name_off >= line_len) continue;

        if (line_len - name_off >= 2u && line[name_off] == '.' && line[name_off + 1u] == '/') {
            name_off += 2u;
        }
        const size_t name_len = line_len - name_off;
        if (name_len != target_len || std::memcmp(line + name_off, target_filename, target_len) != 0) {
            continue;
        }

        if (!found) {
            std::memcpy(matched_hex, hex, sizeof(matched_hex));
            found = true;
        } else if (std::memcmp(matched_hex, hex, 64u) != 0) {
            return false;
        }
    }

    if (!found) return false;
    std::memcpy(*out_hex, matched_hex, sizeof(matched_hex));
    return true;
}

bool ExtractSingleExeFromZip(const uint8_t* zip_bytes,
                             size_t zip_size,
                             const char* expected_entry_name,
                             size_t max_exe_bytes,
                             std::vector<uint8_t>* out_exe,
                             std::wstring* error_code) {
    if (out_exe) out_exe->clear();
    SetError(error_code, L"");

    if (!zip_bytes || !expected_entry_name || !*expected_entry_name || !out_exe ||
        zip_size < 22u || zip_size > kMaxReleaseArchiveBytes ||
        max_exe_bytes < 0x40u || max_exe_bytes > kMaxReleaseExeBytes) {
        SetError(error_code, L"ZIP_INVALID_ARGUMENTS");
        return false;
    }

    const size_t expected_name_len = std::strlen(expected_entry_name);
    if (expected_name_len == 0u || expected_name_len > kMaxAssetFilenameChars ||
        std::strchr(expected_entry_name, '/') != nullptr ||
        std::strchr(expected_entry_name, '\\') != nullptr) {
        SetError(error_code, L"ZIP_INVALID_ENTRY_NAME");
        return false;
    }

    // Locate End of Central Directory (EOCD) backwards with exact comment-length verification.
    const size_t min_eocd_off = (zip_size > 22u + 65535u) ? (zip_size - (22u + 65535u)) : 0u;
    size_t eocd_off = zip_size;
    for (size_t off = zip_size - 22u; ; --off) {
        if (ReadLe32(zip_bytes + off) == 0x06054B50u) {
            const uint16_t comment_len = ReadLe16(zip_bytes + off + 20u);
            if (off + 22u + static_cast<size_t>(comment_len) == zip_size) {
                eocd_off = off;
                break;
            }
        }
        if (off == min_eocd_off) break;
    }
    if (eocd_off == zip_size) {
        SetError(error_code, L"ZIP_EOCD_NOT_FOUND");
        return false;
    }

    const uint8_t* eocd = zip_bytes + eocd_off;
    const uint16_t disk_num = ReadLe16(eocd + 4u);
    const uint16_t cd_disk = ReadLe16(eocd + 6u);
    const uint16_t entries_disk = ReadLe16(eocd + 8u);
    const uint16_t entries_total = ReadLe16(eocd + 10u);
    const uint32_t cd_size = ReadLe32(eocd + 12u);
    const uint32_t cd_offset = ReadLe32(eocd + 16u);
    if (disk_num != 0u || cd_disk != 0u || entries_disk != 1u || entries_total != 1u) {
        SetError(error_code, L"ZIP_UNEXPECTED_ENTRY_COUNT");
        return false;
    }
    if (cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu ||
        cd_offset > eocd_off || cd_size > eocd_off - cd_offset || cd_size < 46u) {
        SetError(error_code, L"ZIP_BAD_CENTRAL_DIR");
        return false;
    }

    // Parse the single Central Directory File Header.
    const uint8_t* cd = zip_bytes + cd_offset;
    if (ReadLe32(cd) != 0x02014B50u) {
        SetError(error_code, L"ZIP_BAD_CD_SIGNATURE");
        return false;
    }
    const uint16_t cd_flags = ReadLe16(cd + 8u);
    const uint16_t cd_method = ReadLe16(cd + 10u);
    const uint32_t cd_crc = ReadLe32(cd + 16u);
    const uint32_t cd_comp_size = ReadLe32(cd + 20u);
    const uint32_t cd_uncomp_size = ReadLe32(cd + 24u);
    const uint16_t cd_name_len = ReadLe16(cd + 28u);
    const uint16_t cd_extra_len = ReadLe16(cd + 30u);
    const uint16_t cd_comment_len = ReadLe16(cd + 32u);
    const uint32_t local_off = ReadLe32(cd + 42u);

    const size_t cd_record_size = 46u + static_cast<size_t>(cd_name_len) +
                                  static_cast<size_t>(cd_extra_len) +
                                  static_cast<size_t>(cd_comment_len);
    if (cd_record_size != cd_size) {
        SetError(error_code, L"ZIP_CD_SIZE_MISMATCH");
        return false;
    }
    if ((cd_flags & 0x0001u) != 0u) {
        SetError(error_code, L"ZIP_ENCRYPTED_UNSUPPORTED");
        return false;
    }
    if (cd_method != 0u && cd_method != 8u) {
        SetError(error_code, L"ZIP_METHOD_UNSUPPORTED");
        return false;
    }
    if (cd_uncomp_size == 0u || cd_uncomp_size == 0xFFFFFFFFu || cd_comp_size == 0xFFFFFFFFu ||
        cd_uncomp_size > max_exe_bytes || cd_comp_size > cd_offset) {
        SetError(error_code, L"ZIP_SIZE_OUT_OF_BOUNDS");
        return false;
    }
    if (cd_name_len != expected_name_len ||
        std::memcmp(cd + 46u, expected_entry_name, expected_name_len) != 0) {
        SetError(error_code, L"ZIP_ENTRY_NAME_MISMATCH");
        return false;
    }

    // Parse Local File Header.
    if (local_off > cd_offset || 30u > cd_offset - local_off) {
        SetError(error_code, L"ZIP_BAD_LOCAL_HEADER");
        return false;
    }
    const uint8_t* lh = zip_bytes + local_off;
    if (ReadLe32(lh) != 0x04034B50u) {
        SetError(error_code, L"ZIP_BAD_LOCAL_SIGNATURE");
        return false;
    }
    const uint16_t lh_flags = ReadLe16(lh + 6u);
    const uint16_t lh_method = ReadLe16(lh + 8u);
    const uint32_t lh_crc = ReadLe32(lh + 14u);
    const uint32_t lh_comp_size = ReadLe32(lh + 18u);
    const uint32_t lh_uncomp_size = ReadLe32(lh + 22u);
    const uint16_t lh_name_len = ReadLe16(lh + 26u);
    const uint16_t lh_extra_len = ReadLe16(lh + 28u);

    if ((lh_flags & 0x0001u) != 0u || lh_method != cd_method) {
        SetError(error_code, L"ZIP_LOCAL_HEADER_MISMATCH");
        return false;
    }
    if ((lh_flags & 0x0008u) == 0u &&
        (lh_crc != cd_crc || lh_comp_size != cd_comp_size || lh_uncomp_size != cd_uncomp_size)) {
        SetError(error_code, L"ZIP_LOCAL_SIZES_MISMATCH");
        return false;
    }
    const size_t lh_meta_size = 30u + static_cast<size_t>(lh_name_len) + static_cast<size_t>(lh_extra_len);
    if (lh_meta_size > cd_offset - local_off) {
        SetError(error_code, L"ZIP_LOCAL_HEADER_TRUNCATED");
        return false;
    }
    if (lh_name_len != expected_name_len ||
        std::memcmp(lh + 30u, expected_entry_name, expected_name_len) != 0) {
        SetError(error_code, L"ZIP_LOCAL_NAME_MISMATCH");
        return false;
    }

    const size_t data_off = static_cast<size_t>(local_off) + lh_meta_size;
    if (cd_comp_size > cd_offset - data_off) {
        SetError(error_code, L"ZIP_COMPRESSED_DATA_TRUNCATED");
        return false;
    }

    std::vector<uint8_t> extracted(cd_uncomp_size);
    if (cd_method == 0u) {
        if (cd_comp_size != cd_uncomp_size) {
            SetError(error_code, L"ZIP_STORE_SIZE_MISMATCH");
            return false;
        }
        std::memcpy(extracted.data(), zip_bytes + data_off, cd_uncomp_size);
    } else {
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            SetError(error_code, L"ZIP_INFLATE_INIT_FAILED");
            return false;
        }
        zs.next_in = reinterpret_cast<const Bytef*>(zip_bytes + data_off);
        zs.avail_in = static_cast<uInt>(cd_comp_size);
        zs.next_out = reinterpret_cast<Bytef*>(extracted.data());
        zs.avail_out = static_cast<uInt>(cd_uncomp_size);

        const int rc = inflate(&zs, Z_FINISH);
        const uLong total_in = zs.total_in;
        const uLong total_out = zs.total_out;
        inflateEnd(&zs);

        if (rc != Z_STREAM_END || total_out != cd_uncomp_size || total_in != cd_comp_size) {
            SetError(error_code, L"ZIP_INFLATE_FAILED");
            return false;
        }
    }

    const uLong actual_crc = crc32(crc32(0u, Z_NULL, 0u),
                                   reinterpret_cast<const Bytef*>(extracted.data()),
                                   static_cast<uInt>(extracted.size()));
    if (static_cast<uint32_t>(actual_crc) != cd_crc) {
        SetError(error_code, L"ZIP_CRC32_MISMATCH");
        return false;
    }

    if (!ValidatePe32X86Executable(extracted.data(), extracted.size(), error_code)) {
        return false;
    }

    out_exe->swap(extracted);
    return true;
}

} // namespace lss_launcher::update
