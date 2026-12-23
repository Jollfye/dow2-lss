# Native Build Guide

This guide covers both **offline contributor builds/tests** (no game files required) and **full playable builds** (`LSS.dll` / `LssLauncher.exe` and `LSSFS.dll` / `LssFsLauncher.exe`) run from the repository root (`public/` if using the development monorepo). Keep all extracted inputs and build trees under `out/`.

```mermaid
flowchart LR
    Inputs["Owned Game Files and Archives"] -->|"generate_inputs.py"| Headers["Generated Native Headers"]
    Inputs -->|"packaging scripts"| Assets["UI Movies, Tables, and .sga Archive"]
    Headers --> CMake["CMake Presets (mingw-x86 / mingw-x86-lssfs)"]
    Assets --> CMake
    CMake --> Runtime["LSS.dll or LSSFS.dll"]
    Runtime --> Launcher["launcher_resources.py + LssLauncher / LssFsLauncher ZIP"]
    Assets --> Launcher
```

## Build Profiles & Requirements

Choose the workflow that matches what you want to do:

| Profile | Required tools & files | What it lets you build/run |
| --- | --- | --- |
| **Offline native build & checks** *(no game installation required)* | Windows 10/11 (32-bit x86 execution), CMake 3.21+, Ninja, Python 3.10+, Ruff (`python -m pip install ruff==0.17.3`), and MSYS2 `MINGW32`/`UCRT64` (`pacman -S mingw-w64-i686-gcc mingw-w64-i686-binutils mingw-w64-ucrt-x86_64-lua51`) | Build and run the offline suite (CTest, Python packaging, Lua 5.1 mission fixtures and Ruff) with `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run_offline_checks.ps1 -BuildDir out/offline-check -Lua lua5.1` |
| **Optional test & lint tools** | **Cppcheck** (for `lss-lint` / `lssfs-lint` native C++17 static analysis; override via `LSS_CPPCHECK`), **clang-tidy** (LLVM static analysis via `--with-clang-tidy` or `--clang-tidy-only`; override via `LSS_CLANG_TIDY`), and **Node.js** (for `tests/assets/` hero-editor Scaleform lifecycle fixture) | Not required to compile `LSS.dll`/`LSSFS.dll` or package ZIPs; required only when running native C++ lint or local Scaleform asset tests |
| **Full playable `LSS.zip` / `LSSFS.zip` release build** *(build-only)* | Offline build tools above **plus**: owned Steam *Dawn of War II: Retribution* (`DOW2.exe` `3.19`; plus Final Stand and its `.pak` map cache for `LSSFS`), **FFDec 26.3.0**, **JDK 21.0.12.1+1**, and **DoW2ToolBox `Archive.exe`** | Extract donor assets, regenerate tables/headers/movies/`.sga`, compile `LSS.dll` / `LSSFS.dll`, and assemble `LSS.zip` / `LSSFS.zip` via [Launcher Packages](LAUNCHER_PACKAGE.md) |

- Add CMake, Ninja, Python, Ruff, and `mingw32/bin` (`i686-w64-mingw32-g++`, `objdump`) to `PATH` (pass `-Lua <msys2>/ucrt64/bin/lua5.1.exe` for mission checks rather than mixing `ucrt64/bin` into `PATH`), or pass explicit tool paths via `CMakeUserPresets.json` / `-DLSS_CXX_COMPILER=<path>` / [Offline Checks](OFFLINE_TESTS.md) flags.

---

## Step 1: Generate Native Headers & Prepare LSS Assets

First generate the pinned C++ headers from owned game inputs via `scripts/game_inputs/src/generate_inputs.py`. Use a fresh output directory under `out/` if updated sources change a header pin.

<details>
<summary>PowerShell commands for game-state, loadout, and Retribution roster native headers</summary>

