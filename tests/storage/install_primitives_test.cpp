#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include "tests/support/allure_test_helpers.h"
#include "../../src/launcher/install/install_manifest.h"
#include "../../src/launcher/install/wide_path_encoding.h"
#include "../../src/utils/windows_sha256.h"

#include <windows.h>
#include <climits>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckGt;
using lss::test::CheckLt;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

constexpr char kEmptySha256[] =
    "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855";
constexpr char kAbcSha256[] =
    "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";

bool HashAdapter(const void* bytes, unsigned size, char* out) {
    return lss::ui::Sha256HexOf(static_cast<const unsigned char*>(bytes), size, out);
}

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
    ~ScopedHandle() { Close(); }

    void Close() {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
    }

    HANDLE get() const { return handle_; }
    bool valid() const { return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr; }

private:
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    HANDLE handle_;
};

TEST(InstallPrimitivesTest, Sha256MemoryVectorsAndBoundaries) {
    allure::test()
        .name("SHA-256 memory hashing matches NIST vectors and rejects invalid arguments")
        .description(
            "Before installing or verifying mod archives, the launcher computes SHA-256 digests of in-memory manifests and payload buffers.\n\n"
            "This test verifies that:\n\n"
            "1. empty buffers and the standard `\"abc\"` vector produce exact NIST uppercase SHA-256 hex digests;\n"
            "2. multi-block memory buffers (40,000 bytes) hash cleanly into 64 uppercase hexadecimal digits;\n"
            "3. null output buffers and null input buffers with non-zero lengths are rejected safely without crashing.\n\n"
            "**Technical terms:**\n\n"
            "1. `Sha256HexOf` — Windows CryptoAPI SHA-256 wrapper writing 64 uppercase hex digits plus NUL.\n"
            "2. `kEmptySha256` — NIST SHA-256 digest for a 0-byte input (`E3B0C442...`).\n"
            "3. `IsUpperHex` — validator verifying exact uppercase hex length and character range.")
        .epic("Storage, Launcher & Localization")
        .feature("Windows SHA-256 & Portable Atomic File Primitives")
        .story("SHA-256 memory hashing and boundary guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Hash NIST empty and 'abc' test vectors", [&]() {
        char emptyHex[65] = {};
        const unsigned char emptyByte = 0u;
        const bool emptyOk = lss::ui::Sha256HexOf(&emptyByte, 0u, emptyHex);

        const unsigned char abc[] = {'a', 'b', 'c'};
        char abcHex[65] = {};
        const bool abcOk = lss::ui::Sha256HexOf(abc, 3u, abcHex);

        std::ostringstream json;
        json << "{\n"
             << "  \"empty_ok\": " << (emptyOk ? "true" : "false") << ",\n"
             << "  \"empty_hex\": \"" << JsonEscape(emptyHex) << "\",\n"
             << "  \"abc_ok\": " << (abcOk ? "true" : "false") << ",\n"
             << "  \"abc_hex\": \"" << JsonEscape(abcHex) << "\"\n"
             << "}";
        AttachJson("NIST SHA-256 vector digests", json.str());

        allure::step("Verify NIST SHA-256 vector digests", [&]() {
            CheckTrue("Zero-length memory hash succeeds", emptyOk);
            CheckEq("Empty input digest matches NIST vector",
                    std::string(emptyHex), std::string(kEmptySha256));
            CheckTrue("'abc' memory hash succeeds", abcOk);
            CheckEq("'abc' digest matches NIST vector",
                    std::string(abcHex), std::string(kAbcSha256));
        });
    });

    allure::step("Hash multi-block 40,000-byte buffer", [&]() {
        std::vector<unsigned char> large(40000u, 0u);
        for (unsigned i = 0u; i < large.size(); ++i) {
            large[i] = static_cast<unsigned char>(i * 31u + 7u);
        }
        char largeHex[65] = {};
        const bool largeOk = lss::ui::Sha256HexOf(large.data(), static_cast<unsigned>(large.size()), largeHex);
        const bool isHex = lss_package_install::IsUpperHex(largeHex, 64u);

        std::ostringstream json;
        json << "{\n"
             << "  \"byte_count\": " << large.size() << ",\n"
             << "  \"hash_ok\": " << (largeOk ? "true" : "false") << ",\n"
             << "  \"digest\": \"" << JsonEscape(largeHex) << "\"\n"
             << "}";
        AttachJson("Multi-block SHA-256 digest", json.str());

        allure::step("Verify multi-block digest formatting", [&]() {
            CheckTrue("40,000-byte memory hash succeeds", largeOk);
            CheckTrue("Digest consists of 64 uppercase hex characters", isHex);
        });
    });

    allure::step("Exercise null buffer boundary inputs", [&]() {
        const unsigned char abc[] = {'a', 'b', 'c'};
        char hex[65] = {};
        std::memset(hex, 'Z', 64u);
        hex[64] = '\0';

        char nullZeroHex[65] = {};
        const bool nullDataZeroLen = lss::ui::Sha256HexOf(nullptr, 0u, nullZeroHex);
        const bool nullOut = lss::ui::Sha256HexOf(abc, 3u, nullptr);
        const bool nullDataNonZero = lss::ui::Sha256HexOf(nullptr, 3u, hex);
        const char firstCharAfterNullData = hex[0];

        std::ostringstream json;
        json << "{\n"
             << "  \"null_data_zero_len_ok\": " << (nullDataZeroLen ? "true" : "false") << ",\n"
             << "  \"null_data_zero_len_hex\": \"" << JsonEscape(nullZeroHex) << "\",\n"
             << "  \"null_out_rejected\": " << (!nullOut ? "true" : "false") << ",\n"
             << "  \"null_data_nonzero_len_rejected\": " << (!nullDataNonZero ? "true" : "false") << "\n"
             << "}";
        AttachJson("SHA-256 memory boundary results", json.str());

        allure::step("Verify invalid memory hash calls fail closed", [&]() {
            CheckTrue("Null data pointer with length 0 succeeds with empty digest", nullDataZeroLen);
            CheckEq("Null data pointer with length 0 matches empty SHA-256 vector",
                    std::string(nullZeroHex), std::string(kEmptySha256));
            CheckFalse("Null output pointer is rejected (result = false)", nullOut);
            CheckFalse("Null data pointer with length 3 is rejected (result = false)", nullDataNonZero);
            CheckEq("Failed hash clears output string to empty", firstCharAfterNullData, '\0');
        });
    });
}

