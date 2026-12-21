# Optional native-scroll closure input

This packet reconstructs one native Options scroll closure from caller-supplied
inputs. It is a resource recipe, not a playable package.

## Inputs

- Windows and Python 3.10 or newer.
- A caller-owned, extracted `options_form.gfx`, 80,864 bytes, SHA-256 `64DF9D4458FE03ED8C7305CF404CEC733384DA6FA42F91D49D617F836B01129E`. Its recorded source is the member `ui/movies/front_end/options_form.gfx` in `GameAssets/Archives/002_data.sga`. This recipe does not read or extract an archive.
- The separately derived matchmaking base, 123,350 bytes, SHA-256 `5539F4987EF5203BD4296E62FF10F8B1A54D2518CCF4966B305C132C833F9EBC`, used for the character-ID collision check. This game-derived intermediate is a prerequisite, not a pristine input; its complete derivation is still open.
- Separately supplied FFDec 26.3.0 and JDK 21.0.12.1+1. `metadata/toolpins.json` identifies 39 FFDec JARs and six JDK core files, and requires four specified classpath entries to be absent. These checks are not a complete JDK or operating-system fingerprint. The tools and game material are not bundled.

From the public source root, supply your own paths and an unused output name:

~~~powershell
$Donor = '<path-to-owned-options-form.gfx>'
$Base = '<path-to-separately-derived-matchmaking-base.gfx>'
$FFDec = '<path-to-FFDec-directory>'
$Jdk = '<path-to-JDK-directory>'
python -B scripts/ui_scroll_inputs/source/rebuild_scroll_closure.py --donor $Donor --base $Base --ffdec-dir $FFDec --jdk-dir $Jdk --output-name 'local-run-1'
~~~

The output name must be new and contain only letters, digits, underscores or hyphens. Outputs and logs are generated under `scripts/ui_scroll_inputs/outputs/<output-name>/` and ignored by Git. The XML, SWF, closure, temporary files and logs are game-derived or local artifacts; keep them local. The program checks input and selected-tool hashes, required absent entries, selection, remapping, collisions and output hashes. It invokes the FFDec command line headlessly and configures an in-memory Java preferences provider. Java temporary, home, AppData and JNA paths are directed beneath the output. No JVM crash was induced or whole-filesystem trace performed; the separate javac process does not receive the Java error-file option.

## Scope

The pinned matchmaking base is itself a separately derived game input; the
packet does not establish a complete pristine-input reconstruction. The tool
checks selected files rather than a whole machine. Output, donor and metadata
include game-derived content; local generation does not establish distribution
rights or remote-client compatibility.
