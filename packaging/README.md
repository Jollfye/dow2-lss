# Packaging and UI Asset Hub

This directory derives game-local UI movies, `LSS.sga` / `LSSFS.sga` archives, wargear art/cell tables, Final Stand roster/mission inputs, and single-EXE launcher resources from caller-owned *Dawn of War II* files. No game binaries or extracted archives are bundled here; generated outputs belong under `public/out/`.

```mermaid
flowchart TD
    GameInputs["game_inputs.py (Owned Game Donors)"] --> Match["movies/matchmaking_movie.py (last_stand_matchmaking.gfx)"]
    Match -->|"LSS --level-donor"| Hero["movies/hero_movie.py (last_stand_hero_selection_panel.gfx)"]
    GameInputs --> Hero
    GameInputs --> Party["movies/party_movie.py (last_stand_party_panel.gfx)"]
    GameInputs --> Inv["movies/inventory_movie.py + detached_inventory.as"]
    Match -->|"--lss-matchmaking"| FsLobby["final_stand/final_stand_lobby.py (LSSFS Lobby GFX)"]
    Hero -->|"--level-skin"| FsHero["final_stand/final_stand_hero.py (LSSFS Hero GFX)"]
    GameInputs --> Art["tables/companion_art_from_game.py (art table)"]
    Art --> Cell["tables/cell_table.py (cell table)"]
    Hero --> Sga["movies/ui_archive.py (LSS.sga or LSSFS.sga)"]
    Party --> Sga
    Match --> Sga
    Inv --> Sga
    FsLobby --> Sga
    FsHero --> Sga
```

<details>
<summary>Grouped packaging/ directory layout</summary>

- **Root (`public/packaging/`):** Donor extraction and launcher orchestrators (`game_inputs.py`, `game_input_profile.py`, `generate_descriptor.py`, `stage_helpers.py`, `launcher_resources.py`, `verify_native_sources.py`).
- **`config/`:** Default INI templates (`LSS.ini`, `LSSFS.ini`) and pinned tables/mount profiles (`companion_table_pins.json`, `final_stand_mount_profile.json`).
- **`docs/`:** Individual UI movie, archive, and table producer guides.
- **`movies/` & `ui/`:** Standalone GFX producers, `ui_archive.py`, identity pins, and grouped UI transforms (`ui/{codec,lobby,hero,final_stand}/`, including `ui/lobby/lobby_copy_link_button.py` for in-lobby Share buttons, `LSS` Row 3 axis alignment, and `LSSFS` `DefineSprite 142` deduplication).
- **`tables/`:** Wargear art/cell/roster/SCAR header producers (`companion_art_from_game.py`, `cell_table.py`, `last_stand_roster.py`, `companion_ability_targets.py`, `ai_tactics_header.py`, `sga_index.py`, `retribution_attributes.py`).
- **`final_stand/`:** Final Stand (`LSSFS`) roster, mission, UI, summon, asset, and launcher-mount builders (`final_stand_roster.py`, `final_stand_mission.py`, `final_stand_lobby.py`, `final_stand_hero.py`, `final_stand_nightbringer.py`, `final_stand_ability_icons.py`, `final_stand_decorators.py`, `final_stand_debrief_portraits.py`, `final_stand_scenarios.py`, `final_stand_package.py`).

</details>

## Recipe Guides

| Producer / Script | Output Artifact | Guide |
| --- | --- | --- |
| `movies/matchmaking_movie.py` & `final_stand/final_stand_lobby.py` | `last_stand_matchmaking.gfx` (LSS & LSSFS; `--party-donor` required for LSSFS) | [Matchmaking Movie](docs/MATCHMAKING_MOVIE.md) |
| `movies/hero_movie.py` & `final_stand/final_stand_hero.py` | `last_stand_hero_selection_panel.gfx` (LSS & LSSFS) | [Hero Selection Movie](docs/HERO_MOVIE.md) |
| `movies/party_movie.py` | `last_stand_party_panel.gfx` (LSS & `--variant lssfs`) | [Party Panel Movie](docs/PARTY_MOVIE.md) |
| `movies/inventory_movie.py` | `last_stand_inventory.gfx` (shared detached AS2 editor; `--variant lss` / `lssfs` / `lssfs-local`) | [Inventory Movie](docs/INVENTORY_MOVIE.md) |
| `movies/ui_archive.py` | `LSS.sga` or `LSSFS.sga` UI/mission archive (`--variant lss` / `lssfs` / `lssfs-local`) | [UI Archive](docs/UI_ARCHIVE.md) |
| `tables/last_stand_roster.py` | `last_stand_roster.json` & `lss_roster.generated.h` | [Hero Selection Movie](docs/HERO_MOVIE.md) |
| `tables/companion_art_from_game.py` | `wargear_ordinal_art_table.jsonl` (272 rows) | [Art Table](docs/ART_TABLE.md) |
| `tables/cell_table.py` | `wargear_ordinal_cell_table.jsonl` (248 placed, 24 refused) | [Cell Table](docs/CELL_TABLE.md) |
| `tables/companion_ability_targets.py` & `tables/ai_tactics_header.py` | `companion_ability_targets.generated.scar` & `ai_companion_tactics_scar.h` | [Version Adaptation](../docs/developer/VERSION_ADAPTATION.md#companion-ability-targeting) |
| `final_stand/final_stand_roster.py` & `final_stand/final_stand_mission.py` | 4 FS roster/equipment/portrait headers + `final_stand_mission_lua.generated.h` | [Native Build](../docs/developer/BUILD.md#step-3-prepare-final-stand-headers-and-build-lssfs-runtime) |
| `final_stand/final_stand_package.py` | Stages `LSSFS` descriptor/config/catalogs/archive for `launcher_resources.py` | [Launcher Packages](../docs/developer/LAUNCHER_PACKAGE.md#lssfs) |

See [Resource Preparation](../docs/developer/ASSET_PREPARATION.md) for the complete PowerShell extraction sequence, [Native Build](../docs/developer/BUILD.md) for runtime compilation, and [Launcher Packages](../docs/developer/LAUNCHER_PACKAGE.md) for assembling `LssLauncher.exe` / `LssFsLauncher.exe` ZIPs.

<details>
<summary>Authoritative Code Pins and Tool Requirements</summary>

Every script checks donor, intermediate, tool, and output identities before publishing:

- **Input & LSSFS movie/archive pins:** [`game_input_profile.py`](game_input_profile.py) and [`config/final_stand_mount_profile.json`](config/final_stand_mount_profile.json)
- **Current LSS matchmaking & `LSS.sga` pins:** [`movies/last_stand_ui_identity.py`](movies/last_stand_ui_identity.py)
- **Companion art & cell table pins:** [`config/companion_table_pins.json`](config/companion_table_pins.json)
- **External tools:** Python 3.10+, Windows, DoW2ToolBox `Archive.exe` (`640,384` B), FFDec 26.3.0, and JDK 21.0.12.1+1 pinned in [`toolpins.json`](../scripts/ui_scroll_inputs/metadata/toolpins.json) (`movies/party_movie.py`, `tables/companion_art_from_game.py`, and `tables/cell_table.py` run in pure Python without FFDec/JDK).

</details>
