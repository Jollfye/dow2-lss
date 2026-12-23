# Version Adaptation Guide

This repository centralizes native binary verification pins so future *Dawn of War II: Retribution* or *Final Stand* releases — as well as silent in-place *Final Stand* hotfixes that keep `ModVersion` unchanged — are easy to diagnose and adapt without hunting across C++ and packaging sources.

## Pin Architecture

| Layer | File / Mechanism | Strictness | Why |
| --- | --- | --- | --- |
| **Base engine binaries** | [`src/bootstrap/verification/supported_game.h`](../../src/bootstrap/verification/supported_game.h) | **Strict SHA-256** (`DOW2.exe`, `SimEngine.dll`, `Localizer.dll`) | Runtime detours, UI globals, and injector addresses depend on exact engine RVAs. |
| **Final Stand add-on (`LSSFS`)** | [`src/variants/lssfs/runtime/final_stand_profile.cpp`](../../src/variants/lssfs/runtime/final_stand_profile.cpp) & [`packaging/config/final_stand_mount_profile.json`](../../packaging/config/final_stand_mount_profile.json) | **3-tier compatibility** (`UnsupportedGame`, `NotInstalled`, `Verified`, `UpdatedVersion`) | Final Stand releases and hotfixes adjust UI, tuning, scenarios, or `fsmods/LastStandPatch.dll` without altering `DOW2.exe`. |
| **Inner SGA5 / movie / SCAR inputs** | [`packaging/game_input_profile.py`](../../packaging/game_input_profile.py), [`cmake/FinalStandRuntime.cmake`](../../cmake/FinalStandRuntime.cmake) & [`packaging/verify_native_sources.py`](../../packaging/verify_native_sources.py) | **Strict pinned donor hashes, generated header hashes & CMake module pins** | Derived hero tables, SWF hooks, and the dynamic SCAR Lua overlay must match reviewed donor bytes; CMake recipe pins are enforced by `test_public_repo_integrity.py`. |
| **Extracted game UI / tables** | [`packaging/config/companion_table_pins.json`](../../packaging/config/companion_table_pins.json) | **Refreshable pin ledger** | Regenerated deterministically from owned base-game + Final Stand files via [`packaging/game_inputs.py`](../../packaging/game_inputs.py). |

## How Runtime Degradation & Silent Hotfixes Work

1. **`LssLauncher.exe` (Vanilla Retribution):** requires `DOW2.exe` matching `LSS_SUPPORTED_GAME_SHA256`.
2. **`LssFsLauncher.exe` / `LSSFS.dll` (Final Stand):**
   - Requires `DOW2.exe` matching `LSS_SUPPORTED_GAME_SHA256`.
   - Requires structurally valid Final Stand files (`finalstand.module`, valid 32-bit x86 `Profiler.dll` and `fsmods/LastStandPatch.dll`, and valid `.sga` / config files).
   - Compatibility checking is **content-hash-based, not `ModVersion`-based**: if every pinned byte/SHA-256 matches `final_stand_mount_profile.json`, compatibility is `Verified`; if any file changed — even during an in-place hotfix that leaves `ModVersion` untouched in `finalstand.module` — compatibility becomes `UpdatedVersion`.
   - In `UpdatedVersion`, `LssFsLauncher.exe` shows an **amber warning** while keeping play/uninstall/repair enabled and dynamically binding a valid PE32/i386 `fsmods/LastStandPatch.dll` into `LSSFS/fsmods/LastStandPatch.dll`.
   - Both the launcher title bar ([`src/launcher/window/launcher_version.cpp`](../../src/launcher/window/launcher_version.cpp)) and `LSSFS.dll`'s `online_compatibility_identity` ([`src/variants/lssfs/runtime/final_stand_profile.cpp`](../../src/variants/lssfs/runtime/final_stand_profile.cpp)) read `ModVersion` dynamically from `finalstand.module`, while compile-time fallback strings and launcher prompts are generated directly from `mod_version` in [`packaging/config/final_stand_mount_profile.json`](../../packaging/config/final_stand_mount_profile.json) (`final_stand_version.generated.h` via [`CMakeLists.txt`](../../CMakeLists.txt)).

## Inspecting a New Final Stand Release or Silent Hotfix

