# Resource Preparation Recipe

Use these steps from the repository root to extract supported owned game donors and derive the **LSS** UI archive (`LSS.sga`), companion art/cell tables, and locale catalogs required by [Native Build](BUILD.md) and [Launcher Packages](LAUNCHER_PACKAGE.md). For overview, pins, and individual producer contracts, see the [Packaging & Assets Hub](../../packaging/README.md).

## Inputs and Tools

- Windows, Python 3.10+, CMake 3.21+, Ninja, i686 MinGW-w64 GCC + matching `objdump`.
- Separately supplied **FFDec 26.3.0**, **JDK 21.0.12.1+1** (checked against [`toolpins.json`](../../scripts/ui_scroll_inputs/metadata/toolpins.json)), and **DoW2ToolBox `Archive.exe`** (`640,384` B, SHA-256 `45408C4D72E344226A40D2308CD432E51886A0178E3CB4906D91389407AA29E7`).
- **Node.js** is required only if running the Scaleform asset tests in `tests/assets/` (`hero_editor_lifecycle_fixture.js`).
- Every output directory passed to `packaging/` scripts must be an unused direct child of `out/`.

<details>
<summary>Required Retribution donor files & PowerShell input extraction (`game_inputs.py`)</summary>

| Input | Bytes | SHA-256 / Producer |
| --- | ---: | --- |
| `DOW2.exe` | 19,698,600 | `4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E` ([native inputs](../../scripts/game_inputs/README.md)) |
| `attribmegabinary.rb2` | 48,143,657 | `BB5BA359FB1DAE7AF9708F8851C767CC3FD8AE5132A52145F413303FFE6964B5` ([native inputs](../../scripts/game_inputs/README.md)) |
| Original `DOW2.module` | 7,584 | `3E7A1A06877D35902257E88928A48F1172F945AD8B7AB1DE567459CA9BA6B1B0` ([descriptor producer](../../packaging/generate_descriptor.py)) |
| Original HERO movie | 95,958 | `40F5FD270B47C800A999664EB8D6C00BE94779D983107394EF5A0248CEEF09A1` ([HERO](../../packaging/docs/HERO_MOVIE.md)) |
| Original party movie | 63,496 | `74648B49CCB2F3FE490FEC0B10BAC5F8A05C177F0318FB11D4191FB25103D6C8` ([party](../../packaging/docs/PARTY_MOVIE.md)) |
| Original matchmaking movie | 74,456 | `9C15C4FD1F84343888E13298A63FE7FEFA8DFFD254750E298D4DA4057109D244` ([matchmaking](../../packaging/docs/MATCHMAKING_MOVIE.md)) |
| Original options-form movie | 80,864 | `64DF9D4458FE03ED8C7305CF404CEC733384DA6FA42F91D49D617F836B01129E` ([matchmaking](../../packaging/docs/MATCHMAKING_MOVIE.md)) |
| Original inventory movie | 134,694 | `0360BF2EC381F5901C467DEC68C6E69EC99E8A24A0F9DDCC9E37809B1D33EB51` ([inventory](../../packaging/docs/INVENTORY_MOVIE.md)) |
| `fieldnames.flb` | 52,648 | `FC835BA8B442B2BA4F152EDEF7A45C918A09C0D5FEB4A52BF00EA5D5F17279FD` ([cell table](../../packaging/docs/CELL_TABLE.md)) |
| `heroes.scar` | 27,670 | `12F9E159BB40304309D63D16D51AAFD33396096E93ECEFEB81C7545D9D6FBF23` ([cell table](../../packaging/docs/CELL_TABLE.md)) |

[Companion Art Producer](../../packaging/docs/ART_TABLE.md) also reads `000_data.sga` through `005_data.sga` indices in `GameAssets/Archives`.

```powershell
$GameDir = '<absolute path to the owned game directory>'
$FfdecDir = '<absolute path to FFDec directory>'
$JdkDir = '<absolute path to JDK directory>'
$Archiver = '<absolute path to Archive.exe>'
$Tag = 'recipe-01'
$Out = Join-Path (Get-Location).Path 'out'
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Inputs = Join-Path $Out "${Tag}-inputs"
python -B packaging/game_inputs.py --game-root $GameDir --output-dir $Inputs
if ($LASTEXITCODE -ne 0) { throw 'Game input preparation failed.' }
$RB2 = Join-Path $Inputs 'attribmegabinary.rb2'
$HeroDonor = Join-Path $Inputs 'last_stand_hero_selection_panel.gfx'
$PartyDonor = Join-Path $Inputs 'last_stand_party_panel.gfx'
$MatchDonor = Join-Path $Inputs 'last_stand_matchmaking.gfx'
$OptionsDonor = Join-Path $Inputs 'options_form.gfx'
$InventoryDonor = Join-Path $Inputs 'last_stand_inventory.gfx'
$Fieldnames = Join-Path $Inputs 'fieldnames.flb'
$Heroes = Join-Path $Inputs 'heroes.scar'
$GameArchives = Join-Path $GameDir 'GameAssets/Archives'
$RosterOut = Join-Path $Out "${Tag}-roster"
$HeroOut = Join-Path $Out "${Tag}-hero"
$PartyOut = Join-Path $Out "${Tag}-party"
$MatchOut = Join-Path $Out "${Tag}-match"
$InventoryOut = Join-Path $Out "${Tag}-inventory"
$UiOut = Join-Path $Out "${Tag}-ui-archive"
$ArtOut = Join-Path $Out "${Tag}-art"
$CellOut = Join-Path $Out "${Tag}-cell"
```

