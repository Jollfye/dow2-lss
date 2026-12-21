# Local generation of required native build inputs

This packet generates native build headers from a user's own, hash-pinned `DOW2.exe` and extracted `attribmegabinary.rb2`. It requires Python 3.10 or newer and uses only the Python standard library. No extractor, game executable, archive or generated blueprint table is included.

The portable source closure is exactly:

- `src/generate_inputs.py`
- `src/original_slices.py`
- `templates/game_state_profile.h.in`
- `templates/configured_receiver.scar.in`
- `metadata/compatibility.json`

Keep these paths together with their relative layout. Generated files are local game-derived results; the packet does not grant redistribution rights.

## Inputs and documented extraction

In the product checkout, the [game input recipe](../../docs/developer/ASSET_PREPARATION.md) provides the verified RB2 directly from the owned archive. Supply that file with `--rb2`.

The active member is `simulation\attrib\attribmegabinary.rb2` inside the installed game's `GameAssets\Archives\GameAttrib.sga`. The version used here has archive SHA-256 `9A157B45D7F844E7B91FDDDA5D258D453740AC97FE95F4BD6F09FE45908AB0FF`; the generator independently requires RB2 SHA-256 `BB5BA359FB1DAE7AF9708F8851C767CC3FD8AE5132A52145F413303FFE6964B5` and 48,143,657 bytes. It requires `DOW2.exe` SHA-256 `4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E` and 19,698,600 bytes. Unknown builds are refused.

The documented extraction uses an externally supplied DoW2 ToolBox `Archive.exe`; that executable is not included here. Its recorded version's SHA-256 is `45408C4D72E344226A40D2308CD432E51886A0178E3CB4906D91389407AA29E7`. Supply a legitimately obtained compatible extractor yourself; its availability and redistribution rights are separate questions. Choose a staging directory inside your project checkout, separate from the game installation:

```powershell
$GameDir = '<installed-game-directory>'
$ArchiveExe = '<path-to-external-ToolBox-Archive.exe>'
$PacketDir = Join-Path (Get-Location).Path 'scripts/game_inputs'
$BuildDir = Join-Path (Get-Location).Path 'out/generated-inputs'
$ExtractDir = Join-Path $BuildDir 'extract'
New-Item -ItemType Directory -Force -Path $ExtractDir | Out-Null
& $ArchiveExe -e $ExtractDir -a (Join-Path $GameDir 'GameAssets\Archives\GameAttrib.sga') -q
python -B (Join-Path $PacketDir 'src/generate_inputs.py') game_state --exe (Join-Path $GameDir 'DOW2.exe') --out-dir (Join-Path $BuildDir 'game_state')
python -B (Join-Path $PacketDir 'src/generate_inputs.py') mission_loadout --rb2 (Join-Path $ExtractDir 'simulation\attrib\attribmegabinary.rb2') --out-dir (Join-Path $BuildDir 'mission_loadout')
```

Run these commands from the public source root. Alternatively supply an already extracted RB2 with `--rb2`. The generator reads its input files and refuses to overwrite them; always choose an output directory outside the game installation. Existing output files are accepted only if their contents already equal the generated result; conflicting outputs are refused.

## What is generated

`game_state/build_profile.h` is the native hook profile. Its template declares the `validate_entry` site descriptor (17 stolen bytes) and the 22-byte caller wrapper signature. After verifying the complete EXE hash and PE identity, the generator resolves both ranges through the file-backed `.text` section and fills the placeholders. The generator and CMake use the same output hashes from [compatibility.json](metadata/compatibility.json).

`game_state/last_stand_hero_editor_windows.h` supplies the code windows for native hero selection, equipment previews and army paint. The verified executable supplies all 1,500 bytes across 22 windows. The compatibility metadata and CMake pin the generated header. Use a fresh game_state output directory when updating to a source revision with a different header pin.

`game_state/last_stand_results_windows.h` supplies 17 engine code windows for the local results screen and progression checks in both LSS and LSSFS. The same game_state command produces it from the verified executable.

`game_state/last_stand_preview_windows.h` supplies the 39 executable windows used to check the hero and inventory preview paths and army paint adapters. The same game_state command derives all 615 bytes from the verified executable.

`mission_loadout/configured_loadout_scar.h` is generated from the receiver template and the bridge table reconstructed from the player's supported RB2. The recipe checks the bridge and receiver hashes in [compatibility.json](metadata/compatibility.json).

The mission receiver resolves 248 ordinary wargear entries and three additional Elite tokens for each of the eight stock heroes. A local host can equip the tokens earned by that hero in the original career. Companion equipment uses the ordinary entries. Generate into a fresh mission loadout directory when the receiver hash changes.

`metadata/compatibility.json` contains compatibility metadata, hash/format pins, and the mapped catalogue bitmap. The receipt records the actual supplied input hash.

The packet contains parser and renderer slices and a receiver template. No game archive, extracted game file or art table is included. Review the origin and distribution basis of included or generated material separately; see [provenance](../../docs/legal/PROVENANCE.md).