```powershell
$GameExe = '<path-to-owned-DOW2.exe>'
$RB2 = '<path-to-extracted-attribmegabinary.rb2>'
$Fieldnames = '<path-to-extracted-fieldnames.flb>'
$Generated = Join-Path (Get-Location).Path 'out/generated-inputs'
python -B scripts/game_inputs/src/generate_inputs.py game_state --exe $GameExe --out-dir (Join-Path $Generated 'game_state')
if ($LASTEXITCODE -ne 0) { throw 'Game-state input generation failed.' }
python -B scripts/game_inputs/src/generate_inputs.py mission_loadout --rb2 $RB2 --out-dir (Join-Path $Generated 'mission_loadout')
if ($LASTEXITCODE -ne 0) { throw 'Loadout input generation failed.' }
python -B packaging/tables/last_stand_roster.py --attrib $RB2 --fieldnames $Fieldnames --output-dir (Join-Path $Generated 'lss-roster')
if ($LASTEXITCODE -ne 0) { throw 'Retribution roster generation failed.' }
```

- `game_state` emits `build_profile.h`, `last_stand_hero_editor_windows.h`, `last_stand_results_windows.h`, and `last_stand_preview_windows.h`.
- `mission_loadout` emits `configured_loadout_scar.h`. See [game_inputs README](../../scripts/game_inputs/README.md) for extraction details.
- `last_stand_roster.py` emits `lss_roster.generated.h` (required by `LSS` CMake at `LSS_ROSTER_DIR`, defaulting to `out/generated-inputs/lss-roster`) and `last_stand_roster.json` (consumed by `hero_movie.py`).

</details>

Then follow [Resource Preparation](ASSET_PREPARATION.md) to produce `$Art` (`wargear_ordinal_art_table.jsonl`), `$Cell` (`wargear_ordinal_cell_table.jsonl`), and `LSS.sga` (see [Packaging & Assets Hub](../../packaging/README.md)).

## Step 2: Build LSS Runtime and Package

Build `LSS.dll` (`mingw-x86`) and package `LSS.zip`. Configure the LSS build against the generated native headers and companion tables (`LSS_COMPANION_ART_TABLE`, `LSS_COMPANION_CELL_TABLE`; pass `-DLSS_ROSTER_DIR=...` if not using `out/generated-inputs/lss-roster`), build `lss_runtime_identity`, and then assemble `LSS.zip` via [Launcher Packages](LAUNCHER_PACKAGE.md#lss).

<details>
<summary>Configure and build LSS.dll (`mingw-x86`)</summary>

```powershell
cmake --preset mingw-x86 "-DLSS_GAME_PROFILE_DIR=$Generated/game_state" `
  "-DLSS_LOADOUT_HEADER_DIR=$Generated/mission_loadout" `
  "-DLSS_COMPANION_ART_TABLE=$Art" "-DLSS_COMPANION_CELL_TABLE=$Cell"
if ($LASTEXITCODE -ne 0) { throw 'LSS configuration failed.' }
cmake --build --preset mingw-x86 --target lss_runtime_identity
if ($LASTEXITCODE -ne 0) { throw 'LSS runtime build failed.' }
```

</details>

## Step 3: Prepare Final Stand Headers and Build LSSFS Runtime

For **LSSFS** (`LSSFS.dll` -> `LSSFS.zip`), prepare the Final Stand donor headers **before** configuring CMake:

1. Extract the Final Stand donor assets (`lssfs` profile in `packaging/game_inputs.py`).
2. Generate the authored hero/wargear headers + `last_stand_roster.json` (`packaging/final_stand/final_stand_roster.py`).
3. Emit the dynamic Lua mission overlay header `final_stand_mission_lua.generated.h` (`packaging/final_stand/final_stand_mission.py --emit-header`; `LSSFS.sga` intentionally holds zero `survive` SCAR files to keep stock Final Stand `dataCRC` parity). See [Architecture](ARCHITECTURE.md) for the internal `LssFs*V1` runtime contracts consuming these tables.

When the roster or mission generator changes, reuse the verified donor inputs, choose a fresh `$FsRoster` directory, and repeat steps 2 and 3. Reconfigure the existing build with that directory. CMake verifies all **five** pinned headers in `LSS_FINAL_STAND_ROSTER_DIR` (`final_stand_roster.generated.h`, `final_stand_debrief_portraits.generated.h`, `final_stand_random_pool.generated.h`, `final_stand_host_equipment.generated.h`, and `final_stand_mission_lua.generated.h`) and rejects stale tables.

<details>
<summary>1) Commands to extract FS inputs, build roster headers, and emit the mission overlay header</summary>