</details>

## Produce the UI archive

Run `tables/last_stand_roster.py` and `movies/matchmaking_movie.py` **first** because `movies/hero_movie.py` requires `--roster` (`last_stand_roster.json`) and `--level-donor` (`last_stand_matchmaking.gfx`) for the compact level dropdown skin. Each step writes an isolated receipt and validates pins strictly before emitting output (see [Game Input Profile](../../packaging/game_input_profile.py) and individual [packaging docs](../../packaging/README.md)).

<details>
<summary>PowerShell commands to build the LSS roster, all 4 UI movies, and LSS.sga</summary>

```powershell
python -B packaging/tables/last_stand_roster.py --attrib $RB2 --fieldnames $Fieldnames --output-dir $RosterOut
if ($LASTEXITCODE -ne 0) { throw 'Retribution roster generation failed.' }
$RosterJson = Join-Path $RosterOut 'last_stand_roster.json'
python -B packaging/movies/matchmaking_movie.py --donor $MatchDonor --hero-donor $HeroDonor --options-donor $OptionsDonor --ffdec-dir $FfdecDir --jdk-dir $JdkDir --output-dir $MatchOut
if ($LASTEXITCODE -ne 0) { throw 'Matchmaking movie generation failed.' }
$MatchMovie = Join-Path $MatchOut 'last_stand_matchmaking.gfx'
python -B packaging/movies/hero_movie.py --donor $HeroDonor --level-donor $MatchMovie --roster $RosterJson --ffdec-dir $FfdecDir --jdk-dir $JdkDir --output-dir $HeroOut
if ($LASTEXITCODE -ne 0) { throw 'HERO movie generation failed.' }
python -B packaging/movies/party_movie.py --donor $PartyDonor --output-dir $PartyOut
if ($LASTEXITCODE -ne 0) { throw 'Party movie generation failed.' }
python -B packaging/movies/inventory_movie.py --donor $InventoryDonor --ffdec-dir $FfdecDir --jdk-dir $JdkDir --output-dir $InventoryOut
if ($LASTEXITCODE -ne 0) { throw 'Inventory movie generation failed.' }
python -B packaging/movies/ui_archive.py --hero (Join-Path $HeroOut 'last_stand_hero_selection_panel.gfx') --party (Join-Path $PartyOut 'last_stand_party_panel.gfx') --matchmaking $MatchMovie --inventory (Join-Path $InventoryOut 'last_stand_inventory.gfx') --archiver $Archiver --output-dir $UiOut
if ($LASTEXITCODE -ne 0) { throw 'UI archive generation failed.' }
$UiArchive = Join-Path $UiOut 'LSS.sga'
```

</details>

## LSSFS Asset Preparation (`LSSFS.sga` & Native Headers)

