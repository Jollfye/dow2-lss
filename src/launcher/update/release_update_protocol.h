#ifndef LSS_LAUNCHER_UPDATE_RELEASE_UPDATE_PROTOCOL_H
#define LSS_LAUNCHER_UPDATE_RELEASE_UPDATE_PROTOCOL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lss_launcher::update {

inline constexpr size_t kMaxSha256SumsBytes = 64u * 1024u;
inline constexpr size_t kMaxReleaseArchiveBytes = 128u * 1024u * 1024u;
inline constexpr size_t kMaxReleaseExeBytes = 128u * 1024u * 1024u;

struct SemanticVersion {
    unsigned major{0u};
    unsigned minor{0u};
    unsigned patch{0u};
};

struct RemoteReleaseInfo {
    bool found{false};
    SemanticVersion version{};
    std::wstring tag;
    std::wstring release_url;
};

// Parses a strict stable release tag (`vX.Y.Z`) or a GitHub release tag URL
// ending in `/releases/tag/vX.Y.Z` (with optional query/fragment stripped only if absent).
// Rejects prerelease suffixes, build metadata, malformed numbers, and `/releases` without `/tag/`.
bool ParseReleaseTagVersion(const wchar_t* text, SemanticVersion* out);

// Returns true iff candidate is strictly newer than current.
bool IsNewerVersion(const SemanticVersion& candidate, const SemanticVersion& current);

// Formats a semantic version as `v<major>.<minor>.<patch>`.
std::wstring FormatReleaseTag(const SemanticVersion& v);

// Builds the tag-pinned GitHub asset download URL:
// `https://github.com/Jollfye/dow2-lss/releases/download/vX.Y.Z/<filename>`.
std::wstring ReleaseAssetUrl(const SemanticVersion& v, const wchar_t* filename);

// Builds the tag-pinned GitHub release page URL:
// `https://github.com/Jollfye/dow2-lss/releases/tag/vX.Y.Z`.
std::wstring ReleasePageUrl(const SemanticVersion& v);

// Enforces HTTPS-only and strict GitHub / GitHub release CDN host allowlist:
// `github.com`, `release-assets.githubusercontent.com`,
// `objects.githubusercontent.com`, `github-releases.githubusercontent.com`.
bool IsAllowedReleaseDownloadUrl(const wchar_t* url);

// Parses GNU coreutils / sha256sum lines (`<64-hex>  <filename>` or `<64-hex> *<filename>`).
// Writes 64 uppercase ASCII hex digits plus NUL terminator into `*out_hex`.
// Fails closed if the filename is absent or appears with conflicting digests.
bool ParseSha256SumsLine(const char* text,
                         size_t bytes,
                         const char* target_filename,
                         char (*out_hex)[65]);

// Strictly extracts a single expected PE32 x86 executable from an in-memory ZIP archive
// (Method 0 Store or Method 8 Deflate via static zlib raw inflate). Validates EOCD,
// Central Directory, Local File Header, exact entry name, `max_exe_bytes` cap, CRC-32,
// and PE32 x86 headers (`MZ`, `PE\0\0`, machine `0x014C`, optional header magic `0x010B`).
bool ExtractSingleExeFromZip(const uint8_t* zip_bytes,
                             size_t zip_size,
                             const char* expected_entry_name,
                             size_t max_exe_bytes,
                             std::vector<uint8_t>* out_exe,
                             std::wstring* error_code);

} // namespace lss_launcher::update

#endif // LSS_LAUNCHER_UPDATE_RELEASE_UPDATE_PROTOCOL_H