```powershell
$FsGame = '<installed-Final-Stand-game-directory>'
$FsInputs = 'out/lssfs-inputs-local-1'
$FsRoster = 'out/lssfs-roster-local-1'
python -B packaging/game_inputs.py --variant lssfs `
  --game-root $FsGame --output-dir $FsInputs
if ($LASTEXITCODE -ne 0) { throw 'Final Stand input preparation failed.' }

python -B packaging/final_stand/final_stand_roster.py `
  --tuning (Join-Path $FsInputs 'tuning_info.rbf') `
  --fieldnames (Join-Path $FsInputs 'fieldnames.flb') `
  --random-donor (Join-Path $FsInputs 'heroes.scar') `
  --attribute-archive "$FsGame/finalstand/Archives/finalstand_attrib.sga" `
  --output-dir $FsRoster
if ($LASTEXITCODE -ne 0) { throw 'Final Stand roster generation failed.' }

python -B packaging/final_stand/final_stand_mission.py `
  --data-archive "$FsGame/finalstand/Archives/finalstand_data.sga" `
  --attribute-archive "$FsGame/finalstand/Archives/finalstand_attrib.sga" `
  --emit-header (Join-Path $FsRoster 'final_stand_mission_lua.generated.h')
if ($LASTEXITCODE -ne 0) { throw 'Final Stand mission overlay generation failed.' }
```

</details>

Next build `LSSFS.sga` via [UI Archive Recipe](../../packaging/docs/UI_ARCHIVE.md#final-stand-add-on), compile `LSSFS.dll` (`mingw-x86-lssfs`), and assemble `LSSFS.zip` via [Launcher Packages](LAUNCHER_PACKAGE.md#lssfs). LSSFS boots via Steam against an installed Final Stand directory, validating loaded binaries against [`packaging/config/final_stand_mount_profile.json`](../../packaging/config/final_stand_mount_profile.json); `LSSFS` supports stock `FINAL STAND` online play across all 16 native maps via isolated `LSSFS\Data` staging while the original Final Stand launcher keeps handling Final Stand updates and repairs.

- **Settings (`LSSFS/LSSFS.ini`):** Created only when local mode or companion settings change; updates and default uninstalls keep it intact (clean removal: select **Remove settings (INI)** in `LssFsLauncher.exe` or run `LssFsLauncher.exe --game-root $FsGame --uninstall --delete-settings`).
- **Launch flags (both variants):** Intro movies, fullscreen presentation, focus-pause behavior, and sound use standard engine defaults; pass `--no-movies` (alias `--silent-qa`), `--no-sound`, `--window`, `--background` (opt-in windowed background-active QA switch that keeps focus and cursor untouched on the primary monitor, defaulting to the first secondary display), and/or `--display <N>` / `--display=<N>` (`1..16`, matching Windows Settings display numbering) when needed.

<details>
<summary>2) Configure, build, and manage Final Stand runtime (`mingw-x86-lssfs`)</summary>

```powershell
$EngineProfile = Join-Path (Get-Location).Path 'out/generated-inputs/game_state'
python -B scripts/game_inputs/src/generate_inputs.py game_state --exe (Join-Path $FsGame 'DOW2.exe') --out-dir $EngineProfile
if ($LASTEXITCODE -ne 0) { throw 'Final Stand engine input generation failed.' }
cmake --preset mingw-x86-lssfs "-DLSS_GAME_PROFILE_DIR=$EngineProfile" `
  "-DLSS_FINAL_STAND_ROSTER_DIR=$((Resolve-Path $FsRoster).Path)"
if ($LASTEXITCODE -ne 0) { throw 'Final Stand configuration failed.' }
cmake --build --preset mingw-x86-lssfs --target lss_fs_runtime_identity
if ($LASTEXITCODE -ne 0) { throw 'Final Stand native build failed.' }
```

