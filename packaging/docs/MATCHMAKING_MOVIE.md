# Local Matchmaking Movie Producer

> Back to [Packaging Hub](../README.md) · Next: [HERO Movie](HERO_MOVIE.md) and [UI Archive](UI_ARCHIVE.md)

`matchmaking_movie.py` derives the **LSS** matchmaking movie (`182,330` bytes, SHA-256 `42DE0B45568BADF6128C0453A529C3B0F4115E5FB758D87669F87D042443C3F1`) through the precompact, scroll, compact, four-choice `OPEN`, Start-availability, and Share button (`lobby_copy_link_button.py`) stages in a single pass. `final_stand_lobby.py` derives the **LSSFS** matchmaking movie (`223,061` bytes, SHA-256 `2CCBD45228024267043726B526049A15F5DB28E7E429F1CE2849618B8887CF68`) using the built standalone movie's controls.

<details>
<summary>LSS inputs, transform stages, intermediate pins, and PowerShell invocation</summary>

Supply Windows, Python 3.10+, FFDec 26.3.0 & JDK 21.0.12.1+1 (pinned in [`toolpins.json`](../../scripts/ui_scroll_inputs/metadata/toolpins.json)), and original extracted game members:

| Argument | Member and Required Pin |
| --- | --- |
| `--donor` | `000_data.sga` (`ui/movies/front_end/last_stand_matchmaking.gfx`): `74,456` B / `9C15C4FD1F84343888E13298A63FE7FEFA8DFFD254750E298D4DA4057109D244` |
| `--hero-donor` | `005_data.sga` (`ui/movies/front_end/last_stand_hero_selection_panel.gfx`): `95,958` B / `40F5FD270B47C800A999664EB8D6C00BE94779D983107394EF5A0248CEEF09A1` |
| `--options-donor` | `002_data.sga` (`ui/movies/front_end/options_form.gfx`): `80,864` B / `64DF9D4458FE03ED8C7305CF404CEC733384DA6FA42F91D49D617F836B01129E` |

From `public/`, write into a fresh direct child of `out/`:

```powershell
python -B packaging/movies/matchmaking_movie.py `
  --donor '<owned-original-matchmaking.gfx>' `
  --hero-donor '<owned-original-005-hero.gfx>' `
  --options-donor '<owned-original-002-options-form.gfx>' `
  --ffdec-dir '<FFDec-directory>' --jdk-dir '<JDK-directory>' `
  --output-dir out/final-match-local-1
```

Checked stage pins & invariants:
- **Precompact:** `131,744` B / `E31271D8D160ACC8682B84BE40A719C6A2C83C9EFF8585D1995B23DD28EB57D0`; checks `Receive_GetTooltipInfo`, root actions, and byte-exact preimage inverse. Hero arrows/buttons are extracted and remapped in memory without bundling raw assets.
- **Scroll & Compact (`options_form` XML roundtrip):** `138,556` B / `C05C2C4EBDAC9D55D16F4AB71F8EA195068E26AD1D5306BA81EC522FC3BB4E15`; verified closure `6,588` B, exact inverses, and collision refusal.
- **Four-choice OPEN + Start & Share button (`lobby_copy_link_button.py`):** Final output `182,330` B / `42DE0B45...`; adds `OPEN` slot arrow ordering, level visibility rules, AI-composition Start gating, Guest read-only mirroring, Row 3 `ai2kinddropdown` Y alignment (`ty=5746 -> 5655`), and the in-lobby native-housed Share (`<`) button artwork and AVM1 state/tooltip handlers with parallel-cut emerald copied checkmark across 10 locales (`LSS` `$65001023..$65001026`). Any mismatch fails closed rather than re-pinning. Derived files stay local and are distinct from runtime game acceptance.

</details>

## Final Stand lobby controls

`final_stand_lobby.py` consumes original `last_stand_matchmaking.gfx` (`117,792` B / `F44CAAA013EAFE3CD49C7F11FD9F92F0D2108AF45E0E31E95345DA9FFE19E229`) and `last_stand_party_panel.gfx` (`65,609` B / `7BE547ADA54C204C88F012EEC484BDAA4497E497492B86F5C161ACF5F5F08630`) from Final Stand's `finalstand_data.sga`, plus the locally built standalone `last_stand_matchmaking.gfx` (`--lss-matchmaking`). The verified output (`FS_MATCHMAKING_OUTPUT`) is `223,061` bytes with SHA-256 `2CCBD45228024267043726B526049A15F5DB28E7E429F1CE2849618B8887CF68`.

```powershell
python -B packaging/final_stand/final_stand_lobby.py `
  --donor '<owned-final-stand-matchmaking.gfx>' `
  --party-donor '<owned-final-stand-party.gfx>' `
  --lss-matchmaking '<built-standalone-last_stand_matchmaking.gfx>' `
  --output-dir out/lssfs-lobby-local-1
```

<details>
<summary>Final Stand lobby controls & callback summary</summary>

- Places the mode dropdown (`FINAL STAND`, `SOLO`, `AI`) beneath the terminal map preview using the Final Stand dropdown skin, preserving native matchmaking captions/handlers when `FINAL STAND` is active.
- Shows `"Choose a map, then press Start to play locally."` in `SOLO` and `AI`, drives Start availability from native map selection, routes local Start (`SOLO` / `AI`) through `OnLssFsStartLocalMatch` while leaving `FINAL STAND` Start untouched, and emits `OnLssFsNativeMapSelected` from `Receive_SetDropDownSelection` strictly when `dropDownIndex == 0` so `LSSFS.dll` stages native Final Stand `.pak` arenas synchronously into isolated `LSSFS\Data`.
- Places scrollable companion level selectors (`1..20`) beneath occupied party cards when enabled by the native runtime.
- Injects Share (`<`) invite link buttons via `lobby_copy_link_button.py` across `AI` (`OPEN`) and `FINAL STAND` open invite slots (localized via `LSSFS` `$65002025..$65002028`), and remaps stock Final Stand 0.81 duplicate char ID `142` (`DefineSprite 142 -> 1132` + `Sprite 316` reference) before insertion to prevent Scaleform `GHashSet` resource table collisions.

</details>
