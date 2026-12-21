#include "final_stand_texture_mip_guard.h"

#include "final_stand_host.h"
#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../bootstrap/verification/supported_game.h"
#include "../../../utils/windows_sha256.h"

#include <windows.h>
#include <climits>
#include <cstring>

namespace lss::final_stand {
namespace {

constexpr wchar_t kSpoogeDll[] = L"Spooge.dll";
constexpr char kSpoogeSha[] = LSS_SUPPORTED_SPOOGE_SHA256;
constexpr unsigned kSpoogeCallBeforeRva = 0x00015E87u;
constexpr unsigned kSpoogePatchRva = 0x00015E8Cu;
constexpr unsigned kSpoogeResumeRva = 0x00015E92u;
constexpr unsigned char kSpoogeCallBefore[5] = {0xE8u, 0x14u, 0x57u, 0x01u, 0x00u};
constexpr unsigned char kSpoogePatchBytes[8] = {0x8Bu, 0x75u, 0x10u, 0x83u, 0xFEu, 0x03u, 0x88u, 0x44u};
constexpr unsigned char kSpoogeResumeBytes[6] = {0x88u, 0x44u, 0x24u, 0x17u, 0x74u, 0x5Cu};

constexpr unsigned char kMipClampStub[] = {
    0x84u, 0xC0u,                         // test al, al
    0x74u, 0x13u,                         // jz +19 (-> offset 23)
    0x51u,                                // push ecx
    0x8Bu, 0x4Cu, 0x24u, 0x2Cu,           // mov ecx, [esp+0x2C] (layout.numMips)
    0x85u, 0xC9u,                         // test ecx, ecx
    0x74u, 0x01u,                         // jz +1 (-> offset 14)
    0x49u,                                // dec ecx (numMips - 1)
    0x39u, 0x4Du, 0x0Cu,                  // cmp [ebp+0x0C], ecx
    0x76u, 0x03u,                         // jbe +3 (-> offset 22)
    0x89u, 0x4Du, 0x0Cu,                  // mov [ebp+0x0C], ecx (clamp mipDrop)
    0x59u,                                // pop ecx
    0x8Bu, 0x75u, 0x10u,                  // mov esi, [ebp+0x10]
    0x83u, 0xFEu, 0x03u,                  // cmp esi, 3
    0xE9u, 0x00u, 0x00u, 0x00u, 0x00u,    // jmp SpoogeBase + 0x15E92
};
static_assert(sizeof(kMipClampStub) == 34u);
static_assert(kMipClampStub[23] == 0x8Bu && kMipClampStub[26] == 0x83u && kMipClampStub[29] == 0xE9u);

SRWLOCK g_guardLock = SRWLOCK_INIT;
volatile LONG g_guardInstalled = 0L;

template <size_t N>
bool SpoogeBytesMatch(unsigned spoogeBase, unsigned rva, const unsigned char (&expected)[N]) {
    const unsigned va = spoogeBase + rva;
    return dow2::native_memory::PageExecutableInImage(va, spoogeBase) &&
        dow2::native_memory::PageCovers(va, static_cast<unsigned>(N)) &&
        std::memcmp(reinterpret_cast<const void*>(va), expected, N) == 0;
}

bool VerifySpoogeImage(unsigned* outBase) {
    if (!outBase) return false;
    *outBase = 0u;

    HMODULE spooge = GetModuleHandleW(kSpoogeDll);
    if (!spooge) return false;

    wchar_t game[MAX_PATH] = {};
    const DWORD gameLength = GetModuleFileNameW(nullptr, game, ARRAYSIZE(game));
    if (gameLength == 0u || gameLength >= ARRAYSIZE(game)) return false;

    wchar_t path[MAX_PATH] = {};
    const DWORD pathLength = GetModuleFileNameW(spooge, path, ARRAYSIZE(path));
    if (pathLength == 0u || pathLength >= ARRAYSIZE(path)) return false;

    if (!IsInGameDirectory(game, path, kSpoogeDll)) return false;

    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    char sha[65] = {};
    const bool hashOk = lss::ui::Sha256HexOfFile(file, sha) && std::strcmp(sha, kSpoogeSha) == 0;
    CloseHandle(file);
    if (!hashOk) return false;

    const unsigned spoogeBase = reinterpret_cast<unsigned>(spooge);
    if (!spoogeBase ||
        spoogeBase > UINT_MAX - (kSpoogeResumeRva + static_cast<unsigned>(sizeof(kSpoogeResumeBytes)))) {
        return false;
    }

    if (!SpoogeBytesMatch(spoogeBase, kSpoogeCallBeforeRva, kSpoogeCallBefore) ||
        !SpoogeBytesMatch(spoogeBase, kSpoogePatchRva, kSpoogePatchBytes) ||
        !SpoogeBytesMatch(spoogeBase, kSpoogeResumeRva, kSpoogeResumeBytes)) {
        return false;
    }

    *outBase = spoogeBase;
    return true;
}

} // namespace

bool InstallFinalStandTextureMipGuard() {
    if (InterlockedCompareExchange(&g_guardInstalled, 0L, 0L) != 0L) return true;

    AcquireSRWLockExclusive(&g_guardLock);
    if (InterlockedCompareExchange(&g_guardInstalled, 0L, 0L) != 0L) {
        ReleaseSRWLockExclusive(&g_guardLock);
        return true;
    }

    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&InstallFinalStandTextureMipGuard), &self)) {
        ReleaseSRWLockExclusive(&g_guardLock);
        return false;
    }

    unsigned spoogeBase = 0u;
    if (!VerifySpoogeImage(&spoogeBase)) {
        ReleaseSRWLockExclusive(&g_guardLock);
        return false;
    }

    unsigned char* stub = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, sizeof(kMipClampStub), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!stub) {
        ReleaseSRWLockExclusive(&g_guardLock);
        return false;
    }

    std::memcpy(stub, kMipClampStub, sizeof(kMipClampStub));
    const unsigned stubAddress = reinterpret_cast<unsigned>(stub);
    const unsigned stubRel32 = (spoogeBase + kSpoogeResumeRva) -
        (stubAddress + static_cast<unsigned>(sizeof(kMipClampStub)));
    std::memcpy(stub + 30u, &stubRel32, sizeof(stubRel32));

    DWORD oldStubProtect = 0u;
    if (!VirtualProtect(stub, sizeof(kMipClampStub), PAGE_EXECUTE_READ, &oldStubProtect) ||
        !FlushInstructionCache(GetCurrentProcess(), stub, sizeof(kMipClampStub))) {
        VirtualFree(stub, 0u, MEM_RELEASE);
        ReleaseSRWLockExclusive(&g_guardLock);
        return false;
    }

    const unsigned patchAddress = spoogeBase + kSpoogePatchRva;
    const unsigned patchRel32 = stubAddress - (patchAddress + 5u);
    unsigned char replacement[8] = {0xE9u, 0x00u, 0x00u, 0x00u, 0x00u, 0x90u, 0x88u, 0x44u};
    std::memcpy(replacement + 1u, &patchRel32, sizeof(patchRel32));

    LONGLONG expectedCode = 0;
    LONGLONG newCode = 0;
    std::memcpy(&expectedCode, kSpoogePatchBytes, sizeof(expectedCode));
    std::memcpy(&newCode, replacement, sizeof(newCode));

    void* const patchTarget = reinterpret_cast<void*>(patchAddress);
    DWORD oldCodeProtect = 0u;
    if (!VirtualProtect(patchTarget, sizeof(kSpoogePatchBytes), PAGE_EXECUTE_READWRITE, &oldCodeProtect)) {
        VirtualFree(stub, 0u, MEM_RELEASE);
        ReleaseSRWLockExclusive(&g_guardLock);
        return false;
    }

    const LONGLONG previous = InterlockedCompareExchange64(
        reinterpret_cast<volatile LONGLONG*>(patchAddress), newCode, expectedCode);
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), patchTarget, sizeof(kSpoogePatchBytes));
    DWORD ignoredProtect = 0u;
    (void)VirtualProtect(patchTarget, sizeof(kSpoogePatchBytes), oldCodeProtect, &ignoredProtect);

    if (previous != expectedCode) {
        VirtualFree(stub, 0u, MEM_RELEASE);
        ReleaseSRWLockExclusive(&g_guardLock);
        return false;
    }

    InterlockedExchange(&g_guardInstalled, 1L);
    ReleaseSRWLockExclusive(&g_guardLock);
    return flushed != FALSE;
}

} // namespace lss::final_stand
