#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>

#define ZLIB_CONST
#include <zlib.h>

#include "tests/support/allure_test_helpers.h"
#include "../../src/launcher/update/github_release_client.h"
#include "../../src/launcher/update/launcher_self_update.h"
#include "../../src/launcher/update/release_update_protocol.h"
#include "../../src/utils/windows_sha256.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckGt;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using namespace lss_launcher::update;

void AppendLe16(std::vector<uint8_t>* buf, uint16_t v) {
    buf->push_back(static_cast<uint8_t>(v & 0xFFu));
    buf->push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void AppendLe32(std::vector<uint8_t>* buf, uint32_t v) {
    buf->push_back(static_cast<uint8_t>(v & 0xFFu));
    buf->push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    buf->push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    buf->push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

std::vector<uint8_t> BuildSyntheticPe(uint16_t machine,
                                      uint16_t opt_magic,
                                      uint16_t characteristics,
                                      size_t extra_payload_bytes,
                                      uint8_t fill_byte) {
    const uint32_t pe_off = 0x40u;
    const uint16_t opt_size = (opt_magic == 0x010Bu) ? 0xE0u : 0xF0u;
    const size_t total = static_cast<size_t>(pe_off) + 24u + opt_size + extra_payload_bytes;
    std::vector<uint8_t> image(total, 0u);

    image[0] = 'M';
    image[1] = 'Z';
    image[0x3Cu] = static_cast<uint8_t>(pe_off & 0xFFu);
    image[0x3Du] = static_cast<uint8_t>((pe_off >> 8u) & 0xFFu);
    image[0x3Eu] = static_cast<uint8_t>((pe_off >> 16u) & 0xFFu);
    image[0x3Fu] = static_cast<uint8_t>((pe_off >> 24u) & 0xFFu);

    image[pe_off] = 'P';
    image[pe_off + 1u] = 'E';
    image[pe_off + 2u] = 0u;
    image[pe_off + 3u] = 0u;

    const size_t coff = pe_off + 4u;
    image[coff] = static_cast<uint8_t>(machine & 0xFFu);
    image[coff + 1u] = static_cast<uint8_t>((machine >> 8u) & 0xFFu);
    image[coff + 16u] = static_cast<uint8_t>(opt_size & 0xFFu);
    image[coff + 17u] = static_cast<uint8_t>((opt_size >> 8u) & 0xFFu);
    image[coff + 18u] = static_cast<uint8_t>(characteristics & 0xFFu);
    image[coff + 19u] = static_cast<uint8_t>((characteristics >> 8u) & 0xFFu);

    const size_t opt = pe_off + 24u;
    image[opt] = static_cast<uint8_t>(opt_magic & 0xFFu);
    image[opt + 1u] = static_cast<uint8_t>((opt_magic >> 8u) & 0xFFu);

    const size_t payload_off = opt + opt_size;
    for (size_t i = 0u; i < extra_payload_bytes; ++i) {
        image[payload_off + i] = static_cast<uint8_t>((fill_byte + (i % 251u)) & 0xFFu);
    }
    return image;
}

bool RawDeflate(const std::vector<uint8_t>& input, std::vector<uint8_t>* output) {
    if (!output) return false;
    output->clear();
    z_stream zs{};
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return false;
    }
    const uLong bound = deflateBound(&zs, static_cast<uLong>(input.size())) + 64u;
    output->resize(bound);
    zs.next_in = reinterpret_cast<const Bytef*>(input.data());
    zs.avail_in = static_cast<uInt>(input.size());
    zs.next_out = reinterpret_cast<Bytef*>(output->data());
    zs.avail_out = static_cast<uInt>(output->size());
    const int rc = deflate(&zs, Z_FINISH);
    const uLong produced = zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        output->clear();
        return false;
    }
    output->resize(produced);
    return true;
}

std::vector<uint8_t> BuildSingleEntryZip(const std::string& entry_name,
                                         const std::vector<uint8_t>& payload,
                                         bool use_deflate,
                                         uint32_t crc_xor_corrupt = 0u,
                                         uint16_t override_entry_count = 1u) {
    std::vector<uint8_t> data;
    uint16_t method = 0u;
    if (use_deflate) {
        method = 8u;
        (void)RawDeflate(payload, &data);
    } else {
        data = payload;
    }

    const uint32_t crc = static_cast<uint32_t>(
        crc32(crc32(0u, Z_NULL, 0u), reinterpret_cast<const Bytef*>(payload.data()),
              static_cast<uInt>(payload.size()))) ^ crc_xor_corrupt;

    std::vector<uint8_t> zip;
    // Local file header
    AppendLe32(&zip, 0x04034B50u);
    AppendLe16(&zip, 20u);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, method);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, 0u);
    AppendLe32(&zip, crc);
    AppendLe32(&zip, static_cast<uint32_t>(data.size()));
    AppendLe32(&zip, static_cast<uint32_t>(payload.size()));
    AppendLe16(&zip, static_cast<uint16_t>(entry_name.size()));
    AppendLe16(&zip, 0u);
    zip.insert(zip.end(), entry_name.begin(), entry_name.end());
    zip.insert(zip.end(), data.begin(), data.end());

    const uint32_t cd_offset = static_cast<uint32_t>(zip.size());
    // Central directory header
    AppendLe32(&zip, 0x02014B50u);
    AppendLe16(&zip, 20u);
    AppendLe16(&zip, 20u);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, method);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, 0u);
    AppendLe32(&zip, crc);
    AppendLe32(&zip, static_cast<uint32_t>(data.size()));
    AppendLe32(&zip, static_cast<uint32_t>(payload.size()));
    AppendLe16(&zip, static_cast<uint16_t>(entry_name.size()));
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, 0u);
    AppendLe32(&zip, 0u);
    AppendLe32(&zip, 0u);
    zip.insert(zip.end(), entry_name.begin(), entry_name.end());
    const uint32_t cd_size = static_cast<uint32_t>(zip.size()) - cd_offset;

    // EOCD
    AppendLe32(&zip, 0x06054B50u);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, 0u);
    AppendLe16(&zip, override_entry_count);
    AppendLe16(&zip, override_entry_count);
    AppendLe32(&zip, cd_size);
    AppendLe32(&zip, cd_offset);
    AppendLe16(&zip, 0u);
    return zip;
}

bool WriteBinaryFile(const std::wstring& path, const std::vector<uint8_t>& bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0u, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0u;
    const BOOL ok = bytes.empty() ||
                    (WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                     written == bytes.size());
    CloseHandle(h);
    return ok != FALSE;
}

bool ReadBinaryFile(const std::wstring& path, std::vector<uint8_t>* out) {
    if (!out) return false;
    out->clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out->resize(static_cast<size_t>(sz.QuadPart));
    DWORD got = 0u;
    const BOOL ok = out->empty() ||
                    (ReadFile(h, out->data(), static_cast<DWORD>(out->size()), &got, nullptr) &&
                     got == out->size());
    CloseHandle(h);
    if (!ok) out->clear();
    return ok != FALSE;
}

bool FileExists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0u;
}