Remove settings and owned LSSFS installation cleanly using the launcher CLI:

```powershell
& "$FsGame/LSSFS/LssFsLauncher.exe" --game-root $FsGame --uninstall --delete-settings
```

Default reference configuration: [`packaging/config/LSSFS.ini`](../../packaging/config/LSSFS.ini).

</details>

## Build Presets & Options

| Preset / Option | Purpose & Scope |
| --- | --- |
| `mingw-x86` | Standalone `LSS.dll` (and `LssLauncher.exe` once `LSS_LAUNCHER_RESOURCE_DIR` is set); default build target `lss-product`. |
| `mingw-x86-tests` | Default first preset (`LSS_TESTS_ONLY=ON`); configures, builds (`lss-tests`), and runs offline CTests with zero game-derived inputs. |
| `mingw-x86-lssfs` | Sets `LSSFS_ONLY=ON`; builds `LSSFS.dll` (and `LssFsLauncher.exe` once `LSSFS_LAUNCHER_RESOURCE_DIR` is set) using `LSS_GAME_PROFILE_DIR` and `LSS_FINAL_STAND_ROSTER_DIR`; default target `lssfs-product`. |
| `mingw-x86-development` / `LSS_ENABLE_DEVELOPMENT_PROFILE` | Sets `LSS_ENABLE_DEVELOPMENT_PROFILE=ON` (`OFF` in release presets). Seeds `[diagnostics]` (`logs`, `tracing`, `developer_probes`) to `1` on first-time INI creation only; never for release distribution. |
| `LSS_LOCAL_PLAY_ONLY` | CMake option (`OFF` by default). Strips `online_compatibility_identity` and `open_party_sync` from `LSS.dll` for local-only builds. |
| `LSS_LAUNCHER_GENERATION` | Positive 32-bit integer (`1` by default) compiled as `LSS_LAUNCHER_GENERATION` into launcher executables. |
| `build.ps1` | PowerShell wrapper for standalone `LSS` Ninja builds (`-GameProfileDir`, `-LoadoutHeaderDir`, `-CompanionArtTable`, `-CompanionCellTable`, optional `-Compiler`, `-OutputDir`), isolating `TEMP`/`TMP` under the build tree. |

- **Why `CMAKE_BUILD_TYPE` stays empty:** `CMakePresets.json` sets `"CMAKE_BUILD_TYPE": ""` and `CMakeLists.txt` clears implicit `CMAKE_*_FLAGS_*` so every target uses explicit `-m32 -O2` flags and `$<CONFIG>` in `cmake/RuntimeIdentity.cmake` resolves without an extra config subdirectory (`generated/runtime/runtime_build_identity.h` and `generated/final-stand-runtime/runtime_build_identity.h`).
- **Why launchers use a two-pass build:** Pass 1 builds `lss_runtime_identity` (or `lss_fs_runtime_identity`), which hashes the linked DLL into `runtime_build_identity.h`. `packaging/launcher_resources.py prepare` verifies that header against the DLL and stages `launcher_package.rc` + `payload/*.bin`. Pass 2 reconfigures CMake with `-DLSS_LAUNCHER_RESOURCE_DIR=...` (or `-DLSSFS_LAUNCHER_RESOURCE_DIR=...`) so `LssLauncher` / `LssFsLauncher` embeds both the verified identity header and the resource payload.

### IDE Setup (CLion / VS Code / Visual Studio)

[`CMakePresets.json`](../../CMakePresets.json) is the cross-IDE project entry point (no `.sln` file is needed):

