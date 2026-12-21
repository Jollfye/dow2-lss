# Local Wargear Art-Table Producer

> Back to [Packaging Hub](../README.md) · Next step: [Cell Table Producer](CELL_TABLE.md)

`companion_art_from_game.py` derives `wargear_ordinal_art_table.jsonl` (272 rows) purely in Python from owned `attribmegabinary.rb2`, `fieldnames.flb`, and the original `000_data.sga`..`005_data.sga` archive indices. It reads the Last Stand hero, level, and prestige arrays, resolves each `ui.icon_name` texture path preserving authored spelling, and checks the result against the body digest and `game_art` pin (`36,859` B, SHA-256 `F5DF1595F913B74B3387BA9E18AB2622A257CCACCE94F8C1DD43767EC1DFDB1F`) in [`companion_table_pins.json`](../config/companion_table_pins.json).

<details>
<summary>CLI invocation and pinned inputs</summary>

From `public/`, pass an unused direct child of `public/out/`:

```powershell
python -B packaging/tables/companion_art_from_game.py `
  --rb2 '<owned attribmegabinary.rb2>' --fieldnames '<owned fieldnames.flb>' `
  --archive-dir '<owned GameAssets/Archives>' --output-dir out/art-local-1
```

Inputs verified against [`companion_table_pins.json`](../config/companion_table_pins.json):
- `attribmegabinary.rb2`: `48,143,657` B / `BB5BA359FB1DAE7AF9708F8851C767CC3FD8AE5132A52145F413303FFE6964B5`
- `fieldnames.flb`: `52,648` B / `FC835BA8B442B2BA4F152EDEF7A45C918A09C0D5FEB4A52BF00EA5D5F17279FD`
- Output receipt: `art_receipt.json` alongside `wargear_ordinal_art_table.jsonl`, consumed by [Cell Table Producer](CELL_TABLE.md) and CMake.

</details>
