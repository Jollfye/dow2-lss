# Local Last Stand UI Archive Producer

> Back to [Packaging Hub](../README.md) · Next: [Launcher Packages](../../docs/developer/LAUNCHER_PACKAGE.md)

`ui_archive.py` packages the hero, matchmaking, party and inventory movies in `LSS.sga`. The `lssfs-local` variant also includes ranged decorators, ability button textures, the Sister and Magos debrief portraits, and arena resources in `LSSFS.sga`. Its expected size and SHA-256 are recorded under `local_addon_archive` in the [mount profile](../config/final_stand_mount_profile.json).

## LSS (`LSS.sga`)

Derive inputs with [HERO](HERO_MOVIE.md), [matchmaking](MATCHMAKING_MOVIE.md), [party](PARTY_MOVIE.md), and [inventory](INVENTORY_MOVIE.md) first, supply DoW2ToolBox `Archive.exe` (`640,384` B, `45408C4D72E344226A40D2308CD432E51886A0178E3CB4906D91389407AA29E7`), and output into an unused direct child of `out/`.

```powershell
python -B packaging/movies/ui_archive.py `
  --hero '<path-to-hero.gfx>' `
  --matchmaking '<path-to-matchmaking.gfx>' `
  --party '<path-to-party.gfx>' `
  --inventory '<path-to-inventory.gfx>' `
  --archiver '<path-to-Archive.exe>' `
  --output-dir out/ui-archive-local-1
```

<details>
<summary>Pinned LSS member hashes, clock normalization (`0xC0`), and SGA5 integrity checks</summary>

| Argument | Archive Path | Bytes | SHA-256 |
| --- | --- | ---: | --- |
| `--hero` | `ui/movies/front_end/last_stand_hero_selection_panel.gfx` | 152,440 | `4B96674640A8282BB8F6C119C4D6711BFE409DA979398A3AD24030825007A488` |
| `--matchmaking` | `ui/movies/front_end/last_stand_matchmaking.gfx` | 182,330 | `42DE0B45568BADF6128C0453A529C3B0F4115E5FB758D87669F87D042443C3F1` |
| `--party` | `ui/movies/front_end/last_stand_party_panel.gfx` | 83,683 | `8A772186B6D336700D9996B0162D440F78672C19619F5B9E179B2D11123B2EEB` |
| `--inventory` | `ui/movies/bridge/last_stand_inventory.gfx` | 159,525 | `89BD9BE94EB304EA4CC52960D8F7DACEDD132453EF1EBAEFAC8F0CC5A65C8D26` |

1. Copies verified inputs into isolated staging with mtime `1300000000` and invokes `Archive.exe` using `DATA`/`Stream` (flag `256` for `.gfx` and most assets; `BUFFER_COMPRESSED_EXTENSIONS = frozenset({"hkanim", "hkx"})` uses `CompressionType="Buffer"`, flag `512`, for Havok animation files).
2. Parses the SGA5 index, inflates every zlib stream, and verifies byte count, CRC, SHA-256, and re-checks inputs/tool after running.
3. Sets only the 4 header clock bytes at offset `0xC0` to `F7 91 E2 6A`, repeats full SGA5 verification, and refuses unless the final archive matches `138,718` B / `10D3DE62...`. Supplying prebuilt movies does not record source provenance without their producer receipts.

</details>

## Final Stand add-on

