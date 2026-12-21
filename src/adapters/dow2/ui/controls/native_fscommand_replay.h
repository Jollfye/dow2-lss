#ifndef LSS_NATIVE_FSCOMMAND_REPLAY_H
#define LSS_NATIVE_FSCOMMAND_REPLAY_H

#include <string.h>

namespace lss::ui {

// Exact entry bytes at 00681AB0 for the pinned x86 game image. The original
// receiver and three arguments are supplied by a normal thiscall invocation;
// the continuation returns void with ret 0x0C. Runtime callers must separately
// verify image, instruction window, owned stub page, movie and thread.
enum { kNativeFsCommandEntryBytes = 7u, kNativeFsCommandReplayBytes = 12u };
static const unsigned char kNativeFsCommandEntry[kNativeFsCommandEntryBytes] = {
    0x51u, 0x56u, 0x57u, 0x8Bu, 0x7Cu, 0x24u, 0x14u
};
inline bool BuildNativeFsCommandReplay(unsigned char* out, unsigned capacity,
                                       unsigned stubVa, unsigned resumeVa) {
    if (!out || capacity < kNativeFsCommandReplayBytes || !stubVa || !resumeVa ||
        stubVa > 0xFFFFFFFFu - kNativeFsCommandReplayBytes) return false;
    const long long displacement = (long long)resumeVa -
        ((long long)stubVa + kNativeFsCommandReplayBytes);
    if (displacement < -2147483648LL || displacement > 2147483647LL) return false;
    unsigned char code[kNativeFsCommandReplayBytes] = {};
    memcpy(code, kNativeFsCommandEntry, sizeof(kNativeFsCommandEntry));
    code[kNativeFsCommandEntryBytes] = 0xE9u;
    const unsigned relative = (unsigned)(int)displacement;
    for (unsigned i = 0u; i < 4u; ++i)
        code[8u + i] = (unsigned char)((relative >> (8u * i)) & 0xFFu);
    memcpy(out, code, sizeof(code));
    return true;
}

}  // namespace lss::ui
#endif