- **Offline development (no game files required):** Open the repository root and enable **`mingw-x86-tests`** (listed first). Build the `lss-tests` target (`cmake --build --preset mingw-x86-tests`) or run individual GoogleTest suites directly (`ctest --preset mingw-x86-tests`).
- **Full `LSS.dll` / `LSSFS.dll` builds in an IDE:** Copy [`CMakeUserPresets.json.example`](../../CMakeUserPresets.json.example) to `CMakeUserPresets.json` (already gitignored), point the `LSS_*` paths to your generated inputs under `out/` (and set `LSS_CXX_COMPILER` if `mingw32/bin` is not on `PATH`), reload CMake, and enable `local-lss` / `local-lssfs` / `local-tests`.

---

## Step 4: Offline Tests & Source Lint

The public runner builds the registered CTest targets (40 default offline CTests: 39 native C++ suites plus `lua_mission_suites`, plus the 41st conditional CTest `final_stand_host_equipment_roster` when `-DLSS_FINAL_STAND_ROSTER_DIR` is supplied), discovers the Python packaging tests, runs the Lua 5.1 mission fixtures and checks Python sources with Ruff. For feature development, select individual CTests or a script area. [Runner commands](OFFLINE_TESTS.md) · [Test pyramid and player scenarios](../../tests/README.md)

<details>
<summary>Run an individual CTest target from an existing standalone build</summary>

```powershell
cmake --build out/offline-check --target lss_native_ui_stub_page_search_test
ctest --test-dir out/offline-check -R '^native_ui_stub_page_search$' --output-on-failure
```

Persistence tests receive a caller-owned fixture root under the build tree and retain fresh child directories for inspection.

</details>

Use Ruff (Python across `scripts/`, `packaging/`, and `tests/`) and Cppcheck (32-bit Windows C++17 over the configured compile database, parallelized with `-j/--jobs`). Python-only lint requires no game inputs; full native lint (`lssfs-lint` or `lss-lint`) checks every translation unit compile context.

<details>
<summary>Commands for Python lint, LSSFS lint, and full LSS lint</summary>

Python-only checks (no game inputs required):

```powershell
python -B scripts/lint.py --python-only
python -B tests/packaging/test_lint_modes.py
```

Final Stand Cppcheck + Ruff (`mingw-x86-lssfs`):

```powershell
cmake --build --preset mingw-x86-lssfs --target lssfs-lint
```

Combined LSS native lint (`mingw-x86`):

```powershell
$Build = Join-Path (Get-Location).Path 'out/build/mingw-x86-lint'
$RosterDir = Join-Path $Generated 'lss-roster'
$Art = '<path-to-wargear_ordinal_art_table.jsonl>'
$Cell = '<path-to-wargear_ordinal_cell_table.jsonl>'
$FixtureRoot = Join-Path (Get-Location).Path 'out/native-lint-fixtures'
New-Item -ItemType Directory -Path $FixtureRoot -Force | Out-Null
cmake --preset mingw-x86 -B $Build "-DLSS_GAME_PROFILE_DIR=$Generated/game_state" `
  "-DLSS_LOADOUT_HEADER_DIR=$Generated/mission_loadout" "-DLSS_ROSTER_DIR=$RosterDir" `
  "-DLSS_COMPANION_ART_TABLE=$Art" "-DLSS_COMPANION_CELL_TABLE=$Cell" `
  "-DLSS_TEST_FIXTURE_ROOT=$FixtureRoot" -DBUILD_TESTING=ON -DLSS_ENABLE_NATIVE_LINT_CONTEXT=ON
if ($LASTEXITCODE -ne 0) { throw 'Lint context configure failed.' }
cmake --build $Build --target lss-native-lint-context
if ($LASTEXITCODE -ne 0) { throw 'Lint context build failed.' }
cmake --build $Build --target lss-lint
```

</details>

## Clean Source Archive

Export a clean source ZIP into `out/` using `git archive`:

```powershell
New-Item -ItemType Directory -Force out | Out-Null
git archive --format=zip --output=out/LSS-and-LSSFS-source.zip HEAD
```

*Build verification is distinct from runtime acceptance and distribution rights; see [Provenance](../legal/PROVENANCE.md).*