Run `scripts/adapt_version.py` from `public/` against the updated game directory (optionally including `--map-cache` pointing to the downloaded arena `.pak` directory, typically `C:\Users\Public\finalstand\finalstand-release-main\paks` where `02.pak..16.pak` live):

```powershell
python -B scripts/adapt_version.py --check-pins
python -B scripts/adapt_version.py --game-root "D:\Games\Dawn of War II - Retribution" --map-cache "C:\Users\Public\finalstand\finalstand-release-main\paks"
```

When `Status: UPDATED_FINAL_STAND` is reported (either `same_version_hotfix` or `descriptor_or_version_update`), `adapt_version.py` inspects both outer files (`final_stand_mount_profile.json`), map `.pak` files, and the **11 pinned inner SGA5 members** inside `finalstand_attrib.sga` and `finalstand_data.sga` to pinpoint the exact rebuild scope.

1. **Emit a candidate profile snapshot** outside tracked config first and review diffs:
   ```powershell
   python -B scripts/adapt_version.py --game-root "D:\Games\Dawn of War II - Retribution" --map-cache "C:\Users\Public\finalstand\finalstand-release-main\paks" --emit-profile out/fs_profile_candidate.json
   ```
2. **Refresh extracted game inputs** if Final Stand archives changed:
   ```powershell
   python -B packaging/game_inputs.py --game-root "D:\Games\Dawn of War II - Retribution" --output-dir out/game_inputs_lssfs --variant lssfs
   ```