struct ScopedThread {
    HANDLE h{nullptr};
    explicit ScopedThread(HANDLE handle = nullptr) : h(handle) {}
    ~ScopedThread() {
        if (h) {
            WaitForSingleObject(h, 5000u);
            CloseHandle(h);
        }
    }
    ScopedThread(const ScopedThread&) = delete;
    ScopedThread& operator=(const ScopedThread&) = delete;
};

struct MockRoute {
    std::string method;
    std::string path;
    int status{200};
    std::string location;
    std::vector<uint8_t> body;
    bool slow_stream{false};
    bool stall_headers{false};
    bool stall_body{false};
    size_t advertised_length{0u};
};

class LoopbackHttpServer {
public:
    LoopbackHttpServer() = default;
    ~LoopbackHttpServer() { Stop(); }
    LoopbackHttpServer(const LoopbackHttpServer&) = delete;
    LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;

    void AddRoute(MockRoute route) {
        routes_.push_back(std::move(route));
    }

    bool Start() {
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
        wsa_started_ = true;

        listen_sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listen_sock_ == INVALID_SOCKET) return false;

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (bind(listen_sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
            listen(listen_sock_, 16) != 0) {
            Stop();
            return false;
        }
        int addr_len = sizeof(addr);
        if (getsockname(listen_sock_, reinterpret_cast<sockaddr*>(&addr), &addr_len) != 0) {
            Stop();
            return false;
        }
        port_ = ntohs(addr.sin_port);
        stop_.store(false, std::memory_order_relaxed);
        thread_ = CreateThread(nullptr, 0u, &LoopbackHttpServer::ThreadProc, this, 0u, nullptr);
        if (!thread_) {
            Stop();
            return false;
        }
        return true;
    }

    void Stop() {
        stop_.store(true, std::memory_order_relaxed);
        if (listen_sock_ != INVALID_SOCKET) {
            closesocket(listen_sock_);
            listen_sock_ = INVALID_SOCKET;
        }
        if (thread_) {
            WaitForSingleObject(thread_, 5000u);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        if (wsa_started_) {
            WSACleanup();
            wsa_started_ = false;
        }
    }

    std::wstring UrlFor(const wchar_t* path) const {
        return L"http://127.0.0.1:" + std::to_wstring(port_) + path;
    }

private:
    static DWORD WINAPI ThreadProc(void* param) {
        static_cast<LoopbackHttpServer*>(param)->ServeLoop();
        return 0u;
    }

    static bool SendAll(SOCKET sock, const char* data, size_t len) {
        size_t sent = 0u;
        while (sent < len) {
            const int n = send(sock, data + sent, static_cast<int>(len - sent), 0);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    void WaitUntilClientClosesOrStop(SOCKET client, unsigned max_ms) const {
        const ULONGLONG start = GetTickCount64();
        while (!stop_.load(std::memory_order_acquire) && (GetTickCount64() - start < max_ms)) {
            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(client, &read_fds);
            timeval tv{};
            tv.tv_usec = 20000;
            const int ready = select(0, &read_fds, nullptr, nullptr, &tv);
            if (ready > 0) {
                char probe = 0;
                const int n = recv(client, &probe, 1, MSG_PEEK);
                if (n <= 0) break;
            } else if (ready < 0) {
                break;
            }
        }
    }

    void HandleClient(SOCKET client) {
        DWORD timeout_ms = 3000u;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

        std::string req;
        char buf[2048];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 8192u) {
            const int n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0) break;
            req.append(buf, static_cast<size_t>(n));
        }

        const size_t sp1 = req.find(' ');
        const size_t sp2 = (sp1 != std::string::npos) ? req.find(' ', sp1 + 1u) : std::string::npos;
        if (sp1 == std::string::npos || sp2 == std::string::npos) return;
        const std::string method = req.substr(0u, sp1);
        const std::string path = req.substr(sp1 + 1u, sp2 - sp1 - 1u);

        const auto it = std::find_if(routes_.begin(), routes_.end(), [&](const MockRoute& route) {
            return route.method == method && route.path == path;
        });
        const MockRoute* matched = (it != routes_.end()) ? &(*it) : nullptr;

        if (!matched) {
            const std::string resp =
                "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot Found";
            (void)SendAll(client, resp.data(), resp.size());
            return;
        }

        if (matched->stall_headers) {
            WaitUntilClientClosesOrStop(client, 10000u);
            return;
        }

        const size_t content_len = matched->advertised_length > 0u
            ? matched->advertised_length : matched->body.size();
        std::ostringstream hdr;
        hdr << "HTTP/1.1 " << matched->status << " "
            << (matched->status == 200 ? "OK" : (matched->status == 302 ? "Found" : "Status"))
            << "\r\n";
        if (!matched->location.empty()) {
            hdr << "Location: " << matched->location << "\r\n";
        }
        hdr << "Content-Type: application/octet-stream\r\n";
        hdr << "Content-Length: " << content_len << "\r\n";
        hdr << "Connection: close\r\n\r\n";
        const std::string header_str = hdr.str();
        if (!SendAll(client, header_str.data(), header_str.size())) return;

        if (matched->stall_body) {
            WaitUntilClientClosesOrStop(client, 10000u);
            return;
        }

        if (method == "HEAD" || matched->body.empty()) return;

        if (matched->slow_stream) {
            const size_t chunk = 8192u;
            for (size_t off = 0u; off < matched->body.size() && !stop_.load(std::memory_order_relaxed); ) {
                const size_t rem = matched->body.size() - off;
                const size_t take = rem < chunk ? rem : chunk;
                if (!SendAll(client, reinterpret_cast<const char*>(matched->body.data() + off), take)) {
                    break;
                }
                off += take;
                Sleep(30u);
            }
        } else {
            (void)SendAll(client, reinterpret_cast<const char*>(matched->body.data()), matched->body.size());
        }
    }

    void ServeLoop() {
        while (!stop_.load(std::memory_order_relaxed)) {
            SOCKET client = accept(listen_sock_, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                if (stop_.load(std::memory_order_relaxed)) break;
                continue;
            }
            HandleClient(client);
            shutdown(client, SD_SEND);
            closesocket(client);
        }
    }

    std::vector<MockRoute> routes_;
    SOCKET listen_sock_{INVALID_SOCKET};
    uint16_t port_{0u};
    HANDLE thread_{nullptr};
    std::atomic<bool> stop_{false};
    bool wsa_started_{false};
};

class LauncherUpdateTempFixture : public ::testing::Test {
public:
    void SetUp() override {
        static unsigned counter = 0u;
        ++counter;
        std::error_code ec;
        const std::filesystem::path base = std::filesystem::current_path(ec);
        if (!ec) {
            temp_dir_ = (base / (L"lss_upd_test_" + std::to_wstring(GetCurrentProcessId()) +
                                 L"_" + std::to_wstring(GetTickCount()) + L"_" +
                                 std::to_wstring(counter))).wstring();
            std::filesystem::create_directories(temp_dir_, ec);
            if (ec) temp_dir_.clear();
        }
    }

    void TearDown() override {
        if (!temp_dir_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(temp_dir_, ec);
        }
    }

