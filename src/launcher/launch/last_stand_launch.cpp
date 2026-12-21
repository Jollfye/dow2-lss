#include "last_stand_launch.h"

#include "steam_game_discovery.h"

#include <cwchar>
#include <shellapi.h>
#include <tlhelp32.h>

#ifndef TH32CS_SNAPMODULE32
#define TH32CS_SNAPMODULE32 0x00000010
#endif

namespace lss_launcher {
namespace {

std::wstring Directory(const std::wstring& path) {
    const size_t separator = path.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return {};
    return path.substr(0, separator == 2u && path[1] == L':' ? 3u : separator);
}

bool HasName(const std::wstring& path, const wchar_t* expected) {
    const size_t separator = path.find_last_of(L"\\/");
    return separator != std::wstring::npos && !lstrcmpiW(path.c_str() + separator + 1u, expected);
}

} // namespace

std::wstring InstalledGameRoot(const ModLaunchProfile& profile) {
    wchar_t path[520];
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return {};
    const std::wstring executable(path, length);
    const std::wstring directory = Directory(executable);
    if (!HasName(executable, profile.player_executable) || !HasName(directory, profile.module_name)) return {};
    return Directory(directory);
}

std::wstring GameDirectoryInput(std::wstring text) {
    const size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return {};
    text = text.substr(first, text.find_last_not_of(L" \t\r\n") - first + 1u);
    if (text.size() >= 2u && text.front() == L'"' && text.back() == L'"')
        return text.substr(1u, text.size() - 2u);
    return text;
}

namespace {

// Windows argv escaping doubles backslashes before a quote or closing delimiter.
std::wstring QuoteArgument(const std::wstring& value) {
    std::wstring out(1, L'"');
    size_t slashes = 0;
    for (wchar_t character : value) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        out.append(character == L'"' ? slashes * 2u + 1u : slashes, L'\\');
        out += character;
        slashes = 0;
    }
    out.append(slashes * 2u, L'\\');
    out += L'"';
    return out;
}

bool SteamReportsGameRunning() {
    HKEY key = nullptr;
    const std::wstring key_path = std::wstring(L"Software\\Valve\\Steam\\Apps\\") + kRetributionAppId;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key_path.c_str(),
                      0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    DWORD type = 0;
    BYTE value[32] = {};
    DWORD size = sizeof(value);
    const LONG rc = RegQueryValueExW(key, L"Running", nullptr, &type, value, &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    if (type == REG_DWORD && size == sizeof(DWORD)) {
        DWORD flag = 0;
        CopyMemory(&flag, value, sizeof(flag));
        return flag != 0;
    }
    if ((type == REG_SZ || type == REG_EXPAND_SZ) && size == 2u * sizeof(wchar_t)) {
        wchar_t flag[2] = {};
        CopyMemory(flag, value, sizeof(flag));
        return flag[0] == L'1' && flag[1] == L'\0';
    }
    return false;
}

bool ParseDisplayNumber(const wchar_t* text, unsigned* out) {
    if (!text || !*text || !out) return false;
    if (text[0] == L'0') return false;
    unsigned value = 0u;
    for (const wchar_t* p = text; *p; ++p) {
        if (*p < L'0' || *p > L'9') return false;
        value = value * 10u + static_cast<unsigned>(*p - L'0');
        if (value > 16u) return false;
    }
    if (value < 1u || value > 16u) return false;
    *out = value;
    return true;
}

bool ValidJoinUriOptionText(const wchar_t* text) {
    if (!text || !*text) return false;
    size_t len = 0u;
    for (const wchar_t* p = text; *p; ++p) {
        if (*p < 32 || ++len > 128u) return false;
    }
    return len > 0u;
}

struct ForegroundWindowSearch {
    DWORD pid;
    HWND hwnd;
};

BOOL CALLBACK FindGameWindowForForeground(HWND hwnd, LPARAM lparam) {
    auto* search = reinterpret_cast<ForegroundWindowSearch*>(lparam);
    DWORD owner_pid = 0u;
    if (!GetWindowThreadProcessId(hwnd, &owner_pid) || owner_pid != search->pid) return TRUE;
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    search->hwnd = hwnd;
    return FALSE;
}

} // namespace

bool ParseLaunchMediaOptions(const wchar_t* command_line, LaunchMediaOptions* options) {
    if (!command_line || !options) return false;
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(command_line, &count);
    if (!arguments) return false;
    LaunchMediaOptions media;
    bool valid = true;
    for (int i = 1; i < count; ++i) {
        if (!lstrcmpW(arguments[i], L"--no-movies") || !lstrcmpW(arguments[i], L"--silent-qa")) {
            media.skip_movies = true;
        } else if (!lstrcmpW(arguments[i], L"--no-sound")) {
            media.disable_sound = true;
        } else if (!lstrcmpW(arguments[i], L"--window")) {
            media.windowed = true;
        } else if (!lstrcmpW(arguments[i], L"--background")) {
            media.background = true;
        } else if (!lstrcmpW(arguments[i], L"--display")) {
            if (i + 1 >= count || !ParseDisplayNumber(arguments[i + 1], &media.target_display)) {
                valid = false;
                break;
            }
            ++i;
        } else if (std::wcsncmp(arguments[i], L"--display=", 10) == 0) {
            if (!ParseDisplayNumber(arguments[i] + 10, &media.target_display)) {
                valid = false;
                break;
            }
        } else if (!lstrcmpW(arguments[i], L"--join-uri")) {
            if (i + 1 >= count || !media.join_uri.empty() || !ValidJoinUriOptionText(arguments[i + 1])) {
                valid = false;
                break;
            }
            media.join_uri = arguments[++i];
        } else if (std::wcsncmp(arguments[i], L"--join-uri=", 11) == 0) {
            if (!media.join_uri.empty() || !ValidJoinUriOptionText(arguments[i] + 11)) {
                valid = false;
                break;
            }
            media.join_uri = arguments[i] + 11;
        } else {
            valid = false;
            break;
        }
    }
    LocalFree(arguments);
    if (valid) *options = std::move(media);
    return valid;
}

SteamGameState CheckSteamGameIdle(DWORD* error) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (error) *error = GetLastError();
        return SteamGameState::Unavailable;
    }
    PROCESSENTRY32W item = {};
    item.dwSize = sizeof(item);
    BOOL found = Process32FirstW(snapshot, &item);
    if (!found) {
        if (error) *error = GetLastError();
        CloseHandle(snapshot);
        return SteamGameState::Unavailable;
    }
    while (found && lstrcmpiW(item.szExeFile, L"DOW2.exe")) found = Process32NextW(snapshot, &item);
    const DWORD last = found ? ERROR_SUCCESS : GetLastError();
    CloseHandle(snapshot);
    if (found) return SteamGameState::GameRunning;
    if (last != ERROR_NO_MORE_FILES) {
        if (error) *error = last;
        return SteamGameState::Unavailable;
    }
    return SteamReportsGameRunning() ? SteamGameState::SteamBusy : SteamGameState::Idle;
}

