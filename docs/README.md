# Documentation Hub

Guides are organized by audience so players can set up and play without digging into build or reverse-engineering details.

## For Players (`player/`)

| Guide | Covers |
| --- | --- |
| [Player Guide](player/PLAYER_GUIDE.md) | Installing `LssLauncher.exe` / `LssFsLauncher.exe`, choosing `VANILLA` / `FINAL STAND` / `SOLO` / `AI`, public invite links & Join lobby, AI tactics, wargear/prestige rules, INI files, updates/uninstall, and troubleshooting |

## For Developers (`developer/`)

| Guide | Covers |
| --- | --- |
| [Architecture](developer/ARCHITECTURE.md) | Shared `core/`, `ui/`, `adapters/dow2/`, symmetrical `variants/{lss,lssfs}/`, and runtime ownership |
| [Source Layout](developer/SOURCE_AUTHORITY.md) | `public/` authoring boundary and package map |
| [Settings & Persistence](../src/storage/config/CONFIGURATION.md) | `ConfigurationService` `LSS-CONFIG-2` internals for `LSS.ini` and `LSSFS.ini` atomic schema |
| [Native Build](developer/BUILD.md) | Generating game headers, CMake presets, runtime compilation, and Cppcheck/Ruff lint |
| [Launcher Packages](developer/LAUNCHER_PACKAGE.md) | Assembling single-EXE `LssLauncher.exe` and `LssFsLauncher.exe` ZIP packages |
| [Resource Preparation](developer/ASSET_PREPARATION.md) | Extracting owned game donors and building movies, tables, and `.sga` archives |
| [Version Adaptation](developer/VERSION_ADAPTATION.md) | Centralized `supported_game.h` pins, 3-tier Final Stand compatibility, silent hotfixes, SGA5/map `.pak` checks, and `scripts/adapt_version.py` |
| [Packaging & Assets Hub](../packaging/README.md) | UI movie transform scripts, wargear art/cell tables, and archive packaging |
| [Product Tests](../tests/README.md) | Screen-grouped offline unit tests (`core/`, `network/`, `lobby/`, `hero_selection/`, `controls/`, `launcher/`, `storage/`, `match/`, `packaging/`, `assets/`, `wargear/`, `lua/`) |
| [Offline Checks](developer/OFFLINE_TESTS.md) | Running `scripts/run_offline_checks.ps1` and CI without game binaries |
| [Allure Reporting](developer/ALLURE_REPORTING.md) | English living test documentation standards, `module`/`integration`/`system` pyramid labels, C++/Lua/Python integrations, and report quality gates |
| [Background Live QA](developer/BACKGROUND_QA.md) | Non-intrusive secondary-display live testing with `--background`, `--display <N>`, and `scripts/bg_input.py` |
| [Static Invite Bounce Site](../site/README.md) | Serverless `/join/lss` and `/join/lssfs` static HTML/JS URI handoff pages, local preview, and HTTPS tunnel testing |

## Legal & Provenance (`legal/`)

| Document | Covers |
| --- | --- |
| [Provenance](legal/PROVENANCE.md) | Ownership boundaries, mixed files, game-derived bytes, and third-party runtime terms |
| [Scope Ledger](legal/PROVENANCE-SCOPE.json) | Machine-readable classification of first-party expression vs excluded assets |
| [GNU GPLv3 License](../LICENSE) | Standard GNU General Public License v3.0 text covering project-authored material only |
| [Third-Party Notices](../THIRD_PARTY_NOTICES.md) | Game IP ownership (Games Workshop, Relic, SEGA), Final Stand notice, and toolchain terms |
