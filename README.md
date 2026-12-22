![Last Stand Solo](assets/shared/docs/hero_banner.png)

# Last Stand Solo

[![Offline checks](https://github.com/Jollfye/dow2-lss/actions/workflows/offline-ci.yml/badge.svg)](https://github.com/Jollfye/dow2-lss/actions/workflows/offline-ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/Jollfye/dow2-lss?color=e2a036)](https://github.com/Jollfye/dow2-lss/releases/latest)
[![Total Downloads](https://img.shields.io/github/downloads/Jollfye/dow2-lss/total?color=e2a036)](https://github.com/Jollfye/dow2-lss/releases)
[![License: GPLv3](https://img.shields.io/github/license/Jollfye/dow2-lss?color=3fa895)](LICENSE)

[Player Website](https://jollfye.github.io/dow2-lss/) · [YouTube Showcase](https://youtu.be/lV0b70jDQfM) · [Discord](https://discord.gg/8ZEjjFJNh2) · [Releases](https://github.com/Jollfye/dow2-lss/releases) · [Player Guide](docs/player/PLAYER_GUIDE.md) · [Allure Test Report](https://jollfye.github.io/dow2-lss/allure/) · [Report a Bug](https://github.com/Jollfye/dow2-lss/issues/new/choose) · [❤️ Ko-fi](https://ko-fi.com/jollfye)

Last Stand Solo (**LSS**) extends *Warhammer 40,000: Dawn of War II - Retribution*'s The Last Stand with local `SOLO` play and configurable `AI` companions (`CUSTOM`, `RANDOM`, `EMPTY`, `OPEN`) for 1–3 human players while preserving stock `VANILLA` online compatibility. **LSSFS** brings the same `SOLO` and 1–3-player `AI` (`OPEN`) workflow to an existing Final Stand 0.81 installation while preserving stock `FINAL STAND` online compatibility.

> **Watch the 1:44 Showcase Video:** [Dawn of War II: Last Stand Solo & AI Bots v1.0 on YouTube](https://youtu.be/lV0b70jDQfM) (SOLO mode, custom AI bots, Level 1–20 sandbox, 1-click co-op links, and Final Stand LSSFS combat).

```mermaid
flowchart LR
    Player["Player"] -->|"Run from ZIP or mod folder"| Launcher["LssLauncher.exe or LssFsLauncher.exe"]
    Launcher -->|"Install / Update / Repair / Remove"| Ini["User Settings (LSS.ini or LSSFS.ini)"]
    Launcher -->|"Play via Steam"| Game["DOW2.exe"]
    Game -->|"Loads runtime DLL"| Runtime["LSS.dll or LSSFS.dll"]
    Game -->|"Mounts UI archive"| Archive["LSS.sga or LSSFS.sga"]
```

## Quick Play

- **Retribution (`LSS`):** `LssLauncher.exe` is a standalone single-EXE installer you can extract anywhere (for example, `Downloads` or any folder). Open it, confirm or browse to your Steam Retribution folder containing `DOW2.exe`, click **Install**, then click **Play**.
- **Final Stand (`LSSFS`):** `LssFsLauncher.exe` is also a standalone single-EXE installer extractable anywhere — open it, let it detect and verify your Steam Retribution + Final Stand folder, and click **Install**, then click **Play** (it copies `LastStandPatch.dll` cleanly into `LSSFS/`). `LSSFS` preserves stock `FINAL STAND` online compatibility — including joining native Final Stand rooms or Discord 8-character lobby codes via **Join lobby** and playing all 16 native Final Stand maps without needing `final-stand-launcher.exe` — while the original Final Stand launcher keeps handling Final Stand updates and repairs. (Final Stand community: [Final Stand Discord](https://discord.gg/sHh8XpHWvm) · [Final Stand Patreon](https://www.patreon.com/c/ScenarioGames) · [ModDB](https://www.moddb.com/mods/final-stand-mod-for-dow2-retribution) · [GitHub](https://github.com/Noobulater/finalstand-release))
- **Maintenance, Auto-Update & Join Lobby:** The single primary button changes dynamically between **Install**, **Update** (when a newer stable GitHub Release is detected in the background on startup, or when an existing install's launcher hash differs), and **Play** (when current). Clicking **Update** for a new release downloads it with a cancellable progress bar, verifies `SHA256SUMS.txt`, updates both the launcher and mod files without touching `LSS.ini` / `LSSFS.ini`, and restarts automatically (no admin rights required on standard Steam installs; offline or failed checks never block **Play**). Click **Reinstall** to repair or refresh mod files, or **Remove** to uninstall while preserving `LSS.ini` / `LSSFS.ini` unless **Remove settings (INI)** is checked (and cleaning up any staged `LSSFS\Data` directory without touching `finalstand\Data`). Installing/reinstalling also registers per-user (`HKCU`) `dow2lss://` / `dow2lssfs://` URI handlers (and **Remove** cleans them up), while the built-in **Join lobby** card accepts invite links or 8-character codes (including native Final Stand rooms in `LSSFS`) for zero-restart warm joins or deterministic cold Steam launches over IPC. Switch launcher UI language in the top-right corner; Steam **Play** always launches unmodified Retribution.

<details>
<summary>Launcher rules, identity guarantees, and verification scope</summary>

- Both installers are standalone single-EXE packages that work identically from any extracted folder (such as `Downloads`) or after installation (`LSS/LssLauncher.exe` or `LSSFS/LssFsLauncher.exe`).
- Local `SOLO` and 1-player `AI` matches launch straight into loading with no 30-second countdown, while `VANILLA`, `FINAL STAND`, and `AI` (`OPEN` with human guests) preserve the 30-second countdown.
- `LssFsLauncher.exe` supports the pinned Final Stand version plus a soft amber-warning compatibility mode when Final Stand receives a newer update or hotfix; it verifies and copies stock `LastStandPatch.dll` cleanly on install or reinstall. In `FINAL STAND` online mode, `LSSFS.dll` preserves stock `dataCRC` parity and stages all 16 native Final Stand maps into isolated `LSSFS\Data` (auto-cleared on `SOLO`/`AI` switch, exit, and uninstall without touching `finalstand\Data`).
- The host hero and race always match the player's actual Last Stand selection; AI companions stay named `AI Companion 1` and `AI Companion 2`.
- UI localization ships across ten native locale catalogs (`LSS.ucs` / `LSSFS.ucs`) with English fallback.
- Both `LSS` and `LSSFS` automatically remove the engine's `1.0x` (`1200p`) HUD scaling cap on higher-resolution (`1440p`/`4K`) displays without affecting `VANILLA` or `FINAL STAND` online compatibility.
- Public lobby invite links (**Share** button in `AI` `OPEN` and `VANILLA`/`FINAL STAND` rows, launcher **Join lobby** card, per-user `HKCU` `dow2lss://` / `dow2lssfs://` registration, static `/join/{lss,lssfs}` bounce pages, native `"Lobby Unavailable"` modal, reversible RelicLink pause/unpause when seats fill/free, Start-only lobby rotation, and `SOLO -> AI` guest-arrival transitions) are implemented and 1-PC live-verified for `LSS` and `LSSFS`; 2-PC real-peer `OPEN` joining, guest read-only lobby mirroring, and stock `VANILLA`/`FINAL STAND` online compatibility are live-verified for both variants, while 3-player `AI` (`OPEN + OPEN`) is implemented and covered by offline protocol/UI/Lua tests (live 3-PC acceptance awaits a third test machine).
- [`LICENSE`](LICENSE) (GNU GPLv3) covers project-authored code, scripts, artwork, tests, and docs only; see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and [Provenance](docs/legal/PROVENANCE.md) for game and third-party boundaries.

</details>

## Documentation Map

Start with **[Documentation Hub](docs/README.md)**:

| Audience | Guide | Covers |
| --- | --- | --- |
| **Players** | [Player Guide](docs/player/PLAYER_GUIDE.md) | Installing, choosing `VANILLA` / `FINAL STAND` / `SOLO` / `AI`, public invite links & Join lobby, companions and wargear, updates & uninstall |
| **Developers** | [Settings & Persistence](src/storage/config/CONFIGURATION.md) | `LSS.ini` `ConfigurationService` (`LSS-CONFIG-2` atomic commit/recovery) and `LSSFS.ini` persistence schema |
| **Developers** | [Architecture](docs/developer/ARCHITECTURE.md) | Shared `core/`, `ui/`, `adapters/dow2/`, symmetrical `variants/{lss,lssfs}/`, and runtime ownership |
| **Developers** | [Source Layout](docs/developer/SOURCE_AUTHORITY.md) | Repository authoring boundary and package directory map |
| **Developers** | [Native Build](docs/developer/BUILD.md) | Prerequisites, generated native headers, CMake presets, runtime builds, and lint |
| **Developers** | [Launcher Packages](docs/developer/LAUNCHER_PACKAGE.md) | Single-EXE `LssLauncher.exe` and `LssFsLauncher.exe` ZIP assembly, Join lobby UI, and `HKCU` URI protocols |
| **Developers** | [Packaging & Assets Hub](packaging/README.md) | UI movie transform DAG, wargear art/cell tables, and `LSS.sga` / `LSSFS.sga` recipes |
| **Developers** | [Resource Preparation](docs/developer/ASSET_PREPARATION.md) | End-to-end game donor extraction and asset preparation sequence |
| **Developers** | [Version Adaptation](docs/developer/VERSION_ADAPTATION.md) | Engine pin architecture, soft Final Stand update compatibility, and `scripts/adapt_version.py` |
| **Developers** | [Static Invite Bounce Site](site/README.md) | Serverless `/join/lss` and `/join/lssfs` static HTML/JS URI handoff pages, local preview, and HTTPS tunnel testing |
| **Developers** | [Product Tests](tests/README.md), [Offline Checks](docs/developer/OFFLINE_TESTS.md) & [Allure Reporting](docs/developer/ALLURE_REPORTING.md) | Offline CTest suite (`scripts/run_offline_checks.ps1`), locale/packaging suites, Allure living documentation rules, and Ruff validation |
| **Legal / Contributors** | [Contributor Rules](AGENTS.md) & [Provenance](docs/legal/PROVENANCE.md) | Verification expectations, scope ledger, and asset distribution boundaries |

## Package & Game Screen Overview

```mermaid
flowchart TD
    Root["Repository Root"] --> Docs["docs/ (player/, developer/, legal/)"]
    Root --> Src["src/ Native Product"]
    Root --> Pkg["packaging/ Asset & Build Recipes"]
    Root --> Scripts["scripts/ Offline & Input Tools"]
    Root --> Tests["tests/ Screen-Grouped Offline Checks"]
    Root --> Assets["assets/ Shared, LSS & LSSFS Inputs"]
    Root --> Site["site/ (Static /join/{lss,lssfs} bounce pages)"]
    Src --> Core["core/ (model/{heroes,wargear,rules}, editor/, network/, session/profiles/, match/, version/)"]
    Src --> Ui["ui/ Engine-Free Screen Presentation"]
    Src --> Adapters["adapters/dow2/ (runtime/{game_image,services}, network/, match_admission/, match/, game_state/{validate_gate}, ui/*)"]
    Src --> Variants["variants/{lss,lssfs}/ Symmetrical Screen Wiring"]
    Src --> Platform["launcher/{apps,window,launch,install} & bootstrap/{injector,verification} & storage/ & utils/"]
    Pkg --> PkgGroups["config/, docs/, movies/ (ui_archive.py), tables/, final_stand/, ui/{codec,lobby,hero,final_stand}/"]
    Tests --> TestGroups["core/, network/, lobby/, hero_selection/, controls/, launcher/, storage/, match/, packaging/, assets/, wargear/, lua/"]
    Scripts --> ScriptGroups["game_inputs/, ui_scroll_inputs/, adapt_version.py, run_offline_checks.ps1"]
```

<details>
<summary>Game-screen packages across variants/lss, variants/lssfs, adapters/dow2/ui, and packaging/</summary>

- **Native runtime (`src/`):** Shared rules in `core/{model/{heroes,wargear,rules},editor,network,session/profiles,match,version}`, pure presentation models in `ui/{controls,lobby}`, shared native engine adapters in `adapters/dow2/{network,match_admission,match,runtime/{game_image,services},game_state/{validate_gate},ui/{controls,hero_selection/{callbacks,roster,preview},loading,lobby/{lobby_sync_controller,controls,lifecycle,party,start},localization,results,wargear}}`, storage/bootstrap/launcher in `storage/{config,save}`, `bootstrap/{injector,verification}`, `launcher/{apps,window,launch,install}`, and matching screen packages under `variants/lss/` and `variants/lssfs/`.
- **Assets & Packaging (`assets/`, `packaging/`):** Scar, UI, and localization inputs under `assets/{shared,last_stand,final_stand}/` (including `assets/last_stand/scar/`), plus `packaging/` root orchestrators (`game_inputs.py`, `stage_helpers.py`, `launcher_resources.py`, `verify_native_sources.py`), `config/`, `docs/`, `movies/` (`ui_archive.py`), `tables/`, `final_stand/`, and `ui/{codec,lobby,hero,final_stand}/`.
- **Docs, Tests & CI (`docs/`, `tests/`, `.github/workflows/`):** Player/developer/legal docs in `docs/{player,developer,legal}/`, offline checks grouped under `tests/{core,network,lobby,hero_selection,controls,launcher,storage,match,packaging,assets,wargear,lua}/`, `scripts/{game_inputs,ui_scroll_inputs,adapt_version.py,run_offline_checks.ps1}`, and `offline-ci.yml`.

</details>

## License & Legal Notice

- **Project Code & Original Assets:** Copyright (C) 2026 Last Stand Solo contributors. Licensed under the **[GNU General Public License v3.0 (GPLv3)](LICENSE)**, covering original project-authored source code, build/packaging scripts, launcher artwork and icons, localization catalogs, tests, and documentation (derivative works and forks of covered code must remain open source under GPLv3).
- **Game Intellectual Property & Third-Party Rights:** *Warhammer 40,000*, *Dawn of War*, *Dawn of War II*, *Retribution*, and *The Last Stand* marks, lore, characters, and game assets belong to **Games Workshop Limited**, **Relic Entertainment**, and **SEGA Corporation**. *Final Stand* is an independent community modification maintained by the Final Stand team.
- **Unofficial Fan Project:** This repository is unofficial, non-commercial, and unaffiliated with Games Workshop, Relic Entertainment, SEGA, Valve, or the Final Stand team. No original `DOW2.exe` binaries, vanilla game `.sga` archives, or proprietary media files are distributed; you must own a legal copy of the base game (and Final Stand for `LSSFS`). See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and [Provenance](docs/legal/PROVENANCE.md) for details.

## Development Credits

AI coding agents and models from **OpenAI**, **Google**, and **DeepSeek** were used during reverse engineering, implementation, refactoring, automated testing, and documentation of this project.