After producing `$MatchMovie` and `(Join-Path $HeroOut 'last_stand_hero_selection_panel.gfx')` above (which supply the shared compact dropdown/level skin), extract Final Stand donors and build the five C++ headers plus the `32.5` MB `lssfs-local` player archive (`LSSFS.sga`). See [UI Archive Recipe](../../packaging/docs/UI_ARCHIVE.md#final-stand-add-on) for `--variant lssfs` (lobby-only dev mode).

<details>
<summary>PowerShell commands for Final Stand headers, movies, and LSSFS.sga (`lssfs-local`)</summary>

```powershell
$FsGame = '<installed-Final-Stand-game-directory>'
$FsPaks = '<Final-Stand-launcher-cache>/finalstand-release-main/paks'
$FsInputs = Join-Path $Out "${Tag}-fs-inputs"
$FsRoster = Join-Path $Out "${Tag}-fs-roster"
python -B packaging/game_inputs.py --variant lssfs --game-root $FsGame --output-dir $FsInputs
if ($LASTEXITCODE -ne 0) { throw 'Final Stand input preparation failed.' }

python -B packaging/final_stand/final_stand_roster.py `
  --tuning (Join-Path $FsInputs 'tuning_info.rbf') --fieldnames (Join-Path $FsInputs 'fieldnames.flb') `
  --random-donor (Join-Path $FsInputs 'heroes.scar') --attribute-archive "$FsGame/finalstand/Archives/finalstand_attrib.sga" `
  --output-dir $FsRoster
if ($LASTEXITCODE -ne 0) { throw 'Final Stand roster generation failed.' }

python -B packaging/final_stand/final_stand_mission.py `
  --data-archive "$FsGame/finalstand/Archives/finalstand_data.sga" `
  --attribute-archive "$FsGame/finalstand/Archives/finalstand_attrib.sga" `
  --emit-header (Join-Path $FsRoster 'final_stand_mission_lua.generated.h')
if ($LASTEXITCODE -ne 0) { throw 'Final Stand mission overlay generation failed.' }

python -B packaging/final_stand/final_stand_lobby.py `
  --donor (Join-Path $FsInputs 'last_stand_matchmaking.gfx') `
  --party-donor (Join-Path $FsInputs 'last_stand_party_panel.gfx') `
  --lss-matchmaking $MatchMovie --output-dir (Join-Path $Out "${Tag}-fs-lobby")
if ($LASTEXITCODE -ne 0) { throw 'Final Stand lobby movie generation failed.' }

python -B packaging/final_stand/final_stand_hero.py `
  --donor (Join-Path $FsInputs 'last_stand_hero_selection_panel.gfx') `
  --level-skin (Join-Path $HeroOut 'last_stand_hero_selection_panel.gfx') `
  --roster (Join-Path $FsRoster 'last_stand_roster.json') `
  --ffdec-dir $FfdecDir --jdk-dir $JdkDir --output-dir (Join-Path $Out "${Tag}-fs-hero")
if ($LASTEXITCODE -ne 0) { throw 'Final Stand hero movie generation failed.' }

python -B packaging/movies/party_movie.py --variant lssfs `
  --donor (Join-Path $FsInputs 'last_stand_party_panel.gfx') --output-dir (Join-Path $Out "${Tag}-fs-party")
if ($LASTEXITCODE -ne 0) { throw 'Final Stand party movie generation failed.' }

python -B packaging/movies/inventory_movie.py --variant lssfs-local `
  --donor (Join-Path $FsInputs 'last_stand_inventory.gfx') `
  --ffdec-dir $FfdecDir --jdk-dir $JdkDir --output-dir (Join-Path $Out "${Tag}-fs-inventory")
if ($LASTEXITCODE -ne 0) { throw 'Final Stand inventory movie generation failed.' }

python -B packaging/movies/ui_archive.py --variant lssfs-local `
  --hero (Join-Path $Out "${Tag}-fs-hero/last_stand_hero_selection_panel.gfx") `
  --matchmaking (Join-Path $Out "${Tag}-fs-lobby/last_stand_matchmaking.gfx") `
  --party (Join-Path $Out "${Tag}-fs-party/last_stand_party_panel.gfx") `
  --inventory (Join-Path $Out "${Tag}-fs-inventory/last_stand_inventory.gfx") `
  --archive-dir (Join-Path $FsGame 'GameAssets/Archives') --scenario-paks $FsPaks `
  --archiver $Archiver --output-dir (Join-Path $Out "${Tag}-fs-ui-archive")
if ($LASTEXITCODE -ne 0) { throw 'Final Stand UI archive generation failed.' }
```

</details>

## Generate the Art and Cell Tables

Derive `wargear_ordinal_art_table.jsonl` from `attribmegabinary.rb2`, `fieldnames.flb`, and owned `.sga` indices, then generate `wargear_ordinal_cell_table.jsonl` validated against `companion_loadout_display.cpp`.

<details>
<summary>PowerShell commands for companion_art_from_game.py and cell_table.py</summary>

```powershell
python -B packaging/tables/companion_art_from_game.py --rb2 $RB2 --fieldnames $Fieldnames --archive-dir $GameArchives --output-dir $ArtOut
if ($LASTEXITCODE -ne 0) { throw 'Art table generation failed.' }
$Art = Join-Path $ArtOut 'wargear_ordinal_art_table.jsonl'

python -B packaging/tables/cell_table.py --art $Art --rb2 $RB2 --fieldnames $Fieldnames --heroes $Heroes --reader src/adapters/dow2/ui/lobby/party/companion_loadout_display.cpp --output-dir $CellOut
if ($LASTEXITCODE -ne 0) { throw 'Cell table generation failed.' }
$Cell = Join-Path $CellOut 'wargear_ordinal_cell_table.jsonl'
```

</details>

## Locale Catalogs & Package Assembly

- Ten `LSS.ucs` catalogs are generated from `assets/shared/localization/` via `scripts/lss_locale_catalogs.py` (IDs and UCS encoding verified by `tests/packaging/locale_catalogs_test.py`).
- Pass `$Art`, `$Cell`, and `$RosterOut` into [Step 2: Build LSS Runtime and Package](BUILD.md#step-2-build-lss-runtime-and-package), then pass `$UiArchive` and `LSS.dll` into [Launcher Packages](LAUNCHER_PACKAGE.md#lss). Keep local producer receipts with your build artifacts; do not commit extracted game material.
