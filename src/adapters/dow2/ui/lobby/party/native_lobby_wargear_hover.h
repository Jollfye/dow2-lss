#ifndef LSS_DOW2_NATIVE_LOBBY_WARGEAR_HOVER_H
#define LSS_DOW2_NATIVE_LOBBY_WARGEAR_HOVER_H

namespace lss::dow2 {

inline constexpr unsigned kNativeLobbyWargearHoverStubLength = 65u;

using NativeLobbyWargearHoverResolver = unsigned (*)(unsigned imageBase, unsigned panel,
                                                     unsigned row, unsigned cell,
                                                     unsigned originalItem);

unsigned BuildNativeLobbyWargearHoverStub(unsigned char* out, unsigned stubVa,
                                          unsigned helperVa, unsigned resumeVa);

bool InstallNativeLobbyWargearHoverHook(unsigned imageBase, NativeLobbyWargearHoverResolver resolver);
bool RestoreNativeLobbyWargearHoverHook();

} // namespace lss::dow2

#endif