Prepare the [Final Stand inputs, roster and mission overlay header](../../docs/developer/BUILD.md#step-3-prepare-final-stand-headers-and-build-lssfs-runtime) and the matchmaking/HERO movies from the [standalone LSS movie recipe](../../docs/developer/ASSET_PREPARATION.md#produce-the-ui-archive), then build `LSSFS.sga` verified against [the mount profile](../config/final_stand_mount_profile.json) and pass it into the [launcher resource command](../../docs/developer/LAUNCHER_PACKAGE.md#lssfs).

<details>
<summary>PowerShell commands for `--variant lssfs-local` (full add-on archive) and `--variant lssfs` (lobby dev)</summary>

```powershell
$FsGame = '<installed-Final-Stand-game-directory>'
$FsPaks = '<Final-Stand-launcher-cache>/finalstand-release-main/paks'
$FsInputs = 'out/lssfs-inputs-local-1'
$Roster = 'out/lssfs-roster-local-1/last_stand_roster.json'
$LssMatchmaking = '<built-standalone-last_stand_matchmaking.gfx>'
$LevelSkin = '<built-standalone-hero-selection.gfx>'
$FfdecDir = '<path-to-FFDec-directory>'
$JdkDir = '<path-to-JDK-directory>'
$Archiver = '<path-to-Archive.exe>'

python -B packaging/final_stand/final_stand_lobby.py `
  --donor (Join-Path $FsInputs 'last_stand_matchmaking.gfx') `
  --party-donor (Join-Path $FsInputs 'last_stand_party_panel.gfx') `
  --lss-matchmaking $LssMatchmaking --output-dir out/lssfs-lobby-local-1
if ($LASTEXITCODE -ne 0) { throw 'Final Stand lobby generation failed.' }
python -B packaging/final_stand/final_stand_hero.py `
  --donor (Join-Path $FsInputs 'last_stand_hero_selection_panel.gfx') `
  --level-skin $LevelSkin --roster $Roster --ffdec-dir $FfdecDir --jdk-dir $JdkDir `
  --output-dir out/lssfs-hero-local-1
if ($LASTEXITCODE -ne 0) { throw 'Final Stand hero generation failed.' }
python -B packaging/movies/party_movie.py --variant lssfs `
  --donor (Join-Path $FsInputs 'last_stand_party_panel.gfx') --output-dir out/lssfs-party-local-1
if ($LASTEXITCODE -ne 0) { throw 'Final Stand party generation failed.' }
python -B packaging/movies/inventory_movie.py --variant lssfs-local `
  --donor (Join-Path $FsInputs 'last_stand_inventory.gfx') --ffdec-dir $FfdecDir --jdk-dir $JdkDir `
  --output-dir out/lssfs-inventory-local-1
if ($LASTEXITCODE -ne 0) { throw 'Final Stand inventory generation failed.' }
python -B packaging/movies/ui_archive.py --variant lssfs-local `
  --hero out/lssfs-hero-local-1/last_stand_hero_selection_panel.gfx `
  --matchmaking out/lssfs-lobby-local-1/last_stand_matchmaking.gfx `
  --party out/lssfs-party-local-1/last_stand_party_panel.gfx `
  --inventory out/lssfs-inventory-local-1/last_stand_inventory.gfx `
  --archive-dir (Join-Path $FsGame 'GameAssets/Archives') --scenario-paks $FsPaks `
  --archiver $Archiver --output-dir out/lssfs-local-archive-1
if ($LASTEXITCODE -ne 0) { throw 'Final Stand archive generation failed.' }
```

The full `lssfs-local` archive (`32,488,770` B, `DATA` TOC only — zero `ATTRIB` TOC / zero `.rbf` overrides) assembles:
- **Ranged decorators & ability icons** (`final_stand_decorators.py`, `final_stand_ability_icons.py`): reads `000_data.sga`, `003_data.sga`, and `005_data.sga` from `--archive-dir`, adding the Nanoscarab Repairs icon and missing hover/pressed/toggled textures in Necron/Ork `icon_squads` and `icon_wargear` plus Tyranid `icon_squads`.
- **Debrief portraits** (`final_stand_debrief_portraits.py`): reads `finalstand/Archives/finalstand_data.sga` (or `--fs-data-archive` if stored separately) to crop the Sister and Magos debrief portraits.
- **Nightbringer summon & protector assets** (`read_summon_assets` in `final_stand_nightbringer.py`): emits `DATA`-only assets — `nightbringer.motiontree` (`sfx_idle` audio) and 9 summon `.dds` portraits/tabs (`fs_nightbringer`, `tau_kroot`, `necron_immortal`, `necron_warrior`) — with zero `.rbf` attribute overrides so stock Final Stand `dataCRC` / `GetSyncToken` parity is preserved. After `PropertyBagGroupManager::LoadAll()` finishes, `LSSFS.dll` patches both `final_stand_summon_portraits.cpp` (the 4 `SquadUIExt::icon_name` summon portraits plus 3 Eldar Ranger `SquadUIExt::decorator_name` strings set to `"eld_ranger"`) and `final_stand_wargear_icons.cpp` (7 broken/empty Necron `Wargear` `+0x25C` icon paths, including `Monolithic Diadem`, pointing to stock `005_data.sga` / `content_data.sga` textures) in memory, keeping FS's native Nightbringer entity, model, and animations.
- **Local arena `.pak` scenarios** (`final_stand_scenarios.py`): reads downloaded arena `.pak` files from `--scenario-paks`. Mission Lua stays outside the `.sga` in `final_stand_mission_lua.generated.h`.

For both `local_addon_archive` (`32,488,770` B) and the `147,228`-byte lobby-only development archive (`--variant lssfs`, omitting `--archive-dir`, `--fs-data-archive`, and `--scenario-paks`), `final_stand_package.py` emits the single unified `[data:common]`-only descriptor via `generate_descriptor.py` (`transform_lssfs_direct`), prepending `folder.01 = LSSFS\Data` (isolated native Final Stand map staging) and `archive.01 = LSSFS\Archives\LSSFS.sga` while leaving `[attrib:common]` byte-identical to stock `finalstand.module`.

</details>
