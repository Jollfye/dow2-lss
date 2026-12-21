#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/controls/native_fscommand_replay.h"

#include <windows.h>

#include <cstring>
#include <ostream>
#include <sstream>
#include <string>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::ui::BuildNativeFsCommandReplay;
using lss::ui::kNativeFsCommandEntry;
using lss::ui::kNativeFsCommandEntryBytes;
using lss::ui::kNativeFsCommandReplayBytes;

unsigned g_observed[5] = {};

void WriteU32(unsigned char* out, unsigned value) {
    for (unsigned i = 0u; i < 4u; ++i) {
        out[i] = static_cast<unsigned char>((value >> (8u * i)) & 0xFFu);
    }
}

void StoreRegister(unsigned char* code, unsigned& n, unsigned char modrm, unsigned* dest) {
    code[n++] = 0x89u;
    code[n++] = modrm;
    WriteU32(code + n, static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(dest)));
    n += 4u;
}

void StoreStackArgument(unsigned char* code, unsigned& n, unsigned char offset, unsigned* dest) {
    code[n++] = 0x8Bu;
    code[n++] = 0x44u;
    code[n++] = 0x24u;
    code[n++] = offset;
    code[n++] = 0xA3u;
    WriteU32(code + n, static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(dest)));
    n += 4u;
}

std::string HexBytes(const unsigned char* data, unsigned len) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned i = 0u; i < len; ++i) {
        if (i > 0u) out.push_back(' ');
        out.push_back(kHex[(data[i] >> 4u) & 0x0Fu]);
        out.push_back(kHex[data[i] & 0x0Fu]);
    }
    return out;
}

struct ReplayRejectCase {
    const char* caseId;
    bool useNullBuffer;
    unsigned capacity;
    unsigned stubVa;
    unsigned resumeVa;
};

