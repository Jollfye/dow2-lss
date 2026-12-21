#ifndef LSS_STEAM_GAME_DISCOVERY_H
#define LSS_STEAM_GAME_DISCOVERY_H

#include <windows.h>
#include <stddef.h>
#include <string>
#include <vector>

namespace lss_launcher {

constexpr wchar_t kRetributionAppId[] = L"56400";

struct GameInstallation {
    std::wstring root;
    DWORD volume_serial;
    DWORD file_index_high;
    DWORD file_index_low;
};

enum class DiscoveryState {
    Complete,
    Incomplete,       // at least one Steam data file was unreadable or invalid
    SteamNotFound
};

struct SteamDiscoveryResult {
    DiscoveryState state;
    std::wstring steam_exe;
    std::vector<GameInstallation> games;
};

// The manual selections use the same validation as automatic discovery.
bool ValidateSteamExecutable(const wchar_t* path, std::wstring* normalized);
bool ValidateGameFolder(const wchar_t* root, GameInstallation* game);
bool SameGame(const GameInstallation& a, const GameInstallation& b);
SteamDiscoveryResult DiscoverSteamGames();
SteamDiscoveryResult DiscoverSteamGamesFromExe(const wchar_t* steam_exe);

namespace steam_data {

// Steam's KeyValues files are UTF-8, while all paths returned here are UTF-16.
// Parsing is bounded in bytes, token length, node count, and nesting depth.
enum class ParseResult { Ok, Invalid, TooLarge };
ParseResult ParseLibraryFolders(const unsigned char* bytes, size_t size,
                                std::vector<std::wstring>* paths);
ParseResult ParseGameManifest(const unsigned char* bytes, size_t size,
                              std::wstring* install_leaf);

} // namespace steam_data
} // namespace lss_launcher
#endif
