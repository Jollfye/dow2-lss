# Local HERO Movie Producer

> Back to [Packaging Hub](../README.md) · Prerequisite: [Matchmaking Movie](MATCHMAKING_MOVIE.md)

`hero_movie.py` derives the **LSS** hero-selection movie (`152,440` bytes, SHA-256 `4B96674640A8282BB8F6C119C4D6711BFE409DA979398A3AD24030825007A488`) by compiling shared additive ActionScript handlers into the native movie (`hero_movie_splice.py`) and cloning remapped scroll-dropdown assets from the locally built matchmaking movie (`--level-donor`). `final_stand_hero.py` produces the **LSSFS** hero-selection movie (`166,397` bytes, SHA-256 `0B518C8165775936CF0EA387BB4D00CF059A9FE4CCACB4553A1AF0BAD9A01987`) with the same shared additive pipeline.

<details>
<summary>LSS HERO movie command, FFDec/XML closure checks, and AS2 receivers</summary>

Supply original `ui/movies/front_end/last_stand_hero_selection_panel.gfx` from `005_data.sga` (`95,958` B / `40F5FD270B47C800A999664EB8D6C00BE94779D983107394EF5A0248CEEF09A1`), the built standalone `last_stand_matchmaking.gfx`, the generated Retribution roster JSON (`last_stand_roster.py`), Windows, Python 3.10+, and pinned FFDec/JDK:

```powershell
python -B packaging/movies/hero_movie.py `
  --donor '<path-to-owned-005-hero.gfx>' `
  --level-donor out/final-match-local-1/last_stand_matchmaking.gfx `
  --roster out/generated-inputs/lss-roster/last_stand_roster.json `
  --ffdec-dir '<path-to-FFDec-directory>' `
  --jdk-dir '<path-to-JDK-directory>' `
  --output-dir out/hero-local-1
```

How `hero_movie.py` guarantees integrity:
- Compiles the shared additive AS2 modules (`public/assets/shared/ui/hero_selection/hero_level_style.as`, `hero_level.as`, `hero_rank.as`, `hero_rewards.as`) generated with hero/reward constants from `--roster`, appends the additive `DoAction` bytecode block to the donor script via `hero_movie_splice.py`, verifies exact inverse recovery back to the donor DoAction bytes, and imports back changing only the root action tag.
- Clones the compact scrollbox/row closure via an isolated FFDec XML roundtrip (`hero_level_skin.py`) without colliding with existing hero character IDs, yielding the pinned `152,440`-byte (`4B966746...`) GFX.
- Runtime protocol: binds owner-scoped level controls and rank art (`Receive_SetLssHeroLevel`, `Receive_ConfirmLssHeroLevel`, `Receive_ClearLssHeroLevel`, `Receive_BindLssCompanionHero`, `Receive_UnbindLssCompanionHero`, `Receive_SetLssHeroNextWargear`), preserves host earned rank display via `actualLevel`, shows `elite0` plus companion rank imagery for AI slots, emits neutral `OnLssHeroLevelSelected`, `OnLssNextWargearHover`, `OnLssHeroReady`, `OnLssHostPaintReady`, and `OnLssCancelCompanionHero` events, and restores native XP/reward/prestige widgets on exit. Derived outputs remain local; runtime verification is separate in `DOW2.exe`.

</details>

## Final Stand hero level control

`final_stand_hero.py` takes Final Stand `last_stand_hero_selection_panel.gfx` (`106,395` B / `4CFE5E22A61AE965BF1AB90CD0993FA8403E4294FF79C0157076376902418B18`), the built standalone HERO movie for the shared compact skin, and the [derived Final Stand roster](../../docs/developer/BUILD.md#step-3-prepare-final-stand-headers-and-build-lssfs-runtime) JSON (`last_stand_roster.json`). Output (`FS_HERO_OUTPUT`) is `166,397` bytes with SHA-256 `0B518C8165775936CF0EA387BB4D00CF059A9FE4CCACB4553A1AF0BAD9A01987`.

```powershell
python -B packaging/final_stand/final_stand_hero.py `
  --donor '<owned-final-stand-hero-selection.gfx>' `
  --level-skin '<built-standalone-hero-selection.gfx>' `
  --roster '<generated-last_stand_roster.json>' `
  --ffdec-dir '<FFDec-directory>' --jdk-dir '<JDK-directory>' `
  --output-dir out/lssfs-hero-local-1
```

<details>
<summary>LSSFS additive AS2 callbacks and XP/reward protocol</summary>

- Compiles the shared additive AS2 modules (`public/assets/shared/ui/hero_selection/*.as`) with Final Stand portrait routes over original Final Stand callbacks via `hero_movie_splice.py`.
- `Receive_SetLssHeroLevel(mode, owner, item, level, ...labels, blueprint[, actualLevel])` drives `SOLO`/`AI` display state; user picks emit `OnLssHeroLevelSelected(mode, owner, item, displayedLevel, requestedLevel)`; `Receive_ClearLssHeroLevel(owner)` and `Receive_UnbindLssCompanionHero(owner)` restore native rank, XP bar, and host-only controls on exit or hero change.
- `Receive_SetLssHeroNextWargear(...)` validates next-reward blueprints against `last_stand_roster.json`, hides next rewards at level cap (showing champion banner without prestige), and validates tooltip hover via `OnLssNextWargearHover`.

</details>
