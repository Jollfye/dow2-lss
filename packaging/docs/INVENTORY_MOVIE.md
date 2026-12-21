# Local Inventory Movie Producer

> Back to [Packaging Hub](../README.md) · Shared AS2 source: [`detached_inventory.as`](../../assets/shared/ui/wargear/detached_inventory.as)

`inventory_movie.py` derives `last_stand_inventory.gfx` using the shared detached AS2 inventory editor (`detached_inventory.as`, `Receive_LssFsHostInventory{UseStock,Begin,Add,Present,Edit,End}`) for both **LSS** (`--variant lss`, host + `CUSTOM` companion wargear editing) and **LSSFS** (`--variant lssfs-local`), plus a lobby-only dev build (`--variant lssfs`). It produces the single GFX locally without touching other movies or launching the game.

From `public/`, write into an unused direct child of `out/`:

```powershell
python -B packaging/movies/inventory_movie.py `
  --donor '<path-to-owned-original-last_stand_inventory.gfx>' `
  --ffdec-dir '<path-to-FFDec-directory>' `
  --jdk-dir '<path-to-JDK-directory>' `
  --output-dir out/inventory-local-1
```

<details>
<summary>Pinned donor inputs, variant outputs (`lss`, `lssfs`, `lssfs-local`), and transform checks</summary>

Include `--variant lssfs-local` (full Final Stand mode) or `--variant lssfs` (lobby-only dev mode) when targeting the Final Stand donor. Output must be an unused direct child of `out/`.

| Variant | Donor Archive | Donor Bytes | Donor SHA-256 | Output Bytes | Output SHA-256 |
| --- | --- | ---: | --- | ---: | --- |
| `lss` (default) | `000_data.sga` | 134,694 | `0360BF2EC381F5901C467DEC68C6E69EC99E8A24A0F9DDCC9E37809B1D33EB51` | 159,525 | `89BD9BE94EB304EA4CC52960D8F7DACEDD132453EF1EBAEFAC8F0CC5A65C8D26` |
| `lssfs-local` | `finalstand_data.sga` | 134,781 | `736FE74154426F933D4939DDCF52C36E3017C79C9B2E4E2BDB7FAF6682AD8599` | 161,448 | `1353477E5570674466ACC569755690E54242127122B9515C087802F5EFE26D1C` |
| `lssfs` (dev) | `finalstand_data.sga` | 134,781 | `736FE74154426F933D4939DDCF52C36E3017C79C9B2E4E2BDB7FAF6682AD8599` | 138,673 | `E82F9F0872BD95B5D670282BE6F99B6C26E1C07D2C82586FE0D916C7BA8D43DE` |

Transform & safety guarantees:
- Checks input, template, and pinned FFDec 26.3.0 / JDK 21.0.12.1+1 files ([`toolpins.json`](../../scripts/ui_scroll_inputs/metadata/toolpins.json)); isolates Java execution with an in-memory preferences provider and retains `inventory_receipt.json` (or `inventory_failure.json`).
- Reads stock `Send_OnRelease` fallback names from the caller-supplied donor bytecode rather than bundling game source, keeps stock fallback when detached editor ownership is not latched, preserves all 705 original SWF tags in order, and verifies an exact byte-for-byte inverse back to the donor.
- Both `lss` and `lssfs-local` bind the detached inventory receivers (`Receive_LssFsHostInventory*`) and show edited level/XP thresholds on an isolated copy of the bar while leaving native inventory bar state intact once closed. Local output does not grant distribution rights.
- The `lssfs-local` movie also displays the localized Tau Shield Hardpoint tooltip. Its [Final Stand action](../../assets/final_stand/ui/wargear/entity_offhand_tooltip.as) runs after the shared editor actions.

</details>
