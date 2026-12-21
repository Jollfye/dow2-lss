#ifndef LSS_URI_PROTOCOL_REGISTRATION_H
#define LSS_URI_PROTOCOL_REGISTRATION_H

#include "../../core/network/lobby_invite_link.h"

#include <string>

namespace lss_launcher {

constexpr wchar_t kDefaultUriClassesSubkey[] = L"Software\\Classes";

const wchar_t* UriProtocolScheme(lss_network::InviteModTarget mod);
const wchar_t* UriProtocolDescription(lss_network::InviteModTarget mod);

bool NormalizeUriRegistrationExePath(const std::wstring& exe_path, std::wstring* normalized_out);
std::wstring FormatUriProtocolIcon(const std::wstring& normalized_exe_path);
std::wstring FormatUriProtocolCommand(const std::wstring& normalized_exe_path);
bool ExtractUriProtocolCommandExePath(const std::wstring& command_line, std::wstring* normalized_exe_out);

// Registers or self-heals per-user HKCU\<classes_subkey>\<dow2lss|dow2lssfs> pointing to exe_path.
// Never requires elevation (HKCU only).
bool EnsureUriProtocolRegistered(lss_network::InviteModTarget mod,
                                 const std::wstring& exe_path,
                                 const std::wstring& classes_subkey = kDefaultUriClassesSubkey);

// Deletes HKCU\<classes_subkey>\<dow2lss|dow2lssfs> ONLY when its registered shell\open\command
// executable matches exe_path (case-insensitive normalized path comparison).
// Returns true iff ownership matched and the key tree was deleted; returns false if absent,
// owned by another path, or invalid.
bool UnregisterUriProtocolIfOwned(lss_network::InviteModTarget mod,
                                  const std::wstring& exe_path,
                                  const std::wstring& classes_subkey = kDefaultUriClassesSubkey);

// Test cleanup helper: deletes HKCU\<classes_subkey> ONLY when it starts with
// "Software\\LssUriTest_". Never touches real Software\Classes keys.
bool DeleteUriProtocolTestRoot(const std::wstring& classes_subkey);

} // namespace lss_launcher

#endif
