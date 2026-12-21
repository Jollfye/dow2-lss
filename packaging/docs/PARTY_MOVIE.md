# Local Party Panel Movie Producer

> Back to [Packaging Hub](../README.md) · Packaged via [UI Archive](UI_ARCHIVE.md)

`party_movie.py` builds the lobby party panel from the player's original game movie. Select the installed game with `--variant lss` or `--variant lssfs`. Both transforms verify the donor, branch targets and byte-exact inverse before writing the output.

## LSS (`--variant lss`, default)

Supply `ui/movies/front_end/last_stand_party_panel.gfx` from `GameAssets/Archives/000_data.sga` (`63,496` B / `74648B49CCB2F3FE490FEC0B10BAC5F8A05C177F0318FB11D4191FB25103D6C8`) into a fresh child of `out/`:

```powershell
python -B packaging/movies/party_movie.py `
  --donor '<path-to-owned-original-last_stand_party_panel.gfx>' `
  --output-dir out/party-local-1
```

<details>
<summary>LSS pure-Python AVM1 transform stages and pins</summary>

1. **Companion-rank tail & helper** (`65,205` B / `3DED041A9DF8CC9020302CF30E3B1A2BC5AB979121653174E493797F5FEAB9F5`): 157-byte literal AVM1 bytecode without constant-pool references.
2. **Companion interaction helpers** (`80,920` B / `A3DCD892...`): guarded click/hover ingress changes.
3. **OPEN hint & Guest hover** (`83,683` B / `8A772186B6D336700D9996B0162D440F78672C19619F5B9E179B2D11123B2EEB`): routes `OPEN` through native hint fallback, existing cleanup, and Guest read-only tooltip suppression.

See [UI Archive](UI_ARCHIVE.md) for the full 4-member `LSS.sga` build. Local outputs do not grant distribution rights or replace runtime verification.

</details>

## Final Stand

Use `--variant lssfs` with `last_stand_party_panel.gfx` from `finalstand/Archives/finalstand_data.sga`. The expected donor and output identities are defined by `FS_PARTY_MOVIE` and `FS_PARTY_OUTPUT` in the [game input profile](../game_input_profile.py).

<details>
<summary>LSSFS companion rank, hint projection, and host wargear overlay contract</summary>

- Binds Final Stand's `InitPlayer` row argument and displays companion ranks/hints (`CUSTOM`, `RANDOM`, `EMPTY`) only when matching mode/slot controls are present; upper portrait clips carry hints while the native `CUSTOM` button still drives Select Hero.
- Renders effective `SOLO`/`AI` host wargear (including empty cells) and suppresses stock tooltip text on overridden items while restoring previous native cell icons cleanly when returning to `FINAL STAND`.
- Displays the host's tentative CUSTOM hero, level and equipment on the guest card. The Ready marker follows confirmation independently of the displayed equipment.
- Verifies exact AVM1 tag transforms and full byte-exact inverses prior to emission.

</details>