    std::wstring temp_dir_;
};

TEST(LauncherUpdateProtocolTest, ParseReleaseTagSemVerAndDownloadUrlAllowlist) {
    allure::test()
        .name("Release tag parsing, semver comparison, and HTTPS host allowlist fail closed")
        .description(
            "Auto-update discovery parses GitHub's `/releases/latest` redirect Location header without using the "
            "rate-limited REST API and restricts all download hops to HTTPS GitHub/GitHub CDN hosts.\n\n"
            "This test verifies that:\n\n"
            "1. valid bare tags, GitHub tag URLs, and relative tag paths parse strictly as `vMAJOR.MINOR.PATCH`;\n"
            "2. prerelease suffixes, leading zeros, `/releases` without `/tag/`, and foreign/HTTP URLs fail closed;\n"
            "3. `IsNewerVersion` and `IsAllowedReleaseDownloadUrl` enforce strict upgrade and HTTPS host rules.\n\n"
            "**Technical terms:**\n\n"
            "1. `ParseReleaseTagVersion` — strict stable tag and redirect URL parser.\n"
            "2. `IsAllowedReleaseDownloadUrl` — HTTPS-only host allowlist for `github.com` and GitHub release CDNs.")
        .epic("Storage, Launcher & Localization")
        .feature("GitHub Launcher Auto-Update")
        .story("Release tag discovery and URL allowlist guardrails")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify valid tag and GitHub URL parsing", [&]() {
        SemanticVersion v{};
        CheckTrue("Bare tag v1.2.3 parses", ParseReleaseTagVersion(L"v1.2.3", &v));
        CheckEq("major == 1", v.major, 1u);
        CheckEq("minor == 2", v.minor, 2u);
        CheckEq("patch == 3", v.patch, 3u);

        CheckTrue("Full GitHub tag URL parses",
                  ParseReleaseTagVersion(L"https://github.com/Jollfye/dow2-lss/releases/tag/v2.10.0", &v));
        CheckEq("URL major == 2", v.major, 2u);
        CheckEq("URL minor == 10", v.minor, 10u);
        CheckEq("URL patch == 0", v.patch, 0u);

        CheckTrue("Relative tag path parses",
                  ParseReleaseTagVersion(L"/Jollfye/dow2-lss/releases/tag/v1.0.5", &v));
        CheckEq("Relative patch == 5", v.patch, 5u);
    });

    allure::step("Verify invalid tags, prereleases, and untrusted hosts fail closed", [&]() {
        SemanticVersion v{};
        CheckFalse("Reject /releases without /tag/ (draft/prerelease-only repo)",
                   ParseReleaseTagVersion(L"https://github.com/Jollfye/dow2-lss/releases", &v));
        CheckFalse("Reject prerelease suffix v1.1.0-rc1",
                   ParseReleaseTagVersion(L"https://github.com/Jollfye/dow2-lss/releases/tag/v1.1.0-rc1", &v));
        CheckFalse("Reject leading zero v01.0.0", ParseReleaseTagVersion(L"v01.0.0", &v));
        CheckFalse("Reject non-GitHub HTTPS host",
                   ParseReleaseTagVersion(L"https://evil.example/Jollfye/dow2-lss/releases/tag/v9.9.9", &v));
        CheckFalse("Reject plaintext http:// tag URL",
                   ParseReleaseTagVersion(L"http://github.com/Jollfye/dow2-lss/releases/tag/v1.1.0", &v));
        CheckFalse("Reject query string on tag URL",
                   ParseReleaseTagVersion(L"https://github.com/Jollfye/dow2-lss/releases/tag/v1.1.0?foo=1", &v));
    });

    allure::step("Verify semver ordering, URL builders, and HTTPS host allowlist", [&]() {
        CheckTrue("1.0.1 > 1.0.0", IsNewerVersion({1u, 0u, 1u}, {1u, 0u, 0u}));
        CheckTrue("1.1.0 > 1.0.9", IsNewerVersion({1u, 1u, 0u}, {1u, 0u, 9u}));
        CheckTrue("2.0.0 > 1.99.99", IsNewerVersion({2u, 0u, 0u}, {1u, 99u, 99u}));
        CheckFalse("1.0.0 not newer than 1.0.0", IsNewerVersion({1u, 0u, 0u}, {1u, 0u, 0u}));
        CheckFalse("0.9.9 not newer than 1.0.0", IsNewerVersion({0u, 9u, 9u}, {1u, 0u, 0u}));

        CheckEq("FormatReleaseTag(1.2.3)", FormatReleaseTag({1u, 2u, 3u}), std::wstring(L"v1.2.3"));
        CheckEq("ReleasePageUrl", ReleasePageUrl({1u, 2u, 0u}),
                std::wstring(L"https://github.com/Jollfye/dow2-lss/releases/tag/v1.2.0"));
        CheckEq("ReleaseAssetUrl", ReleaseAssetUrl({1u, 2u, 0u}, L"LSS.zip"),
                std::wstring(L"https://github.com/Jollfye/dow2-lss/releases/download/v1.2.0/LSS.zip"));
        CheckTrue("Unsafe traversal asset filename rejected",
                  ReleaseAssetUrl({1u, 2u, 0u}, L"../LSS.zip").empty());

        CheckTrue("Allow github.com HTTPS",
                  IsAllowedReleaseDownloadUrl(L"https://github.com/Jollfye/dow2-lss/releases/download/v1.1.0/LSS.zip"));
        CheckTrue("Allow release-assets.githubusercontent.com",
                  IsAllowedReleaseDownloadUrl(L"https://release-assets.githubusercontent.com/asset/123?sig=abc"));
        CheckTrue("Allow objects.githubusercontent.com",
                  IsAllowedReleaseDownloadUrl(L"https://objects.githubusercontent.com/asset/123"));
        CheckFalse("Reject plaintext HTTP",
                   IsAllowedReleaseDownloadUrl(L"http://github.com/Jollfye/dow2-lss/releases/download/v1.1.0/LSS.zip"));
        CheckFalse("Reject userinfo spoof github.com@evil.example",
                   IsAllowedReleaseDownloadUrl(L"https://github.com@evil.example/LSS.zip"));
        CheckFalse("Reject suffix spoof github.com.evil.example",
                   IsAllowedReleaseDownloadUrl(L"https://github.com.evil.example/LSS.zip"));
        CheckFalse("Reject non-443 explicit port",
                   IsAllowedReleaseDownloadUrl(L"https://github.com:8443/Jollfye/dow2-lss/releases/download/v1.1.0/LSS.zip"));
    });
}