3. **Update only the affected layers** using the impact checklist below.
4. **Verify**:
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run_offline_checks.ps1 -BuildDir out/offline-check -Lua lua5.1
   python -B scripts/lint.py --python-only
   ```
   *(If `final_stand_mission_lua.generated.h` changed, also pass `-FinalStandMissionHeader out/lssfs-roster-local-1/final_stand_mission_lua.generated.h`; omit `--python-only` and pass `--compile-commands` / `--final-stand-roster-dir` / `--profile-dir` / `--runtime-identity-dir` or run `cmake --build --preset mingw-x86-lssfs --target lssfs-lint` for Cppcheck.)*

> [!IMPORTANT]
> **CMake module pin rule (`packaging/verify_native_sources.py`):** Whenever you edit `cmake/FinalStandRuntime.cmake` (for example after updating any of the 5 generated header SHA-256 pins) or any other pinned CMake file/`build.ps1`/`CMakePresets.json`, you **must** update its canonical hash in `_CMAKE_MODULE_PINS` (or `_RECIPE_TEXT_PINS`) inside [`packaging/verify_native_sources.py`](../../packaging/verify_native_sources.py), or `test_public_repo_integrity.py` will fail.

> [!NOTE]
> **Pinned `lssfs-local` assets not checked by `adapt_version.py`:** `adapt_version.py` inspects the outer `final_stand_mount_profile.json` files, map `.pak` files, and the 11 inner members in `PROFILES["lssfs"]`. When `ui_archive.py --variant lssfs-local` runs, it also checks pins in [`final_stand_nightbringer.py`](../../packaging/final_stand/final_stand_nightbringer.py), [`final_stand_debrief_portraits.py`](../../packaging/final_stand/final_stand_debrief_portraits.py), [`final_stand_decorators.py`](../../packaging/final_stand/final_stand_decorators.py), and [`final_stand_ability_icons.py`](../../packaging/final_stand/final_stand_ability_icons.py) (covering `000_data.sga`, `003_data.sga`, `005_data.sga`, `finalstand_data.sga`, and `race_necron.sga`; zero `.rbf` attribute files are packaged into `LSSFS.sga`). Visual-only post-`LoadAll()` in-memory overrides in `final_stand_summon_portraits.cpp` (summon `SquadUIExt::icon_name` portraits + Ranger `SquadUIExt::decorator_name`) and `final_stand_wargear_icons.cpp` (7 broken/empty Necron `Wargear` icon paths pointing to stock `005_data.sga` / `content_data.sga` textures) are verified against `DOW2.exe` / `SimEngine.dll` by `tests/packaging/test_native_hooks.py --game-exe`.

## Impact-Based Hotfix & Release Checklist

| What changed (`adapt_version.py` report) | Required adaptation steps |
| --- | --- |
| **Outer files only** (`LastStandPatch.dll`, `Profiler.dll`, `finalstand.module`, `finalstand.config`, or `.sga` archives with **0 changed inner members**) | Refresh hashes in [`packaging/config/final_stand_mount_profile.json`](../../packaging/config/final_stand_mount_profile.json) from `out/fs_profile_candidate.json` (plus `direct_descriptor` / `direct_config` if descriptor/config changed). No `.gfx`, `.scar`, or generated C++ header rebuild is needed. |
| **Attribute tables** (`tuning_info.rbf`, `fieldnames.flb` in `finalstand_attrib.sga`) | Refresh `FS_TUNING` / `FS_FIELDNAMES` pins in [`packaging/game_input_profile.py`](../../packaging/game_input_profile.py). Regenerate the 4 roster headers (`final_stand_roster.py`) + 5th mission overlay header (`final_stand_mission.py --emit-header`) into a fresh `$FsRoster`, update all 5 SHA-256 pins in [`cmake/FinalStandRuntime.cmake`](../../cmake/FinalStandRuntime.cmake), and refresh `_CMAKE_MODULE_PINS` in [`packaging/verify_native_sources.py`](../../packaging/verify_native_sources.py). |
| **5 SCAR mission donors** (`player.scar`, `survive.scar`, `heroes.scar`, `wavemanager.scar`, `actionmanager.scar` in `finalstand_data.sga`) | Review anchor diffs against [`packaging/final_stand/final_stand_mission.py`](../../packaging/final_stand/final_stand_mission.py), update donor pins in [`packaging/game_input_profile.py`](../../packaging/game_input_profile.py), re-run `final_stand_mission.py --emit-header`, update `final_stand_mission_lua.generated.h` in [`cmake/FinalStandRuntime.cmake`](../../cmake/FinalStandRuntime.cmake), and refresh `_CMAKE_MODULE_PINS` in [`packaging/verify_native_sources.py`](../../packaging/verify_native_sources.py). (`LSSFS.sga` itself intentionally holds zero `survive` SCAR files to keep stock `dataCRC` parity.) |
| **4 UI `.gfx` movies** (`finalstand_data.sga`) | Update `FS_*_MOVIE` pins in [`packaging/game_input_profile.py`](../../packaging/game_input_profile.py), review `FS_READY_SELECTOR_ITEMS` (in `game_input_profile.py`), `INVENTORY_PROFILES["lssfs-local"]` (in [`inventory_movie.py`](../../packaging/movies/inventory_movie.py)), and bytecode/layout anchors such as `NATIVE_MAP_REGISTRATION` in [`final_stand_lobby.py`](../../packaging/final_stand/final_stand_lobby.py), rebuild patched `.gfx` movies and `LSSFS.sga` (`ui_archive.py --variant lssfs-local --archive-dir ... --scenario-paks ...`), then refresh `FS_*_OUTPUT` and `local_addon_archive`. |
| **Map `.pak` cache** (`02.pak..16.pak` or newly added `.pak` files) | Inspect with `--map-cache`, add or update `local_scenarios.routes` entries in [`packaging/config/final_stand_mount_profile.json`](../../packaging/config/final_stand_mount_profile.json), rebuild `LSSFS.sga` via [`packaging/movies/ui_archive.py`](../../packaging/movies/ui_archive.py) (`--variant lssfs-local --archive-dir ... --scenario-paks ...`), and refresh `local_addon_archive`. |

<details>
<summary>Regenerating all 5 LSSFS generated headers and rebuilding `LSSFS.sga` (`lssfs-local`)</summary>

```powershell
$FsGame = '<installed-Final-Stand-game-directory>'
$FsPaks = '<Final-Stand-launcher-cache>/finalstand-release-main/paks'
$FsInputs = 'out/game_inputs_lssfs'
$FsRoster = 'out/lssfs-roster-adapted-1'
python -B packaging/final_stand/final_stand_roster.py `
  --tuning (Join-Path $FsInputs 'tuning_info.rbf') `
  --fieldnames (Join-Path $FsInputs 'fieldnames.flb') `
  --random-donor (Join-Path $FsInputs 'heroes.scar') `
  --attribute-archive "$FsGame/finalstand/Archives/finalstand_attrib.sga" `
  --output-dir $FsRoster
python -B packaging/final_stand/final_stand_mission.py `
  --data-archive "$FsGame/finalstand/Archives/finalstand_data.sga" `
  --attribute-archive "$FsGame/finalstand/Archives/finalstand_attrib.sga" `
  --emit-header (Join-Path $FsRoster 'final_stand_mission_lua.generated.h')