inline void PrintTo(const ReplayRejectCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct ReplayRejectParamName {
    std::string operator()(const ::testing::TestParamInfo<ReplayRejectCase>& info) const {
        return info.param.caseId;
    }
};

class HostFsCommandReplayBoundarySuite : public ::testing::TestWithParam<ReplayRejectCase> {};

TEST_P(HostFsCommandReplayBoundarySuite, RejectsInvalidReplayArgumentsWithoutCorruptingSentinel) {
    const ReplayRejectCase& tc = GetParam();
    const std::string title = std::string("Reject invalid FSCommand replay build: ") + tc.caseId;

    allure::test()
        .name(title)
        .description(
            "Before patching the host FSCommand hook site, the x86 replay emitter must refuse "
            "null buffers, undersized capacities, zero addresses, and 32-bit address overflows "
            "without writing partial machine code.\n\n"
            "**Technical terms:**\n\n"
            "1. `BuildNativeFsCommandReplay` — emits the 7-byte entry prologue plus 5-byte `jmp rel32`.\n"
            "2. `kNativeFsCommandReplayBytes` — required 12-byte replay buffer capacity.")
        .epic("Multiplayer & Native Runtime")
        .feature("Host FSCommand Dispatch Replay")
        .story("Replay encoder input validation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp")
        .parameter("scenario", tc.caseId)
        .parameter("capacity", std::to_string(tc.capacity))
        .hiddenParameter("value", tc.caseId);

    unsigned char bytes[kNativeFsCommandReplayBytes] = {};
    std::memset(bytes, 0xA5, sizeof(bytes));
    bool built = true;

    allure::step("Invoke BuildNativeFsCommandReplay with invalid arguments", [&]() {
        built = BuildNativeFsCommandReplay(
            tc.useNullBuffer ? nullptr : bytes, tc.capacity, tc.stubVa, tc.resumeVa);
        std::ostringstream oss;
        oss << "{\n"
            << "  \"case_id\": \"" << tc.caseId << "\",\n"
            << "  \"null_buffer\": " << (tc.useNullBuffer ? "true" : "false") << ",\n"
            << "  \"capacity\": " << tc.capacity << ",\n"
            << "  \"stub_va\": " << tc.stubVa << ",\n"
            << "  \"resume_va\": " << tc.resumeVa << ",\n"
            << "  \"built\": " << (built ? "true" : "false") << ",\n"
            << "  \"sentinel_byte_0\": " << static_cast<unsigned>(bytes[0]) << "\n"
            << "}";
        AttachJson("Rejected replay build result", oss.str());
    });

    allure::step("Verify builder returns false and sentinel bytes remain untouched", [&]() {
        CheckFalse("BuildNativeFsCommandReplay returns false", built);
        CheckEq("Buffer sentinel byte[0] remains 0xA5", bytes[0], static_cast<unsigned char>(0xA5u));
    });
}

INSTANTIATE_TEST_SUITE_P(
    InvalidArguments,
    HostFsCommandReplayBoundarySuite,
    ::testing::Values(
        ReplayRejectCase{"ShortBuffer", false, kNativeFsCommandReplayBytes - 1u, 0x1000u, 0x2000u},
        ReplayRejectCase{"StubAddressOverflow", false, kNativeFsCommandReplayBytes, 0xFFFFFFF8u, 0x2000u},
        ReplayRejectCase{"NullBuffer", true, kNativeFsCommandReplayBytes, 0x1000u, 0x2000u},
        ReplayRejectCase{"ZeroStubVa", false, kNativeFsCommandReplayBytes, 0u, 0x2000u},
        ReplayRejectCase{"ZeroResumeVa", false, kNativeFsCommandReplayBytes, 0x1000u, 0u}
    ),
    ReplayRejectParamName());

TEST(HostFsCommandReplaySuite, EncodesEntryBytesAndExecutesThiscallTrampolineWithExactStackCleanup) {
    allure::test()
        .name("Emits 12-byte FSCommand replay and executes __thiscall trampoline cleanly")
        .description(
            "When the host lobby intercepts Scaleform `FSCommand` events, the native replay stub "
            "must preserve `ECX`/`ESI`/`EDI` and the `name` pointer on the stack, jump cleanly to the "
            "engine continuation, and return with `ret 0x0C` stack balance.\n\n"
            "This test verifies that:\n\n"
            "1. the pinned binary is 32-bit x86 (`sizeof(void*) == 4`);\n"
            "2. `BuildNativeFsCommandReplay` emits the exact 7 stolen entry bytes followed by `E9 04 00 00 00`;\n"
            "3. executing the emitted trampoline on an executable `VirtualAlloc` page forwards `receiver`, "
            "`movie`, `name`, and `data` to the continuation tail with zero `ESP` drift.\n\n"
            "**Technical terms:**\n\n"
            "1. `kNativeFsCommandEntry` — 7-byte prologue (`push ecx; push esi; push edi; mov edi,[esp+0x14]`).\n"
            "2. `__thiscall` (`ret 0x0C`) — MSVC member call passing `this` in `ECX` and popping 3 stack args.\n"
            "3. `rel32` — signed 32-bit `jmp` displacement relative to `stubVa + 12`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Host FSCommand Dispatch Replay")
        .story("x86 FSCommand replay emission and live __thiscall execution")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    unsigned char bytes[kNativeFsCommandReplayBytes] = {};
    bool staticBuilt = false;

    allure::step("Verify x86 ABI pointer size and static replay encoding", [&]() {
        CheckEq("Pointer size matches pinned 32-bit x86 ABI", sizeof(void*), static_cast<size_t>(4u));
        std::memset(bytes, 0xA5, sizeof(bytes));
        staticBuilt = BuildNativeFsCommandReplay(bytes, sizeof(bytes), 0x1000u, 0x1010u);
        std::ostringstream oss;
        oss << "{\n"
            << "  \"built\": " << (staticBuilt ? "true" : "false") << ",\n"
            << "  \"bytes_hex\": \"" << HexBytes(bytes, kNativeFsCommandReplayBytes) << "\"\n"
            << "}";
        AttachJson("Static FSCommand replay bytes", oss.str());

        CheckTrue("Static replay build succeeds", staticBuilt);
        CheckEq("Prologue matches kNativeFsCommandEntry",
                std::memcmp(bytes, kNativeFsCommandEntry, kNativeFsCommandEntryBytes), 0);
        CheckEq("Jump opcode at offset 7 is 0xE9", bytes[7], static_cast<unsigned char>(0xE9u));
        CheckEq("rel32 byte 0 is 0x04", bytes[8], static_cast<unsigned char>(0x04u));
        CheckEq("rel32 byte 1 is 0x00", bytes[9], static_cast<unsigned char>(0x00u));
        CheckEq("rel32 byte 2 is 0x00", bytes[10], static_cast<unsigned char>(0x00u));
        CheckEq("rel32 byte 3 is 0x00", bytes[11], static_cast<unsigned char>(0x00u));
    });

    if (sizeof(void*) != 4u) {
        return;
    }

    const char name[] = "OnClickAccept";
    const char data[] = "payload";
    const unsigned receiver = 0x13572468u;
    const unsigned movie = 0x24681357u;
    bool pageAllocated = false;
    bool liveBuilt = false;
    unsigned stackBefore = 0u;
    unsigned stackAfter = 0u;
    std::memset(g_observed, 0, sizeof(g_observed));

    unsigned char* page = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    pageAllocated = (page != nullptr);

    if (pageAllocated) {
        unsigned char* tail = page + 64u;
        unsigned n = 0u;
        // Entry replay has pushed ECX/ESI/EDI. EDI holds the original name argument.
        StoreRegister(tail, n, 0x0Du, &g_observed[0]);      // receiver from ECX
        StoreRegister(tail, n, 0x3Du, &g_observed[1]);      // name loaded into EDI
        StoreStackArgument(tail, n, 0x10u, &g_observed[2]); // movie
        StoreStackArgument(tail, n, 0x14u, &g_observed[3]); // name
        StoreStackArgument(tail, n, 0x18u, &g_observed[4]); // data
        tail[n++] = 0x5Fu;
        tail[n++] = 0x5Eu;
        tail[n++] = 0x59u;
        tail[n++] = 0xC2u;
        tail[n++] = 0x0Cu;
        tail[n++] = 0x00u;

        const unsigned pageVa = static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(page));
        const unsigned tailVa = static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(tail));
        liveBuilt = BuildNativeFsCommandReplay(page, kNativeFsCommandReplayBytes, pageVa, tailVa);
        if (liveBuilt) {
            FlushInstructionCache(GetCurrentProcess(), page, 4096u);
            using FsCommandFn = void (__thiscall*)(void*, void*, const char*, const char*);
            __asm__ __volatile__("movl %%esp,%0" : "=r"(stackBefore));
            reinterpret_cast<FsCommandFn>(reinterpret_cast<ULONG_PTR>(page))(
                reinterpret_cast<void*>(static_cast<ULONG_PTR>(receiver)),
                reinterpret_cast<void*>(static_cast<ULONG_PTR>(movie)),
                name,
                data);
            __asm__ __volatile__("movl %%esp,%0" : "=r"(stackAfter));
        }
        VirtualFree(page, 0u, MEM_RELEASE);
    }

    allure::step("Verify live __thiscall trampoline execution and stack cleanup", [&]() {
        const unsigned expectedNamePtr = static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(name));
        const unsigned expectedDataPtr = static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(data));
        std::ostringstream oss;
        oss << "{\n"
            << "  \"page_allocated\": " << (pageAllocated ? "true" : "false") << ",\n"
            << "  \"live_built\": " << (liveBuilt ? "true" : "false") << ",\n"
            << "  \"observed_receiver\": " << g_observed[0] << ",\n"
            << "  \"observed_edi_name_ptr\": " << g_observed[1] << ",\n"
            << "  \"observed_movie\": " << g_observed[2] << ",\n"
            << "  \"observed_stack_name_ptr\": " << g_observed[3] << ",\n"
            << "  \"observed_stack_data_ptr\": " << g_observed[4] << ",\n"
            << "  \"stack_before\": " << stackBefore << ",\n"
            << "  \"stack_after\": " << stackAfter << "\n"
            << "}";
        AttachJson("Executed FSCommand trampoline state", oss.str());

        CheckTrue("Executable fixture page allocated", pageAllocated);
        CheckTrue("Executable replay emitted onto page", liveBuilt);
        CheckEq("Observed ECX receiver matches caller receiver", g_observed[0], receiver);
        CheckEq("Observed EDI holds original name pointer", g_observed[1], expectedNamePtr);
        CheckEq("Observed stack argument 1 holds movie pointer", g_observed[2], movie);
        CheckEq("Observed stack argument 2 holds name pointer", g_observed[3], expectedNamePtr);
        CheckEq("Observed stack argument 3 holds data pointer", g_observed[4], expectedDataPtr);
        CheckEq("Stack pointer ESP restored by ret 0x0C", stackAfter, stackBefore);
    });
}

} // namespace