TEST(InstallPrimitivesTest, Sha256FileHandleHashing) {
    allure::test()
        .name("SHA-256 file handle hashing streams full files, tail offsets, and EOF safely")
        .description(
            "The portable package installer verifies staged and installed files by hashing open Win32 file handles from the current cursor to EOF.\n\n"
            "This test verifies that:\n\n"
            "1. invalid or null file handles and null output pointers are rejected safely;\n"
            "2. hashing a multi-chunk file from offset 0 matches the full in-memory SHA-256 digest;\n"
            "3. hashing from a non-zero offset hashes only the remaining bytes through EOF, and hashing at EOF returns the empty SHA-256 digest.\n\n"
            "**Technical terms:**\n\n"
            "1. `Sha256HexOfFile` — 32 KiB streaming file-handle SHA-256 helper.\n"
            "2. `INVALID_HANDLE_VALUE` — Win32 sentinel handle rejected before `ReadFile`.")
        .epic("Storage, Launcher & Localization")
        .feature("Windows SHA-256 & Portable Atomic File Primitives")
        .story("SHA-256 file handle streaming and cursor semantics")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Reject invalid file handles and null output buffer", [&]() {
        char hex[65] = {};
        const bool invalidHandleOk = lss::ui::Sha256HexOfFile(INVALID_HANDLE_VALUE, hex);
        const bool nullHandleOk = lss::ui::Sha256HexOfFile(nullptr, hex);

        allure::step("Verify invalid handle calls fail closed", [&]() {
            CheckFalse("INVALID_HANDLE_VALUE is rejected (result = false)", invalidHandleOk);
            CheckFalse("Null HANDLE is rejected (result = false)", nullHandleOk);
        });
    });

    wchar_t exePath[MAX_PATH * 2] = {};
    const DWORD pathLen = GetModuleFileNameW(nullptr, exePath, MAX_PATH * 2);
    ASSERT_GT(pathLen, 0u);
    ASSERT_LT(pathLen, static_cast<DWORD>(MAX_PATH * 2));

    ScopedHandle file(CreateFileW(
        exePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    ASSERT_TRUE(file.valid());

    allure::step("Reject null output buffer with an open valid file handle", [&]() {
        const bool nullOutOk = lss::ui::Sha256HexOfFile(file.get(), nullptr);
        CheckFalse("Null output pointer is rejected for open file handle", nullOutOk);
    });

    LARGE_INTEGER fileSize = {};
    ASSERT_TRUE(GetFileSizeEx(file.get(), &fileSize));
    ASSERT_GT(fileSize.QuadPart, 32768);
    ASSERT_LT(fileSize.QuadPart, 32 * 1024 * 1024);

    const unsigned total = static_cast<unsigned>(fileSize.QuadPart);
    std::vector<unsigned char> raw(total);
    DWORD readBytes = 0u;
    ASSERT_TRUE(ReadFile(file.get(), raw.data(), total, &readBytes, nullptr));
    ASSERT_EQ(readBytes, total);

    allure::step("Compare full-file, tail-offset, and EOF handle hashes against memory SHA-256", [&]() {
        char expectedFull[65] = {};
        char actualFull[65] = {};
        const bool memFullOk = lss::ui::Sha256HexOf(raw.data(), total, expectedFull);
        const DWORD seekStart = SetFilePointer(file.get(), 0, nullptr, FILE_BEGIN);
        const bool fileFullOk =
            seekStart != INVALID_SET_FILE_POINTER && lss::ui::Sha256HexOfFile(file.get(), actualFull);

        const unsigned tailOffset = total - 17u;
        char expectedTail[65] = {};
        char actualTail[65] = {};
        const bool memTailOk = lss::ui::Sha256HexOf(raw.data() + tailOffset, 17u, expectedTail);
        const DWORD seekTail =
            SetFilePointer(file.get(), static_cast<LONG>(tailOffset), nullptr, FILE_BEGIN);
        const bool fileTailOk =
            seekTail != INVALID_SET_FILE_POINTER && lss::ui::Sha256HexOfFile(file.get(), actualTail);

        char actualEof[65] = {};
        const DWORD seekEof = SetFilePointer(file.get(), 0, nullptr, FILE_END);
        const bool fileEofOk =
            seekEof != INVALID_SET_FILE_POINTER && lss::ui::Sha256HexOfFile(file.get(), actualEof);

        std::ostringstream json;
        json << "{\n"
             << "  \"file_bytes\": " << total << ",\n"
             << "  \"full_digest\": \"" << JsonEscape(actualFull) << "\",\n"
             << "  \"tail_offset\": " << tailOffset << ",\n"
             << "  \"tail_digest\": \"" << JsonEscape(actualTail) << "\",\n"
             << "  \"eof_digest\": \"" << JsonEscape(actualEof) << "\"\n"
             << "}";
        AttachJson("Streaming file SHA-256 comparison", json.str());

        allure::step("Verify full, tail, and EOF digests match expected vectors", [&]() {
            CheckTrue("Full memory SHA-256 succeeds", memFullOk);
            CheckTrue("Full file handle SHA-256 succeeds", fileFullOk);
            CheckEq("File handle digest from offset 0 matches memory SHA-256",
                    std::string(actualFull), std::string(expectedFull));
            CheckTrue("Tail memory SHA-256 succeeds", memTailOk);
            CheckTrue("Tail file handle SHA-256 succeeds", fileTailOk);
            CheckEq("File handle digest from tail offset matches 17-byte memory SHA-256",
                    std::string(actualTail), std::string(expectedTail));
            CheckTrue("EOF file handle SHA-256 succeeds", fileEofOk);
            CheckEq("File handle digest at EOF matches empty SHA-256 vector",
                    std::string(actualEof), std::string(kEmptySha256));
        });
    });
}

TEST(InstallPrimitivesTest, InstallManifestLayoutAndBounds) {
    allure::test()
        .name("Install manifest path list hash, layout indices, and hex helpers obey bounds")
        .description(
            "The installer pins its complete list of installed mod files with a compile-time SHA-256 hash and keeps transaction state strictly inside the mod directory.\n\n"
            "This test verifies that:\n\n"
            "1. hashing the compiled `InstallPath` table matches the pinned `kPathsSha256` constant and rejects null adapters or output buffers;\n"
            "2. payload/config index bounds match `kPathCount == kPayloadCount + 1` and out-of-range indices return `nullptr`;\n"
            "3. `kStateLeaf` resides inside `kModDirLeaf` and no legacy `Install-State` or `receipt` paths remain;\n"
            "4. `IsUpperHex` accepts valid uppercase digests and rejects lowercase, wrong-length, or null inputs.\n\n"
            "**Technical terms:**\n\n"
            "1. `HashInstallPaths` — concatenates all NUL-terminated `InstallPath(i)` entries and checks the digest.\n"
            "2. `kPathsSha256` — pinned uppercase SHA-256 digest of the compiled install path table.\n"
            "3. `kStateLeaf` — relative mod-internal transaction state folder (`LSS\\.lss-tx`).\n"
            "4. `PayloadIndex` — predicate distinguishing installer payload files from the user INI slot.")
        .epic("Storage, Launcher & Localization")
        .feature("Windows SHA-256 & Portable Atomic File Primitives")
        .story("Compiled install manifest layout and digest pin")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Hash compiled install path table and check boundary pointers", [&]() {
        char pathsHash[lss_package_install::kInstallHashChars] = {};
        const bool hashOk = lss_package_install::HashInstallPaths(&HashAdapter, pathsHash);
        const bool nullFnOk = lss_package_install::HashInstallPaths(nullptr, pathsHash);
        const bool nullOutOk = lss_package_install::HashInstallPaths(&HashAdapter, nullptr);

        std::ostringstream json;
        json << "{\n"
             << "  \"mod_dir_leaf\": \"" << JsonEscape(lss_package_install::kModDirLeaf) << "\",\n"
             << "  \"state_leaf\": \"" << JsonEscape(lss_package_install::kStateLeaf) << "\",\n"
             << "  \"payload_count\": " << lss_package_install::kPayloadCount << ",\n"
             << "  \"path_count\": " << lss_package_install::kPathCount << ",\n"
             << "  \"computed_paths_sha256\": \"" << JsonEscape(pathsHash) << "\",\n"
             << "  \"pinned_paths_sha256\": \"" << JsonEscape(lss_package_install::kPathsSha256) << "\"\n"
             << "}";
        AttachJson("Compiled install manifest layout", json.str());

        allure::step("Verify manifest digest pin and null argument rejection", [&]() {
            CheckTrue("HashInstallPaths succeeds", hashOk);
            CheckEq("Computed install paths hash matches compiled kPathsSha256",
                    std::string(pathsHash), std::string(lss_package_install::kPathsSha256));
            CheckFalse("HashInstallPaths rejects null hash callback", nullFnOk);
            CheckFalse("HashInstallPaths rejects null output buffer", nullOutOk);
        });
    });

    allure::step("Verify index bounds and absence of legacy state paths", [&]() {
        const std::size_t modLen = std::strlen(lss_package_install::kModDirLeaf);
        bool hasLegacyEntry = false;
        for (unsigned i = 0u; i < lss_package_install::kPathCount; ++i) {
            const char* path = lss_package_install::InstallPath(i);
            if (!path || std::strstr(path, "Install-State") || std::strstr(path, "receipt")) {
                hasLegacyEntry = true;
                break;
            }
        }

        CheckTrue("InstallPath(0) is non-null", lss_package_install::InstallPath(0u) != nullptr);
        CheckTrue("InstallPath(kPathCount) returns nullptr",
                  lss_package_install::InstallPath(lss_package_install::kPathCount) == nullptr);
        CheckTrue("Last payload index is accepted by PayloadIndex",
                  lss_package_install::PayloadIndex(lss_package_install::kPayloadCount - 1u));
        CheckFalse("Config index is rejected by PayloadIndex",
                   lss_package_install::PayloadIndex(lss_package_install::kPayloadCount));
        CheckEq("kConfigIndex equals kPayloadCount",
                static_cast<unsigned>(lss_package_install::kConfigIndex),
                static_cast<unsigned>(lss_package_install::kPayloadCount));
        CheckEq("kPathCount equals kPayloadCount + 1",
                static_cast<unsigned>(lss_package_install::kPathCount),
                static_cast<unsigned>(lss_package_install::kPayloadCount + 1u));
        CheckGt("kModDirLeaf is non-empty", modLen, std::size_t{0});
        CheckEq("kStateLeaf starts with kModDirLeaf",
                std::strncmp(lss_package_install::kStateLeaf, lss_package_install::kModDirLeaf, modLen), 0);
        CheckEq("kStateLeaf separates mod directory with backslash",
                lss_package_install::kStateLeaf[modLen], '\\');
        CheckFalse("InstallPath table has no legacy Install-State or receipt paths", hasLegacyEntry);
    });

    allure::step("Verify IsUpperHex validation rules", [&]() {
        CheckTrue("Compiled kPathsSha256 passes IsUpperHex(64)",
                  lss_package_install::IsUpperHex(lss_package_install::kPathsSha256, 64u));
        CheckTrue("Empty string with count 0 passes IsUpperHex",
                  lss_package_install::IsUpperHex("", 0u));
        CheckFalse("String longer than expected count fails IsUpperHex",
                   lss_package_install::IsUpperHex("ABCD", 3u));
        CheckFalse("Non-empty string fails IsUpperHex with count 0",
                   lss_package_install::IsUpperHex("A", 0u));
        CheckFalse("Empty string fails IsUpperHex(64)",
                   lss_package_install::IsUpperHex("", 64u));
        CheckFalse("Short string 'AB' fails IsUpperHex(64)",
                   lss_package_install::IsUpperHex("AB", 64u));
        CheckFalse("Short string 'AB' fails IsUpperHex(3)",
                   lss_package_install::IsUpperHex("AB", 3u));
        CheckFalse("Lowercase hex characters fail IsUpperHex",
                   lss_package_install::IsUpperHex("abc1", 4u));
        CheckFalse("Null pointer fails IsUpperHex",
                   lss_package_install::IsUpperHex(nullptr, 4u));

        SYSTEM_INFO sysInfo = {};
        GetSystemInfo(&sysInfo);
        const DWORD pageSize = sysInfo.dwPageSize ? sysInfo.dwPageSize : 4096u;
        struct GuardPages {
            void* base = nullptr;
            ~GuardPages() {
                if (base) VirtualFree(base, 0u, MEM_RELEASE);
            }
        } guard;
        guard.base = VirtualAlloc(nullptr, static_cast<SIZE_T>(pageSize) * 2u,
                                  MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        ASSERT_TRUE(guard.base != nullptr);
        DWORD oldProtect = 0u;
        char* const pageBase = static_cast<char*>(guard.base);
        ASSERT_TRUE(VirtualProtect(pageBase + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
        char* const shortAtPageEnd = pageBase + pageSize - 3u;
        shortAtPageEnd[0] = 'A';
        shortAtPageEnd[1] = 'B';
        shortAtPageEnd[2] = '\0';
        CheckFalse("Short string immediately before PAGE_NOACCESS guard page does not over-read",
                   lss_package_install::IsUpperHex(shortAtPageEnd, 64u));
    });
}

TEST(InstallPrimitivesTest, WidePathEncodingAndRelativeOffset) {
    allure::test()
        .name("Strict wide/UTF-8/ACP path conversions and V1 relative offset checks enforce bounds")
        .description(
            "Installation journal records convert between UTF-16LE Win32 paths and UTF-8 without silent character substitution, and verify legacy V1 path separator offsets.\n\n"
            "This test verifies that:\n\n"
            "1. `StrictWideToUtf8` and `StrictUtf8ToWide` round-trip non-ASCII Unicode paths without loss;\n"
            "2. malformed UTF-8 byte sequences, undersized buffers, null pointers, zero capacities, and `INT_MAX + 1` capacities are rejected;\n"
            "3. strict ACP compatibility helpers round-trip ASCII and reject null or zero-capacity buffers;\n"
            "4. `V1DirectoryRelativeOffset` computes exact separator offsets and rejects malformed roots, relative paths, or invalid offsets.\n\n"
            "**Technical terms:**\n\n"
            "1. `StrictWideToUtf8` / `StrictUtf8ToWide` — Win32 `WC_ERR_INVALID_CHARS` / `MB_ERR_INVALID_CHARS` wrappers.\n"
            "2. `StrictAcpToWide` / `StrictWideToAcp` — round-trip-verified active codepage wrappers forbidding best-fit substitution.\n"
            "3. `V1DirectoryRelativeOffset` — pure arithmetic helper locating directory separators inside compiled relative install paths.")
        .epic("Storage, Launcher & Localization")
        .feature("Windows SHA-256 & Portable Atomic File Primitives")
        .story("Strict path encoding and V1 directory offset arithmetic")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify wide <-> UTF-8 Unicode roundtrip and error bounds", [&]() {
        const wchar_t* sample = L"D:\\Games\\Dawn of War II\\\x041F\x0440\x0438\x0432\x0435\x0442\\LSS.ini";
        char utf8[256] = {};
        wchar_t roundtrip[256] = {};
        const bool toUtf8Ok = lss_install::StrictWideToUtf8(sample, utf8, sizeof(utf8));
        const bool toWideOk = lss_install::StrictUtf8ToWide(
            utf8, roundtrip, static_cast<unsigned>(sizeof(roundtrip) / sizeof(roundtrip[0])));
        const bool exactMatch = toUtf8Ok && toWideOk && std::wcscmp(sample, roundtrip) == 0;

        const bool badUtf8Rejected = !lss_install::StrictUtf8ToWide("\xFF\xFE", roundtrip, 256u);
        const bool smallBufRejected = !lss_install::StrictWideToUtf8(sample, utf8, 4u);
        const bool nullWideIn = !lss_install::StrictWideToUtf8(nullptr, utf8, sizeof(utf8));
        const bool nullUtf8Out = !lss_install::StrictWideToUtf8(sample, nullptr, sizeof(utf8));
        const bool zeroCapW2U = !lss_install::StrictWideToUtf8(sample, utf8, 0u);
        const bool overIntMaxW2U = !lss_install::StrictWideToUtf8(
            sample, utf8, static_cast<unsigned>(INT_MAX) + 1u);
        const bool nullUtf8In = !lss_install::StrictUtf8ToWide(nullptr, roundtrip, 256u);
        const bool nullWideOut = !lss_install::StrictUtf8ToWide("abc", nullptr, 256u);
        const bool zeroCapU2W = !lss_install::StrictUtf8ToWide("abc", roundtrip, 0u);
        const bool overIntMaxU2W = !lss_install::StrictUtf8ToWide(
            "abc", roundtrip, static_cast<unsigned>(INT_MAX) + 1u);

        std::ostringstream json;
        json << "{\n"
             << "  \"roundtrip_match\": " << (exactMatch ? "true" : "false") << ",\n"
             << "  \"utf8_byte_length\": " << std::strlen(utf8) << ",\n"
             << "  \"bad_utf8_rejected\": " << (badUtf8Rejected ? "true" : "false") << ",\n"
             << "  \"undersized_buffer_rejected\": " << (smallBufRejected ? "true" : "false") << "\n"
             << "}";
        AttachJson("Strict wide/UTF-8 conversion checks", json.str());

        allure::step("Verify Unicode roundtrip and strict rejection boundaries", [&]() {
            CheckTrue("StrictWideToUtf8 succeeds on Unicode path", toUtf8Ok);
            CheckTrue("StrictUtf8ToWide succeeds on converted UTF-8", toWideOk);
            CheckTrue("UTF-16 -> UTF-8 -> UTF-16 roundtrip is exact", exactMatch);
            CheckTrue("StrictUtf8ToWide rejects invalid UTF-8 bytes", badUtf8Rejected);
            CheckTrue("StrictWideToUtf8 rejects undersized 4-byte buffer", smallBufRejected);
            CheckTrue("StrictWideToUtf8 rejects null input", nullWideIn);
            CheckTrue("StrictWideToUtf8 rejects null output", nullUtf8Out);
            CheckTrue("StrictWideToUtf8 rejects zero capacity", zeroCapW2U);
            CheckTrue("StrictWideToUtf8 rejects capacity > INT_MAX", overIntMaxW2U);
            CheckTrue("StrictUtf8ToWide rejects null input", nullUtf8In);
            CheckTrue("StrictUtf8ToWide rejects null output", nullWideOut);
            CheckTrue("StrictUtf8ToWide rejects zero capacity", zeroCapU2W);
            CheckTrue("StrictUtf8ToWide rejects capacity > INT_MAX", overIntMaxU2W);
        });
    });

    allure::step("Verify strict ACP conversion wrappers and null/zero bounds", [&]() {
        char acp[128] = {};
        wchar_t wide[128] = {};
        char utf8[128] = {};
        const bool w2a = lss_install::StrictWideToAcp(L"D:\\Games\\DoW2\\LSS.ini", acp, sizeof(acp));
        const bool a2w = lss_install::StrictAcpToWide(acp, wide, 128u);
        const bool a2u = lss_install::StrictAcpToUtf8("D:\\Games\\DoW2\\LSS.ini", utf8, sizeof(utf8));
        const bool u2a = lss_install::StrictUtf8ToAcp(utf8, acp, sizeof(acp));

        CheckTrue("StrictWideToAcp accepts ASCII path", w2a);
        CheckTrue("StrictAcpToWide round-trips ASCII path", a2w);
        CheckEq("Wide-to-ACP-to-Wide matches input",
                std::wcscmp(wide, L"D:\\Games\\DoW2\\LSS.ini"), 0);
        CheckTrue("StrictAcpToUtf8 accepts ASCII path", a2u);
        CheckTrue("StrictUtf8ToAcp accepts ASCII path", u2a);
        CheckFalse("StrictAcpToWide rejects null input", lss_install::StrictAcpToWide(nullptr, wide, 128u));
        CheckFalse("StrictAcpToWide rejects zero capacity", lss_install::StrictAcpToWide("abc", wide, 0u));
        CheckFalse("StrictWideToAcp rejects null output", lss_install::StrictWideToAcp(L"abc", nullptr, 128u));
        CheckFalse("StrictWideToAcp rejects zero capacity", lss_install::StrictWideToAcp(L"abc", acp, 0u));
    });

    allure::step("Verify V1DirectoryRelativeOffset arithmetic and boundary rejections", [&]() {
        unsigned relOffset = 0u;
        const bool validOffset = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2", "LSS\\Archives\\LSS.sga", 17u, &relOffset);
        const bool trailingSlash = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2\\", "LSS\\Archives\\LSS.sga", 17u, &relOffset);
        const bool nonSeparator = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2", "LSS\\Archives\\LSS.sga", 18u, &relOffset);
        const bool nullRoot = lss_install::V1DirectoryRelativeOffset(
            nullptr, "LSS\\Archives\\LSS.sga", 17u, &relOffset);
        const bool nullRel = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2", nullptr, 17u, &relOffset);
        const bool nullOut = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2", "LSS\\Archives\\LSS.sga", 17u, nullptr);
        const bool emptyRel = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2", "", 17u, &relOffset);
        const bool leadingSlash = lss_install::V1DirectoryRelativeOffset(
            L"D:\\Games\\DoW2", "\\LSS\\LSS.sga", 17u, &relOffset);

        CheckTrue("Valid root and relative path compute separator offset", validOffset);
        CheckEq("Computed relative offset equals 3", relOffset, 3u);
        CheckFalse("Trailing backslash on root is refused", trailingSlash);
        CheckFalse("Non-separator offset is refused", nonSeparator);
        CheckFalse("Null normalized_root is refused", nullRoot);
        CheckFalse("Null relative path is refused", nullRel);
        CheckFalse("Null output pointer is refused", nullOut);
        CheckFalse("Empty relative path is refused", emptyRel);
        CheckFalse("Leading backslash in relative path is refused", leadingSlash);
    });
}

} // namespace