TEST(LauncherUpdateProtocolTest, ParseSha256SumsAndRejectConflictingDuplicates) {
    allure::test()
        .name("SHA256SUMS parser normalizes valid entries and fails closed on conflicting duplicates")
        .description(
            "Release archives are verified against tag-pinned `SHA256SUMS.txt` before ZIP parsing begins.\n\n"
            "This test verifies that:\n\n"
            "1. UTF-8 BOM, CRLF/LF, binary `*` mode, and `./` prefixes parse to uppercase 64-char SHA-256 hex;\n"
            "2. missing filenames and duplicate entries with conflicting digests fail closed.")
        .epic("Storage, Launcher & Localization")
        .feature("GitHub Launcher Auto-Update")
        .story("Cryptographic checksum manifest parsing")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    const std::string sums =
        "\xEF\xBB\xBF"
        "1b94142d96be2c8861139ff609ecd600e4472688c5a38b86192c4c5bf9ee55ae  LSS.zip\r\n"
        "79d71243a9760459c1425be1106252108dfd0062027b85decc56f4d20614c1ec *./LSSFS.zip\n";

    char hex[65] = {};
    CheckTrue("Parses LSS.zip from BOM+CRLF file",
              ParseSha256SumsLine(sums.data(), sums.size(), "LSS.zip", &hex));
    CheckEq("Normalized uppercase LSS.zip digest", std::string(hex),
            std::string("1B94142D96BE2C8861139FF609ECD600E4472688C5A38B86192C4C5BF9EE55AE"));

    CheckTrue("Parses ./LSSFS.zip with binary star",
              ParseSha256SumsLine(sums.data(), sums.size(), "LSSFS.zip", &hex));
    CheckEq("Normalized uppercase LSSFS.zip digest", std::string(hex),
            std::string("79D71243A9760459C1425BE1106252108DFD0062027B85DECC56F4D20614C1EC"));

    CheckFalse("Missing entry returns false",
               ParseSha256SumsLine(sums.data(), sums.size(), "Other.zip", &hex));

    const std::string conflicting =
        "1b94142d96be2c8861139ff609ecd600e4472688c5a38b86192c4c5bf9ee55ae  LSS.zip\n"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa  LSS.zip\n";
    CheckFalse("Conflicting duplicate LSS.zip digests fail closed",
               ParseSha256SumsLine(conflicting.data(), conflicting.size(), "LSS.zip", &hex));
}