```

Then rebuild any changed `.gfx` movies (`final_stand_lobby.py`, `final_stand_hero.py`, `party_movie.py --variant lssfs`, `inventory_movie.py --variant lssfs-local`) and `LSSFS.sga` (`ui_archive.py --variant lssfs-local --archive-dir "$FsGame/GameAssets/Archives" --scenario-paks $FsPaks ...`).

</details>

### Companion ability targeting

The mission uses each variant's native ability target type and casting range. For Retribution, run these commands from the public project directory after changing the attribute inputs. `<inputs>` is the directory containing the pinned `attribmegabinary.rb2` and `fieldnames.flb`.

```text
python -B packaging/tables/companion_ability_targets.py --retribution-inputs <inputs> --output assets/last_stand/scar/companion_ability_targets.generated.scar
python -B packaging/tables/ai_tactics_header.py
```

The Final Stand mission generator derives its catalog when it emits the mission header. Both catalogs follow equipped abilities and the abilities they unlock or replace. On an FS update, compare the target data against the mounted attribute layers for the enabled heroes before refreshing the mission pin.

## Adapting to a Rare Engine Update (`DOW2.exe`, `SimEngine.dll`, `Localizer.dll`)

If `adapt_version.py` reports `UNSUPPORTED_ENGINE_BINARY`:

1. Compare the new binaries against the prior RVA tables across `src/adapters/dow2/` and [`src/bootstrap/verification/supported_game.h`](../../src/bootstrap/verification/supported_game.h).
2. Update all three constants in [`src/bootstrap/verification/supported_game.h`](../../src/bootstrap/verification/supported_game.h) (single source of truth across C++ runtime/adapter translation units).
3. Update [`scripts/game_inputs/metadata/compatibility.json`](../../scripts/game_inputs/metadata/compatibility.json) (EXE/RB2/generated header pins and `game_state` RVA windows) and refresh `COMPAT_SHA256` in [`scripts/game_inputs/src/generate_inputs.py`](../../scripts/game_inputs/src/generate_inputs.py), then regenerate `game_state` and `mission_loadout` headers.
4. Update `EXPECTED_SHA256`, PE header constants (`EXPECTED_TIMEDATESTAMP`, `EXPECTED_SIZE_OF_IMAGE`), and any shifted `SHIPPED_HOOK_WINDOWS` / `k*Va` / `k*Bytes` pins in [`tests/packaging/test_native_hooks.py`](../../tests/packaging/test_native_hooks.py) and `src/`. Note that [`final_stand_texture_mip_guard.cpp`](../../src/variants/lssfs/runtime/final_stand_texture_mip_guard.cpp) also pins `LSS_SUPPORTED_SPOOGE_SHA256` and `Spooge.dll` RVAs (`test_native_hooks.py --game-exe` verifies `Spooge.dll` alongside `DOW2.exe`), and both [`final_stand_summon_portraits.cpp`](../../src/variants/lssfs/match/mission/final_stand_summon_portraits.cpp) (summon `SquadUIExt::icon_name` + Ranger `decorator_name`) and [`final_stand_wargear_icons.cpp`](../../src/variants/lssfs/wargear/final_stand_wargear_icons.cpp) (`Wargear` `+0x25C` inline icon path) pin `LSS_SUPPORTED_SIM_ENGINE_SHA256` and `SimEngine.dll` RVAs for post-`LoadAll()` in-memory updates.
5. Update `game_executable` in [`packaging/config/final_stand_mount_profile.json`](../../packaging/config/final_stand_mount_profile.json) (checked against `supported_game.h` by `adapt_version.py --check-pins`).
6. Run `scripts/run_offline_checks.ps1 -Lua lua5.1 -GameExe "<path-to-DOW2.exe>" -CapstonePath "<capstone>"` and live runtime verification against the updated executable.
