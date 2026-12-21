# Local Wargear Cell-Table Producer

> Back to [Packaging Hub](../README.md) · Prerequisite: [Art Table Producer](ART_TABLE.md)

`cell_table.py` resolves `wargear_ordinal_cell_table.jsonl` (272 placements, including each hero’s three prestige rewards identified by its roster blueprint) from the generated art table, extracted Retribution game inputs, and the source bounds of [`companion_loadout_display.cpp`](../../src/adapters/dow2/ui/lobby/party/companion_loadout_display.cpp). The finished file is verified byte-for-byte against `game_cell` (`37,902` B, SHA-256 `6F916F0411BB4C2E96812856276AADF7278AE9ED1989763DCF253823CE5EC29A`) in [`companion_table_pins.json`](../config/companion_table_pins.json).

<details>
<summary>Pinned inputs, CLI command, and reader verification contract</summary>

| Input | Bytes | SHA-256 |
| --- | ---: | --- |
| Generated ordinal art table (`game_art`) | 36,859 | `F5DF1595F913B74B3387BA9E18AB2622A257CCACCE94F8C1DD43767EC1DFDB1F` |
| Extracted `attribmegabinary.rb2` | 48,143,657 | `BB5BA359FB1DAE7AF9708F8851C767CC3FD8AE5132A52145F413303FFE6964B5` |
| Extracted `fieldnames.flb` | 52,648 | `FC835BA8B442B2BA4F152EDEF7A45C918A09C0D5FEB4A52BF00EA5D5F17279FD` |
| Extracted `heroes.scar` | 27,670 | `12F9E159BB40304309D63D16D51AAFD33396096E93ECEFEB81C7545D9D6FBF23` |
| Reader C++ source | Caller-supplied | Checked for measured bounds/layout in `companion_loadout_display.cpp`; recorded in `cell_receipt.json` |

The exact recorded-walk art table (`recorded_art`) in [`companion_table_pins.json`](../config/companion_table_pins.json) is also supported. Checking `companion_loadout_display.cpp` validates source bounds only; it does not compile the C++ reader.

From `public/`, choose an unused direct child of `out/`:

```powershell
python -B packaging/tables/cell_table.py `
  --art '<path-to-prepared-art-table.jsonl>' `
  --rb2 '<path-to-attribmegabinary.rb2>' `
  --fieldnames '<path-to-fieldnames.flb>' `
  --heroes '<path-to-heroes.scar>' `
  --reader src/adapters/dow2/ui/lobby/party/companion_loadout_display.cpp `
  --output-dir out/cell-local-1
```

Each entry records ordinal, hero page, art, slot, pairing flag, and named refusal (unsupported typed slots and nonempty `multi_squads` fall back to mission group/item category and are logged in `cell_receipt.json`). Output stays local and does not establish distribution rights or game acceptance.

</details>