TEST(LauncherUpdateProtocolTest, ExtractSingleExeFromZipValidatesDeflateStoreCrcAndPe32) {
    allure::test()
        .name("In-process ZIP extractor validates deflate/store, CRC-32, bounds, and PE32 x86 EXE headers")
        .description(
            "Downloaded release ZIPs are unpacked in-process using static `zlib` raw inflate without spawning "
            "external archivers.\n\n"
            "This test verifies that:\n\n"
            "1. valid single-entry Deflate (Method 8) and Store (Method 0) archives containing a PE32 x86 EXE extract byte-identically;\n"
            "2. wrong entry name, multi-entry counts, bad CRC-32, oversized payloads, PE32+ (64-bit), and DLL images fail closed.")
        .epic("Storage, Launcher & Localization")
        .feature("GitHub Launcher Auto-Update")
        .story("In-process ZIP extraction and PE32 validation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    const std::vector<uint8_t> pe32_exe = BuildSyntheticPe(0x014Cu, 0x010Bu, 0x0102u, 4096u, 0x33u);

    allure::step("Verify Method 8 (Deflate) and Method 0 (Store) extraction", [&]() {
        const std::vector<uint8_t> zip_deflate = BuildSingleEntryZip("LssLauncher.exe", pe32_exe, true);
        std::vector<uint8_t> out;
        std::wstring err;
        CheckTrue("Deflate ZIP extracts cleanly",
                  ExtractSingleExeFromZip(zip_deflate.data(), zip_deflate.size(), "LssLauncher.exe",
                                          kMaxReleaseExeBytes, &out, &err));
        CheckTrue("Deflate extracted bytes match input", out == pe32_exe);

        const std::vector<uint8_t> zip_store = BuildSingleEntryZip("LssLauncher.exe", pe32_exe, false);
        CheckTrue("Store ZIP extracts cleanly",
                  ExtractSingleExeFromZip(zip_store.data(), zip_store.size(), "LssLauncher.exe",
                                          kMaxReleaseExeBytes, &out, &err));
        CheckTrue("Store extracted bytes match input", out == pe32_exe);
    });

    allure::step("Verify malformed, mismatched, and non-PE32 archives fail closed", [&]() {
        std::vector<uint8_t> out;
        std::wstring err;

        const std::vector<uint8_t> wrong_name = BuildSingleEntryZip("Other.exe", pe32_exe, true);
        CheckFalse("Wrong entry name rejected",
                   ExtractSingleExeFromZip(wrong_name.data(), wrong_name.size(), "LssLauncher.exe",
                                           kMaxReleaseExeBytes, &out, &err));

        const std::vector<uint8_t> bad_crc = BuildSingleEntryZip("LssLauncher.exe", pe32_exe, true, 1u);
        CheckFalse("Corrupted CRC-32 rejected",
                   ExtractSingleExeFromZip(bad_crc.data(), bad_crc.size(), "LssLauncher.exe",
                                           kMaxReleaseExeBytes, &out, &err));

        const std::vector<uint8_t> multi_entry = BuildSingleEntryZip("LssLauncher.exe", pe32_exe, true, 0u, 2u);
        CheckFalse("Multi-entry ZIP rejected",
                   ExtractSingleExeFromZip(multi_entry.data(), multi_entry.size(), "LssLauncher.exe",
                                           kMaxReleaseExeBytes, &out, &err));

        const std::vector<uint8_t> normal_zip = BuildSingleEntryZip("LssLauncher.exe", pe32_exe, true);
        CheckFalse("Zip bomb exceeding max_exe_bytes rejected",
                   ExtractSingleExeFromZip(normal_zip.data(), normal_zip.size(), "LssLauncher.exe",
                                           1024u, &out, &err));

        const std::vector<uint8_t> pe64_exe = BuildSyntheticPe(0x8664u, 0x020Bu, 0x0022u, 256u, 0x11u);
        const std::vector<uint8_t> pe64_zip = BuildSingleEntryZip("LssLauncher.exe", pe64_exe, true);
        CheckFalse("64-bit PE32+ executable rejected",
                   ExtractSingleExeFromZip(pe64_zip.data(), pe64_zip.size(), "LssLauncher.exe",
                                           kMaxReleaseExeBytes, &out, &err));

        const std::vector<uint8_t> pe32_dll = BuildSyntheticPe(0x014Cu, 0x010Bu, 0x2102u, 256u, 0x22u);
        const std::vector<uint8_t> dll_zip = BuildSingleEntryZip("LssLauncher.exe", pe32_dll, true);
        CheckFalse("PE32 DLL rejected where EXE is required",
                   ExtractSingleExeFromZip(dll_zip.data(), dll_zip.size(), "LssLauncher.exe",
                                           kMaxReleaseExeBytes, &out, &err));
    });
}

TEST_F(LauncherUpdateTempFixture, LoopbackHttpCheckLatestReleaseDiscoveryCases) {
    allure::test()
        .name("WinHTTP HEAD probe handles newer release, up-to-date, prerelease-only, 404, and cancel")
        .description(
            "Uses a real WinSock2 loopback HTTP server to verify `CheckLatestRelease` over WinHTTP.\n\n"
            "This test verifies that:\n\n"
            "1. a 302 redirect to `/releases/tag/v1.2.0` reports `found=true` when current is `1.0.0` and `found=false` when current is `1.2.0`;\n"
            "2. a 302 redirect to `/releases` (prerelease/draft-only repo) or HTTP 404 reports `found=false` without error;\n"
            "3. pre-cancelled requests fail closed immediately.")
        .epic("Storage, Launcher & Localization")
        .feature("GitHub Launcher Auto-Update")
        .story("WinHTTP loopback release discovery")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    LoopbackHttpServer server;
    server.AddRoute({"HEAD", "/newer/releases/latest", 302,
                     "https://github.com/Jollfye/dow2-lss/releases/tag/v1.2.0", {}, false, false, false, 0u});
    server.AddRoute({"HEAD", "/prerelease-only/releases/latest", 302,
                     "https://github.com/Jollfye/dow2-lss/releases", {}, false, false, false, 0u});
    server.AddRoute({"HEAD", "/missing/releases/latest", 404, "", {}, false, false, false, 0u});
    server.AddRoute({"HEAD", "/stalled/releases/latest", 200, "", {}, false, true, false, 0u});
    ASSERT_TRUE(server.Start());

    std::atomic<bool> cancel{false};
    RemoteReleaseInfo info{};

    const std::wstring newer_url = server.UrlFor(L"/newer/releases/latest");
    CheckTrue("HEAD probe succeeds for newer v1.2.0",
              CheckLatestRelease({1u, 0u, 0u}, &cancel, &info, newer_url.c_str()));
    CheckTrue("Reports update found", info.found);
    CheckEq("Parsed tag is v1.2.0", info.tag, std::wstring(L"v1.2.0"));
    CheckEq("Release URL matches tag", info.release_url,
            std::wstring(L"https://github.com/Jollfye/dow2-lss/releases/tag/v1.2.0"));

    CheckTrue("HEAD probe succeeds when already at v1.2.0",
              CheckLatestRelease({1u, 2u, 0u}, &cancel, &info, newer_url.c_str()));
    CheckFalse("No update reported when already current", info.found);

    const std::wstring pre_url = server.UrlFor(L"/prerelease-only/releases/latest");
    CheckTrue("HEAD probe succeeds cleanly on /releases redirect",
              CheckLatestRelease({1u, 0u, 0u}, &cancel, &info, pre_url.c_str()));
    CheckFalse("Prerelease/draft-only redirect reports no update", info.found);

    const std::wstring missing_url = server.UrlFor(L"/missing/releases/latest");
    CheckTrue("HEAD probe treats 404 cleanly",
              CheckLatestRelease({1u, 0u, 0u}, &cancel, &info, missing_url.c_str()));
    CheckFalse("404 reports no update", info.found);

    cancel.store(true, std::memory_order_relaxed);
    CheckFalse("Cancelled probe returns false",
               CheckLatestRelease({1u, 0u, 0u}, &cancel, &info, newer_url.c_str()));

    // Verify stalled HEAD probe aborts promptly (< 1s) when cancel fires mid-wait.
    struct DelayedCancel {
        std::atomic<bool>* flag{nullptr};
        DWORD delay_ms{150u};
    };
    auto cancel_thread_fn = [](void* raw) -> DWORD WINAPI {
        auto* dc = static_cast<DelayedCancel*>(raw);
        Sleep(dc->delay_ms);
        dc->flag->store(true, std::memory_order_release);
        return 0u;
    };
    cancel.store(false, std::memory_order_relaxed);
    DelayedCancel delayed{&cancel, 150u};
    const std::wstring stalled_url = server.UrlFor(L"/stalled/releases/latest");
    const ULONGLONG t0 = GetTickCount64();
    ScopedThread cancel_thr(CreateThread(nullptr, 0u, cancel_thread_fn, &delayed, 0u, nullptr));
    ASSERT_TRUE(cancel_thr.h != nullptr);
    const bool stalled_ok = CheckLatestRelease({1u, 0u, 0u}, &cancel, &info, stalled_url.c_str());
    const ULONGLONG elapsed_ms = GetTickCount64() - t0;
    CheckFalse("Stalled HEAD probe returns false when cancelled", stalled_ok);
    CheckTrue("Stalled HEAD probe aborts within 1000 ms", elapsed_ms < 1000u);
}

TEST_F(LauncherUpdateTempFixture, LoopbackHttpDownloadVerifyProgressCancelAndErrors) {
    allure::test()
        .name("WinHTTP download verifies SHA-256, follows redirect, streams progress, extracts PE32, and supports cancel")
        .description(
            "Uses a real WinSock2 loopback HTTP server to exercise `DownloadAndExtractReleaseExe` end-to-end.\n\n"
            "This test verifies that:\n\n"
            "1. valid `SHA256SUMS.txt` + redirected deflated `LSS.zip` downloads with monotonic progress callbacks and stages byte-identical PE32 EXE;\n"
            "2. tampered ZIP bytes fail with `ChecksumMismatch` and leave no staged file;\n"
            "3. valid-checksum ZIP with non-PE32 payload fails with `ArchiveInvalid`;\n"
            "4. cancelling mid-stream aborts cleanly with `Cancelled` and leaves no staged file.")
        .epic("Storage, Launcher & Localization")
        .feature("GitHub Launcher Auto-Update")
        .story("WinHTTP streaming download, verification, and cancellation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("blocker")
        .tag("cpp");

    ASSERT_FALSE(temp_dir_.empty());

    const std::vector<uint8_t> good_exe = BuildSyntheticPe(0x014Cu, 0x010Bu, 0x0102u, 48u * 1024u, 0x5Au);
    const std::vector<uint8_t> good_zip = BuildSingleEntryZip("LssLauncher.exe", good_exe, true);
    char good_zip_sha[65] = {};
    char good_exe_sha[65] = {};
    ASSERT_TRUE(lss::ui::Sha256HexOf(good_zip.data(), static_cast<unsigned>(good_zip.size()), good_zip_sha));
    ASSERT_TRUE(lss::ui::Sha256HexOf(good_exe.data(), static_cast<unsigned>(good_exe.size()), good_exe_sha));

    const std::string good_sums_str =
        std::string(good_zip_sha) + "  LSS.zip\n" +
        std::string(good_exe_sha) + "  LssLauncher.exe\n";
    const std::vector<uint8_t> good_sums(good_sums_str.begin(), good_sums_str.end());

    std::vector<uint8_t> tampered_zip = good_zip;
    tampered_zip[tampered_zip.size() / 2u] ^= 0xFFu;

    const std::vector<uint8_t> bad_pe64 = BuildSyntheticPe(0x8664u, 0x020Bu, 0x0022u, 1024u, 0x77u);
    const std::vector<uint8_t> bad_arch_zip = BuildSingleEntryZip("LssLauncher.exe", bad_pe64, true);
    char bad_arch_sha[65] = {};
    ASSERT_TRUE(lss::ui::Sha256HexOf(bad_arch_zip.data(), static_cast<unsigned>(bad_arch_zip.size()), bad_arch_sha));
    const std::string bad_arch_sums_str = std::string(bad_arch_sha) + "  LSS.zip\n";
    const std::vector<uint8_t> bad_arch_sums(bad_arch_sums_str.begin(), bad_arch_sums_str.end());

    // Large slow-streamed payload for deterministic mid-transfer cancel test.
    const std::vector<uint8_t> slow_body(160u * 1024u, 0xABu);
    char slow_sha[65] = {};
    ASSERT_TRUE(lss::ui::Sha256HexOf(slow_body.data(), static_cast<unsigned>(slow_body.size()), slow_sha));
    const std::string slow_sums_str = std::string(slow_sha) + "  LSS.zip\n";
    const std::vector<uint8_t> slow_sums(slow_sums_str.begin(), slow_sums_str.end());

    LoopbackHttpServer server;
    // Happy path with 302 redirect on ZIP
    server.AddRoute({"GET", "/good/SHA256SUMS.txt", 200, "", good_sums, false, false, false, 0u});
    server.AddRoute({"GET", "/good/LSS.zip", 302, "/cdn/LSS.zip", {}, false, false, false, 0u});
    server.AddRoute({"GET", "/cdn/LSS.zip", 200, "", good_zip, false, false, false, 0u});
    // Checksum mismatch path
    server.AddRoute({"GET", "/badsum/SHA256SUMS.txt", 200, "", good_sums, false, false, false, 0u});
    server.AddRoute({"GET", "/badsum/LSS.zip", 200, "", tampered_zip, false, false, false, 0u});
    // Archive invalid path (valid SHA-256 of a PE32+ archive)
    server.AddRoute({"GET", "/badarch/SHA256SUMS.txt", 200, "", bad_arch_sums, false, false, false, 0u});
    server.AddRoute({"GET", "/badarch/LSS.zip", 200, "", bad_arch_zip, false, false, false, 0u});
    // Slow cancel path
    server.AddRoute({"GET", "/slow/SHA256SUMS.txt", 200, "", slow_sums, false, false, false, 0u});
    server.AddRoute({"GET", "/slow/LSS.zip", 200, "", slow_body, true, false, false, 0u});
    // Stalled body cancel path (headers sent with Content-Length=65536, zero body bytes ever sent)
    server.AddRoute({"GET", "/stalled/SHA256SUMS.txt", 200, "", slow_sums, false, false, false, 0u});
    server.AddRoute({"GET", "/stalled/LSS.zip", 200, "", {}, false, false, true, 65536u});
    ASSERT_TRUE(server.Start());

    RemoteReleaseInfo rel{};
    rel.found = true;
    rel.version = {1u, 2u, 0u};
    rel.tag = L"v1.2.0";

    allure::step("Download, follow redirect, report progress, and stage verified PE32 EXE", [&]() {
        struct ProgressTrace {
            unsigned calls{0u};
            uint64_t last_done{0u};
            uint64_t last_total{0u};
            bool monotonic{true};
        } trace{};
        auto on_prog = [](const DownloadProgress& p, void* ctx) {
            auto* t = static_cast<ProgressTrace*>(ctx);
            ++t->calls;
            if (p.bytes_done < t->last_done) t->monotonic = false;
            t->last_done = p.bytes_done;
            t->last_total = p.bytes_total;
        };

        std::atomic<bool> cancel{false};
        const std::wstring staged = temp_dir_ + L"\\LssLauncher.exe.new";
        const std::wstring base = server.UrlFor(L"/good/");
        const UpdateDownloadStatus st = DownloadAndExtractReleaseExe(
            rel, L"LSS.zip", "LssLauncher.exe", staged, &cancel, on_prog, &trace, base.c_str());

        std::ostringstream oss;
        oss << "{\"zip_bytes\": " << good_zip.size()
            << ", \"exe_bytes\": " << good_exe.size()
            << ", \"progress_calls\": " << trace.calls
            << ", \"last_done\": " << trace.last_done
            << ", \"last_total\": " << trace.last_total << "}";
        AttachJson("Loopback verified download summary", oss.str());

        CheckEq("Status is Ok", static_cast<int>(st), static_cast<int>(UpdateDownloadStatus::Ok));
        CheckGt("Progress callback invoked at least twice", trace.calls, 1u);
        CheckTrue("Progress bytes_done monotonic", trace.monotonic);
        CheckEq("Final bytes_done == zip size", trace.last_done, static_cast<uint64_t>(good_zip.size()));
        CheckEq("Final bytes_total == zip size", trace.last_total, static_cast<uint64_t>(good_zip.size()));

        std::vector<uint8_t> on_disk;
        CheckTrue("Staged EXE exists and reads back", ReadBinaryFile(staged, &on_disk));
        CheckTrue("Staged EXE matches extracted PE32 bytes", on_disk == good_exe);
    });

    allure::step("Tampered archive fails with ChecksumMismatch", [&]() {
        std::atomic<bool> cancel{false};
        const std::wstring staged = temp_dir_ + L"\\tampered.exe.new";
        const std::wstring base = server.UrlFor(L"/badsum/");
        const UpdateDownloadStatus st = DownloadAndExtractReleaseExe(
            rel, L"LSS.zip", "LssLauncher.exe", staged, &cancel, nullptr, nullptr, base.c_str());
        CheckEq("Status is ChecksumMismatch", static_cast<int>(st),
                static_cast<int>(UpdateDownloadStatus::ChecksumMismatch));
        CheckFalse("No staged file left after ChecksumMismatch", FileExists(staged));
    });

    allure::step("Valid-hash PE32+ archive fails with ArchiveInvalid", [&]() {
        std::atomic<bool> cancel{false};
        const std::wstring staged = temp_dir_ + L"\\badarch.exe.new";
        const std::wstring base = server.UrlFor(L"/badarch/");
        const UpdateDownloadStatus st = DownloadAndExtractReleaseExe(
            rel, L"LSS.zip", "LssLauncher.exe", staged, &cancel, nullptr, nullptr, base.c_str());
        CheckEq("Status is ArchiveInvalid", static_cast<int>(st),
                static_cast<int>(UpdateDownloadStatus::ArchiveInvalid));
        CheckFalse("No staged file left after ArchiveInvalid", FileExists(staged));
    });

    allure::step("Mid-stream cancel aborts with Cancelled", [&]() {
        struct CancelCtx {
            std::atomic<bool>* cancel{nullptr};
            unsigned seen_nonzero{0u};
        };
        std::atomic<bool> cancel{false};
        CancelCtx ctx{&cancel, 0u};
        auto on_prog = [](const DownloadProgress& p, void* raw) {
            auto* c = static_cast<CancelCtx*>(raw);
            if (p.bytes_done > 0u) {
                ++c->seen_nonzero;
                c->cancel->store(true, std::memory_order_relaxed);
            }
        };
        const std::wstring staged = temp_dir_ + L"\\cancelled.exe.new";
        const std::wstring base = server.UrlFor(L"/slow/");
        const UpdateDownloadStatus st = DownloadAndExtractReleaseExe(
            rel, L"LSS.zip", "LssLauncher.exe", staged, &cancel, on_prog, &ctx, base.c_str());
        CheckEq("Status is Cancelled", static_cast<int>(st),
                static_cast<int>(UpdateDownloadStatus::Cancelled));
        CheckGt("Cancel triggered after receiving partial stream", ctx.seen_nonzero, 0u);
        CheckFalse("No staged file left after Cancelled", FileExists(staged));
    });

    allure::step("Stalled network body aborts within 1s on external cancel", [&]() {
        struct DelayedCancel {
            std::atomic<bool>* flag{nullptr};
            DWORD delay_ms{150u};
        };
        auto cancel_fn = [](void* raw) -> DWORD WINAPI {
            auto* dc = static_cast<DelayedCancel*>(raw);
            Sleep(dc->delay_ms);
            dc->flag->store(true, std::memory_order_release);
            return 0u;
        };
        std::atomic<bool> cancel{false};
        DelayedCancel delayed{&cancel, 150u};
        const std::wstring staged = temp_dir_ + L"\\stalled_cancel.exe.new";
        const std::wstring base = server.UrlFor(L"/stalled/");
        const ULONGLONG t0 = GetTickCount64();
        ScopedThread cancel_thr(CreateThread(nullptr, 0u, cancel_fn, &delayed, 0u, nullptr));
        ASSERT_TRUE(cancel_thr.h != nullptr);
        const UpdateDownloadStatus st = DownloadAndExtractReleaseExe(
            rel, L"LSS.zip", "LssLauncher.exe", staged, &cancel, nullptr, nullptr, base.c_str());
        const ULONGLONG elapsed_ms = GetTickCount64() - t0;

        std::ostringstream oss;
        oss << "{\"elapsed_ms\": " << elapsed_ms << ", \"status\": " << static_cast<int>(st) << "}";
        AttachJson("Stalled download async cancel timing", oss.str());

        CheckEq("Stalled stream status is Cancelled", static_cast<int>(st),
                static_cast<int>(UpdateDownloadStatus::Cancelled));
        CheckTrue("Stalled stream aborted within 1000 ms", elapsed_ms < 1000u);
        CheckFalse("No staged file left after stalled cancel", FileExists(staged));
    });
}

TEST_F(LauncherUpdateTempFixture, SelfUpdateArgsStagingSweepElevatedApplyAndRollback) {
    allure::test()
        .name("Self-update CLI parsing, staging paths, artifact sweep, elevated swap, and rollback")
        .description(
            "Verifies local self-update lifecycle primitives without modifying the live game install.\n\n"
            "This test verifies that:\n\n"
            "1. `ParsePostUpdateArgs` parses `--lss-post-update` and `--lss-elevated-apply` and fails closed on invalid flags;\n"
            "2. `ResolveStagingExePath` uses `<exe>.new` in writable dirs and `.exe` under `%LOCALAPPDATA%` on fallback;\n"
            "3. `SweepStaleUpdateArtifacts` and `WaitForParentAndCleanupOld` remove `.old`/`.new` safely;\n"
            "4. `ExecuteElevatedApply` swaps target EXE + calls install callback, and rolls back cleanly if install fails;\n"
            "5. `SwapSelfAndRestart` rolls back target EXE if spawning the staged file fails.")
        .epic("Storage, Launcher & Localization")
        .feature("GitHub Launcher Auto-Update")
        .story("Self-update handoff, staging, and rollback invariants")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    ASSERT_FALSE(temp_dir_.empty());

    allure::step("Verify ParsePostUpdateArgs normal, post-update, elevated, and invalid cases", [&]() {
        wchar_t arg0[] = L"LssLauncher.exe";
        wchar_t normal1[] = L"--window";
        wchar_t* normal_argv[] = {arg0, normal1};
        PostUpdateOptions opts{};
        CheckTrue("Normal flags pass cleanly", ParsePostUpdateArgs(2, normal_argv, &opts));
        CheckFalse("Normal launch is not active post-update", opts.active);

        wchar_t pu[] = L"--lss-post-update";
        wchar_t wh[] = L"--wait-pid-handle";
        wchar_t wh_v[] = L"42";
        wchar_t co[] = L"--cleanup-old";
        wchar_t co_v[] = L"C:\\Games\\LssLauncher.exe.old";
        wchar_t ar[] = L"--apply-game-root";
        wchar_t ar_v[] = L"C:\\Games\\DoW2";
        wchar_t ut[] = L"--updated-tag";
        wchar_t ut_v[] = L"v1.2.0";
        wchar_t lg[] = L"--language";
        wchar_t lg_v[] = L"3";
        wchar_t ju[] = L"--join-uri";
        wchar_t ju_v[] = L"dow2lss://join/12345678";
        wchar_t nm[] = L"--no-movies";
        wchar_t dp[] = L"--display";
        wchar_t dp_v[] = L"2";
        wchar_t* pu_argv[] = {arg0, pu, wh, wh_v, co, co_v, ar, ar_v, ut, ut_v, lg, lg_v, ju, ju_v, nm, dp, dp_v};
        CheckTrue("Full --lss-post-update parses", ParsePostUpdateArgs(17, pu_argv, &opts));
        CheckTrue("opts.active == true", opts.active);
        CheckFalse("opts.elevated_apply == false", opts.elevated_apply);
        CheckEq("wait_parent_handle == 42", opts.wait_parent_handle, static_cast<uintptr_t>(42u));
        CheckEq("language_index == 3", opts.language_index, 3);
        CheckTrue("has_media_flags == true", opts.has_media_flags);
        CheckTrue("skip_movies == true", opts.skip_movies);
        CheckEq("target_display == 2", opts.target_display, 2u);
        CheckEq("updated_tag == v1.2.0", opts.updated_tag, std::wstring(L"v1.2.0"));
        CheckEq("join_uri preserved", opts.join_uri, std::wstring(L"dow2lss://join/12345678"));

        wchar_t bad_lang[] = L"99";
        wchar_t* bad_pu_argv[] = {arg0, pu, lg, bad_lang};
        CheckFalse("Out-of-range --language fails closed", ParsePostUpdateArgs(4, bad_pu_argv, &opts));

        wchar_t el[] = L"--lss-elevated-apply";
        wchar_t te[] = L"--target-exe";
        wchar_t te_v[] = L"C:\\Program Files (x86)\\DoW2\\LSS\\LssLauncher.exe";
        wchar_t se[] = L"--staged-exe";
        wchar_t se_v[] = L"C:\\Users\\Test\\AppData\\Local\\LastStandSolo\\update\\LssLauncher.exe";
        wchar_t* el_argv[] = {arg0, el, te, te_v, se, se_v, ar, ar_v};
        CheckTrue("Valid --lss-elevated-apply parses", ParsePostUpdateArgs(8, el_argv, &opts));
        CheckTrue("opts.elevated_apply == true", opts.elevated_apply);
        CheckEq("target_exe_path parsed", opts.target_exe_path, std::wstring(te_v));
        CheckEq("staged_exe_path parsed", opts.staged_exe_path, std::wstring(se_v));

        wchar_t* missing_se_argv[] = {arg0, el, te, te_v};
        CheckFalse("Elevated apply missing --staged-exe fails closed",
                   ParsePostUpdateArgs(4, missing_se_argv, &opts));

        // Verify Windows CommandLineToArgvW round-trip with Program Files (x86) spaces & parentheses.
        const std::wstring space_exe =
            L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - Retribution\\LSS\\LssLauncher.exe";
        const std::wstring space_root =
            L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - Retribution";
        const std::wstring cmdline =
            L"\"" + space_exe + L"\" --lss-post-update --cleanup-old \"" + space_exe +
            L".old\" --apply-game-root \"" + space_root + L"\" --updated-tag \"v1.2.0\"";
        int cmd_argc = 0;
        wchar_t** cmd_argv = CommandLineToArgvW(cmdline.c_str(), &cmd_argc);
        ASSERT_TRUE(cmd_argv != nullptr);
        const bool roundtrip_ok = ParsePostUpdateArgs(cmd_argc, cmd_argv, &opts);
        LocalFree(static_cast<void*>(cmd_argv));
        CheckTrue("CommandLineToArgvW space-path round-trip parses", roundtrip_ok);
        CheckEq("Space-path cleanup_old_path intact", opts.cleanup_old_path, space_exe + L".old");
        CheckEq("Space-path apply_game_root intact", opts.apply_game_root, space_root);
    });

    allure::step("Verify staging path resolution and stale artifact sweep", [&]() {
        const std::wstring target = temp_dir_ + L"\\LssLauncher.exe";
        bool used_fb = true;
        const std::wstring same_dir = ResolveStagingExePath(target, false, &used_fb);
        CheckFalse("Writable directory uses same-dir staging", used_fb);
        CheckEq("Same-dir staging path is <exe>.new", same_dir, target + L".new");

        const std::wstring fb_path = ResolveStagingExePath(target, true, &used_fb);
        CheckTrue("Forced fallback reports used_fallback=true", used_fb);
        CheckTrue("Fallback staging ends with .exe for ShellExecute runas",
                  fb_path.size() > 15u &&
                  fb_path.compare(fb_path.size() - 15u, 15u, L"LssLauncher.exe") == 0);

        const std::vector<uint8_t> dummy{1u, 2u, 3u, 4u};
        ASSERT_TRUE(WriteBinaryFile(target, dummy));
        ASSERT_TRUE(WriteBinaryFile(target + L".old", dummy));
        ASSERT_TRUE(WriteBinaryFile(target + L".new", dummy));
        SweepStaleUpdateArtifacts(target);
        CheckTrue("Main EXE preserved by sweep", FileExists(target));
        CheckFalse(".old deleted by sweep", FileExists(target + L".old"));
        CheckFalse(".new deleted by sweep", FileExists(target + L".new"));

        ASSERT_TRUE(WriteBinaryFile(target + L".old", dummy));
        WaitForParentAndCleanupOld(0u, target + L".old");
        CheckFalse("WaitForParentAndCleanupOld deletes .old", FileExists(target + L".old"));
        WaitForParentAndCleanupOld(0u, target);
        CheckTrue("WaitForParentAndCleanupOld refuses non-.old path", FileExists(target));
    });

    allure::step("Verify ExecuteElevatedApply swap, install callback, and rollback", [&]() {
        const std::vector<uint8_t> v1_bytes = BuildSyntheticPe(0x014Cu, 0x010Bu, 0x0102u, 512u, 0x11u);
        const std::vector<uint8_t> v2_bytes = BuildSyntheticPe(0x014Cu, 0x010Bu, 0x0102u, 768u, 0x99u);
        const std::wstring target = temp_dir_ + L"\\TargetLauncher.exe";
        const std::wstring staged = temp_dir_ + L"\\StagedLauncher.exe";
        ASSERT_TRUE(WriteBinaryFile(target, v1_bytes));
        ASSERT_TRUE(WriteBinaryFile(staged, v2_bytes));

        PostUpdateOptions opts{};
        opts.active = true;
        opts.elevated_apply = true;
        opts.target_exe_path = target;
        opts.staged_exe_path = staged;
        opts.apply_game_root = temp_dir_ + L"\\MockGame";

        // First test rollback when install_fn fails.
        struct InstallProbe {
            std::wstring seen_root;
            bool should_succeed{false};
        } probe{};
        auto install_cb = [](const std::wstring& root, void* ctx) -> bool {
            auto* p = static_cast<InstallProbe*>(ctx);
            p->seen_root = root;
            return p->should_succeed;
        };

        probe.should_succeed = false;
        const int fail_rc = ExecuteElevatedApply(opts, install_cb, &probe);
        CheckEq("ExecuteElevatedApply returns 4 when install_fn fails", fail_rc, 4);
        CheckEq("install_fn received exact apply_game_root", probe.seen_root, opts.apply_game_root);
        std::vector<uint8_t> after_rollback;
        CheckTrue("Target still exists after rollback", ReadBinaryFile(target, &after_rollback));
        CheckTrue("Target restored byte-identically to v1 on rollback", after_rollback == v1_bytes);

        // Now test happy path swap + install_fn success.
        probe.should_succeed = true;
        probe.seen_root.clear();
        const int ok_rc = ExecuteElevatedApply(opts, install_cb, &probe);
        CheckEq("ExecuteElevatedApply returns 0 on success", ok_rc, 0);
        CheckEq("install_fn invoked on happy path", probe.seen_root, opts.apply_game_root);
        std::vector<uint8_t> after_swap;
        CheckTrue("Target reads back after swap", ReadBinaryFile(target, &after_swap));
        CheckTrue("Target now holds exact v2 bytes", after_swap == v2_bytes);
        CheckFalse("Target .old cleaned up when unlocked", FileExists(target + L".old"));
    });

    allure::step("Verify SwapSelfAndRestart rolls back when CreateProcessW fails", [&]() {
        const std::vector<uint8_t> orig_bytes = BuildSyntheticPe(0x014Cu, 0x010Bu, 0x0102u, 256u, 0x44u);
        const std::vector<uint8_t> invalid_exe = {'N', 'O', 'T', '_', 'A', '_', 'P', 'E'};
        const std::wstring self_exe = temp_dir_ + L"\\RollbackSelf.exe";
        const std::wstring staged_exe = self_exe + L".new";
        ASSERT_TRUE(WriteBinaryFile(self_exe, orig_bytes));
        ASSERT_TRUE(WriteBinaryFile(staged_exe, invalid_exe));

        SelfUpdateLaunchParams params{};
        params.self_exe_path = self_exe;
        params.staged_exe_path = staged_exe;
        HANDLE dummy_mutex = nullptr;
        const SelfUpdateSwapStatus st = SwapSelfAndRestart(params, &dummy_mutex);
        CheckEq("Non-runnable staged file reports Failed",
                static_cast<int>(st), static_cast<int>(SelfUpdateSwapStatus::Failed));

        std::vector<uint8_t> restored;
        CheckTrue("Original EXE preserved via rollback", ReadBinaryFile(self_exe, &restored));
        CheckTrue("Original EXE bytes intact after rollback", restored == orig_bytes);
    });
}

} // namespace