std::vector<DWORD> FindRunningGameProcessIds(DWORD* error) {
    std::vector<DWORD> pids;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (error) *error = GetLastError();
        return pids;
    }
    PROCESSENTRY32W item = {};
    item.dwSize = sizeof(item);
    BOOL ok = Process32FirstW(snapshot, &item);
    while (ok) {
        if (!lstrcmpiW(item.szExeFile, L"DOW2.exe")) {
            pids.push_back(item.th32ProcessID);
        }
        ok = Process32NextW(snapshot, &item);
    }
    const DWORD last = GetLastError();
    CloseHandle(snapshot);
    if (error && last != ERROR_NO_MORE_FILES) *error = last;
    return pids;
}

bool ProcessHasLoadedModuleName(DWORD pid, const wchar_t* module_file_name) {
    if (!pid || !module_file_name || !*module_file_name) return false;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    bool matched = false;
    for (BOOL ok = Module32FirstW(snapshot, &entry); ok; ok = Module32NextW(snapshot, &entry)) {
        if (!lstrcmpiW(entry.szModule, module_file_name)) {
            matched = true;
            break;
        }
    }
    CloseHandle(snapshot);
    return matched;
}

bool IsProcessAlive(DWORD pid) {
    if (!pid) return false;
    const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!handle) return false;
    const DWORD wait = WaitForSingleObject(handle, 0u);
    CloseHandle(handle);
    return wait == WAIT_TIMEOUT;
}

bool BringGameWindowToForeground(DWORD pid) {
    if (!pid) return false;
    ForegroundWindowSearch search{pid, nullptr};
    EnumWindows(&FindGameWindowForForeground, reinterpret_cast<LPARAM>(&search));
    if (!search.hwnd) return false;
    AllowSetForegroundWindow(pid);
    if (IsIconic(search.hwnd)) ShowWindow(search.hwnd, SW_RESTORE);
    return SetForegroundWindow(search.hwnd) != FALSE;
}

std::wstring SteamGameCommand(const std::wstring& steam, const ModLaunchProfile& profile,
                              const LaunchMediaOptions& media) {
    std::wstring command = QuoteArgument(steam) + L" -applaunch " + kRetributionAppId;
    if (media.skip_movies) command += L" -nomovies";
    if (media.disable_sound) command += L" -nosound";
    if (media.windowed) command += L" -window";
    if (media.background) command += L" -forceactive -lss-background";
    if (profile.developer_mode) command += L" -dev";
    command += L" -modname ";
    command += profile.module_name;
    if (media.connect_lobby_id != 0u) {
        // Strictly unsigned 32-bit decimal digits (validated uint32_t platformLobbyID).
        command += L" +connect_lobby ";
        command += std::to_wstring(media.connect_lobby_id);
    }
    return command;
}

bool StartSteamGame(const std::wstring& steam, const ModLaunchProfile& profile,
                    const LaunchMediaOptions& media, DWORD* error) {
    std::wstring command = SteamGameCommand(steam, profile, media);
    const std::wstring directory = Directory(steam);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    if (media.background) {
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_SHOWNOACTIVATE;
    }
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(steam.c_str(), &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, directory.empty() ? nullptr : directory.c_str(), &startup, &process)) {
        if (error) *error = GetLastError();
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

} // namespace lss_launcher
