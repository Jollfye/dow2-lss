# Launcher Packages

Each release ships one self-contained executable inside its ZIP (`LssLauncher.exe` for **LSS**, `LssFsLauncher.exe` for **LSSFS**) bundling the runtime DLL, UI archive, locale catalogs, and installation transaction logic. Players can run the same executable either from the extracted ZIP folder or from the installed `LSS/` / `LSSFS/` folder inside the game directory.

```mermaid
flowchart LR
    Runtime["Built Runtime DLL + runtime_build_identity.h"] --> Prepare["launcher_resources.py prepare"]
    Archive["Verified UI Archive (LSS.sga or LSSFS.sga)"] --> Prepare
    Prepare --> CMake["CMake Build (LssLauncher or LssFsLauncher)"]
    CMake --> ArchiveZip["launcher_resources.py archive"]
    ArchiveZip --> Output["LSS.zip or LSSFS.zip"]
```

Before running these commands from the repository root, finish building the matching [native runtime](BUILD.md) and [UI archive](../../packaging/docs/UI_ARCHIVE.md). In Pass 2 below, `cmake -S . -B $Build` reuses the cached preset variables (`LSS_GAME_PROFILE_DIR`, `LSS_LOADOUT_HEADER_DIR`, `LSS_ROSTER_DIR`, `LSS_COMPANION_ART_TABLE`, `LSS_COMPANION_CELL_TABLE` for LSS; `LSS_GAME_PROFILE_DIR`, `LSS_FINAL_STAND_ROSTER_DIR` for LSSFS) configured during [Native Build](BUILD.md). Use fresh resource/ZIP output paths. Existing user settings (`LSS.ini` / `LSSFS.ini`) survive all installs, updates, and repairs intact, and no persistent receipt or root-level install-state folder is left behind on disk.

## LSS

```powershell
$Game = '<installed-Retribution-game-directory>'
$Archive = '<path-to-built-LSS.sga>'
$Build = (Resolve-Path 'out/build/mingw-x86').Path
$Resources = Join-Path (Get-Location).Path 'out/lss-launcher-resources'
python -B packaging/launcher_resources.py prepare --variant lss `
  --game-root $Game --archive $Archive --runtime "$Build/LSS.dll" `
  --identity "$Build/generated/runtime/runtime_build_identity.h" --output $Resources
cmake -S . -B $Build "-DLSS_LAUNCHER_RESOURCE_DIR=$Resources"
cmake --build $Build --target LssLauncher
python -B packaging/launcher_resources.py archive --variant lss `
  --launcher "$Build/LssLauncher.exe" --output out/LSS.zip
```

## LSSFS

LSSFS verifies and copies stock `LastStandPatch.dll` directly from the player's Final Stand installation during install or repair. `packaging/final_stand/final_stand_package.py` detects which `LSSFS.sga` variant you pass by hash:

- **`lssfs` (`147,228` B, lobby-only dev archive):** Embeds only the 4 patched `.gfx` movies (`DATA` TOC only).
- **`lssfs-local` (`32,488,770` B, full player archive):** Adds `DATA`-only Nightbringer & protector `.dds` portraits/tabs and `nightbringer.motiontree` `sfx_idle` audio patch (zero `.rbf` overrides; after `PropertyBagGroupManager::LoadAll()`, `LSSFS.dll` applies the 4 summon `SquadUIExt::icon_name` portraits and 3 Eldar Ranger `SquadUIExt::decorator_name` fixes via `final_stand_summon_portraits.cpp`, plus 7 broken/empty Necron `Wargear` `+0x25C` icon overrides including `Monolithic Diadem` via `final_stand_wargear_icons.cpp`), Sister & Magos debrief portraits, ranged decorators, missing ability icons, and local `.pak` arena scenarios. Both variants emit the single unified `[data:common]`-only `LSSFS.module` via `generate_descriptor.py` (`transform_lssfs_direct`), prepending `folder.01 = LSSFS\Data` and `archive.01 = LSSFS\Archives\LSSFS.sga` while keeping `[attrib:common]` byte-identical to stock `finalstand.module`.

```powershell
$FsGame = '<installed-Final-Stand-game-directory>'
$FsArchive = '<path-to-built-LSSFS.sga>'
$Build = (Resolve-Path 'out/build/mingw-x86-lssfs').Path
$Resources = Join-Path (Get-Location).Path 'out/lssfs-launcher-resources'
python -B packaging/launcher_resources.py prepare --variant lssfs `
  --game-root $FsGame --archive $FsArchive --runtime "$Build/LSSFS.dll" `
  --identity "$Build/generated/final-stand-runtime/runtime_build_identity.h" --output $Resources
cmake -S . -B $Build "-DLSSFS_LAUNCHER_RESOURCE_DIR=$Resources"
cmake --build $Build --target LssFsLauncher
python -B packaging/launcher_resources.py archive --variant lssfs `
  --launcher "$Build/LssFsLauncher.exe" --output out/LSSFS.zip
```

## Join Lobby, URI Protocols & Launch Switches

- **Join lobby card & `--join-uri <uri>`:** Both launchers provide an input card and CLI flag (`--join-uri <uri>`) accepting `dow2lss://join/<8hex>`, `dow2lssfs://join/<8hex>`, `https://...#<8hex>` bounce URLs, or bare 8-character hex codes (rejecting zero IDs, cross-mod URLs, and invalid tokens). If the matching mod is already running, the launcher dispatches the join over `\\.\pipe\LssLobbyJoin_<mod>_<pid>` without restarting `DOW2.exe`; otherwise it launches via Steam without `+connect_lobby` and polls the runtime pipe (`lobby_cold_join.h`) until `online_compatibility_identity` and Relic Online login are ready (aborting promptly if the launcher closes).
- **Per-user `HKCU` URI protocol registration (`uri_protocol_registration.cpp`):** Installing, updating, or repairing registers `HKCU\Software\Classes\dow2lss` (`LSS`) or `dow2lssfs` (`LSSFS`) with `shell\open\command` set to `"<installed-exe>" --join-uri "%1"` (zero elevation/UAC required) and dedicated per-variant window classes so secondary URI clicks forward to an existing launcher instance. Uninstalling removes only that variant's key when its command path matches the uninstalled executable (and `LssFsLauncher.exe` also removes any staged `LSSFS\Data` directory cleanly without touching `finalstand\Data`).
- **Runtime launch switches:** Both launchers use native intro movies, fullscreen presentation, focus pause, and sound by default; `--no-movies` (alias `--silent-qa`), `--no-sound`, `--window`, `--background` (opt-in background-active QA switch that keeps focus and cursor untouched on the primary monitor, defaulting to the first secondary display), and `--display <N>` / `--display=<N>` (`1..16`, matching Windows Settings display numbering) act as independent test switches.
