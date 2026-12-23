# Player Guide

[Player Website](https://jollfye.github.io/dow2-lss/) · [Discord Server](https://discord.gg/8ZEjjFJNh2) · [Releases](https://github.com/Jollfye/dow2-lss/releases) · [Report a Bug](https://github.com/Jollfye/dow2-lss/issues/new/choose)

**Last Stand Solo (`LSS`)** lets you play *Warhammer 40,000: Dawn of War II - Retribution*'s **The Last Stand** offline/solo (`SOLO`) or with configurable AI allies (`AI`), while leaving standard online `VANILLA` play and your Steam account progression untouched.

**`LSSFS`** brings the same `SOLO` and `AI` (`OPEN`) modes to an existing **Final Stand** installation while keeping stock `FINAL STAND` intact.

## 1. Requirements, Install, Update, and Uninstall

### Requirements

- **Retribution (`LSS`):** Requires Steam *Dawn of War II - Retribution* (`3.19`, `DOW2.exe`).
- **Final Stand (`LSSFS`):** Requires Steam *Dawn of War II - Retribution* (`3.19`) **plus** a verified *Final Stand* installation (`LssFsLauncher.exe` displays the supported version right under its title and checks the installed files automatically). If Final Stand later receives a hotfix or newer update, `LssFsLauncher.exe` displays a soft amber compatibility warning while still allowing basic install, update, and play; after updating Final Stand through its own launcher, open `LssFsLauncher.exe` and click **Reinstall** so its copied `LastStandPatch.dll` stays in sync.
  - **Final Stand Team community:** [Discord](https://discord.gg/sHh8XpHWvm) · [Patreon](https://www.patreon.com/c/ScenarioGames) · [ModDB](https://www.moddb.com/mods/final-stand-mod-for-dow2-retribution)

### Standalone Install & Maintenance

Both `LssLauncher.exe` and `LssFsLauncher.exe` are standalone single-EXE installers. Extract the ZIP **anywhere** (for example, `Downloads` or any dedicated folder) — you do **not** need to extract files over your Steam or Final Stand folder.

| Variant | Installer | First-Time Setup |
| --- | --- | --- |
| **Retribution (`LSS`)** | `LssLauncher.exe` | Run `LssLauncher.exe`, confirm or browse to your Steam folder containing `DOW2.exe`, click **Install**, then **Play**. |
| **Final Stand (`LSSFS`)** | `LssFsLauncher.exe` | Run `LssFsLauncher.exe`, confirm your Steam Retribution + Final Stand folder (`LastStandPatch.dll` is verified and copied cleanly into `LSSFS/`), click **Install**, then **Play**. |

- **Dynamic primary button & built-in auto-update:** The main action button switches automatically between **Install** (not installed yet), **Update** (a newer stable GitHub Release was detected in the background on startup, or an existing install came from a different launcher version/hash), and **Play** (all mod files match). When a newer GitHub Release is available, clicking **Update** downloads it with a progress bar (cancellable anytime), verifies `SHA256SUMS.txt`, updates both the launcher and mod files without touching `LSS.ini` / `LSSFS.ini` (and keeps `LastStandPatch.dll` synced in `LSSFS`), and restarts automatically — no admin rights are needed on standard Steam folders, and a one-time UAC prompt appears only if a custom game folder is write-protected. Offline or failed update checks stay silent (and cancelling/failing a download falls back to **Play** so you are never locked out).
- **Reinstall:** Repairs missing or overwritten mod files (and refreshes `LastStandPatch.dll` in `LSSFS`) without touching your `LSS.ini` / `LSSFS.ini` settings or official `LastStand.sav`.
- **URI links & Join lobby:** Installing, updating, or reinstalling registers the per-user (`HKCU`) Windows protocol (`dow2lss://` for `LSS`, `dow2lssfs://` for `LSSFS`) with no admin rights required, so clicking a lobby invite link launches the matching mod directly. You can also paste an invite link or 8-character lobby code (including stock `VANILLA` or native Final Stand Discord lobby codes in `LSSFS`) into the launcher's **Join lobby** box (or pass `--join-uri <uri>` on the command line).
- **Remove:** Uninstalls the mod while keeping `LSS.ini` / `LSSFS.ini` on disk unless you check **Remove settings (INI)** first, cleans up any staged `LSSFS/Data` native map folder without touching `finalstand/Data`, and cleanly unregisters that launcher's URI protocol handler. If you run the launcher from inside the installed `LSS/` or `LSSFS/` folder and click **Remove**, it schedules safe self-deletion of its own copy when you close it.
- **Language & launch options:** Switch launcher UI language in the top-right corner. Optional command-line flags when starting: `--no-movies` (or `--silent-qa`) skips intro videos, `--no-sound` mutes game audio, `--window` starts in windowed mode, `--background` keeps the windowed game active without stealing focus or cursor for background QA (defaulting to the first secondary display), and `--display <N>` / `--display=<N>` (`1..16`, matching Windows Settings display numbering) targets a specific display.
- **Windows SmartScreen:** Because `LssLauncher.exe` and `LssFsLauncher.exe` are unsigned open-source single-EXE launchers, Windows Defender SmartScreen may display a prompt on first launch — click **More info** → **Run anyway** to continue, or verify `SHA256SUMS.txt` from [GitHub Releases](https://github.com/Jollfye/dow2-lss/releases) / inspect and build from the GPLv3 source.
- **Steam Play stays unmodified:** Clicking **Play** in Steam always launches standard Retribution. Use `LssLauncher.exe` or `LssFsLauncher.exe` to play with the mod.

## 2. Game Modes & Match Start (`Find a Game` Lobby)

Use the global mode selector above **Start**:

- **`VANILLA`** *(or **`FINAL STAND`** in `LSSFS`)*: Standard online rules using your real saved progression (`LastStand.sav`). In `LSSFS`, `FINAL STAND` preserves full stock online compatibility — you can join native Final Stand rooms (including via 8-character Discord lobby codes in **Join lobby**) and play all 16 native Final Stand arenas directly without needing `final-stand-launcher.exe`. Any staged native map files stay strictly inside isolated `LSSFS/Data` and are cleared automatically when switching to `SOLO`/`AI`, exiting the game, or uninstalling (never modifying `finalstand/Data`).
- **`SOLO`**: Play alone on the selected arena using your isolated mod profile (`LSS.ini` or `LSSFS.ini`).
- **`AI`**: Play alongside two configurable ally slots (`AI Companion 1` and `AI Companion 2`).

**Match start & arenas:**

- **Instant local start:** Local `SOLO` and 1-player `AI` matches launch straight into loading with **no 30-second countdown**. `VANILLA`, `FINAL STAND`, and `AI` matches with `OPEN` human guests preserve the standard 30-second countdown.
- **Arenas & XP:** `LSS` provides the 2 stock Last Stand arenas in `SOLO`/`AI`, while `LSSFS` provides the local Final Stand arenas in `SOLO`/`AI` and stages all 16 native Final Stand arenas automatically in `FINAL STAND` online mode. `SOLO` and `AI` matches show local post-match statistics, grant **zero official XP**, and never modify `LastStand.sav`.

## 3. AI Companions & `OPEN` Co-op (`AI Companion 1` / `AI Companion 2`)

In **`AI`** mode, each companion slot has a type selector and (when applicable) a `1–20` level dropdown:

- **`RANDOM`**: Picks from all playable heroes in the host's version of The Last Stand and equips wargear unlocked by the chosen `1–20` level at match start.
- **`CUSTOM`**: Lets you choose that companion's hero, `1–20` level, wargear, and army paint. Click the companion's portrait, press **Ready** on Hero Select to open **Wargear**, then press **Ready** on Wargear to save and return to the lobby. Each hero's `CUSTOM` loadout and army paint are remembered separately.
  - In `LSSFS`, open Wargear and press **Ready** once for a newly selected `CUSTOM` slot (even if keeping starter gear) to enable **Start**. In `LSS`, a fresh `CUSTOM` slot can start immediately with default hero gear.
- **`EMPTY`**: Leaves that slot empty for a 2-hero challenge run.
- **`OPEN`**: Lets another human player join that slot for 2-player (`OPEN`) or 3-player (`OPEN + OPEN`) co-op:
  - Every player must run the **same mod** (`LSS` or `LSSFS`) and **matching version**.
  - The **host** controls the global mode, companion slots, map, and **Start**. **Guests** see the host's lobby settings read-only and customize their own hero, `1–20` level, and wargear.
  - Hover over **Start** if it is disabled to see the exact block reason (for example, an unfilled `OPEN` slot, a mismatched mod/version, or a guest still editing their hero or wargear).
  - 2-player `OPEN` co-op is live-verified for both `LSS` and `LSSFS`; 3-player `OPEN + OPEN` is implemented and covered by offline protocol/UI/Lua checks (awaiting a third test PC for live verification).

Ready slots show a green checkmark.

### Public Invite Links & Joining Lobbies

- **Share / Copy invite link (`<`) button:** Shown next to `Invite Friend?` on `OPEN` slots in `AI` mode and on open invite rows in `VANILLA` / `FINAL STAND`. Clicking it copies the current lobby's invite link (`dow2lss://join/<8hex>` / `dow2lssfs://join/<8hex>`, or HTTPS bounce link when published) and briefly flashes a green checkmark (`Copied!`). Clicking the `"Invite Friend?"` slot area itself still opens the standard Steam Friends invite overlay.
- **Joining without Steam friendship:** Friends or public players can click your invite link or paste the link / 8-character code into `LssLauncher.exe` / `LssFsLauncher.exe` (**Join lobby**) — including 8-character lobby codes from native Final Stand rooms or Discord in `LSSFS`. If the matching mod is already open at the Main Menu or in a Solo lobby, the launcher hands the join directly to the running game with no restart; otherwise it starts Steam (if needed), launches the matching mod, and delivers the join automatically over local IPC once online sign-in is ready.
- **Reversible lobby pause when full:** This protection applies to both public invite links and Steam Friend Invites. While you are alone in the lobby (`1` player), your link stays alive even if you switch to `SOLO`, toggle companion slots, or open Hero Selection / Wargear. Once another player joins and no free `OPEN` seats remain (or 3 players fill `VANILLA` / `FINAL STAND`), the lobby automatically pauses discovery so extra clickers see a **Lobby Unavailable** popup instead of displacing AI/duo seats. If a guest leaves or you open a second `OPEN` slot, the **exact same link** automatically comes back to life without needing to repost it. Pressing **Start** permanently rotates the lobby ID so old links expire.
- **Automatic `SOLO -> AI` transition on guest arrival:** If you shared an invite and later switched to `SOLO` (or are inside Hero Selection / Wargear), a 2nd human joining automatically moves your lobby from `SOLO` to `AI` (never silently dropping back to `VANILLA` unless `LSSFS` local AI data is unavailable), promotes Slot 0 to `OPEN` (persisted to your INI), and keeps Slot 1 and your saved custom companion builds intact. Active Hero/Wargear editor changes finish safely before the lobby UI updates, and 3 humans in `AI` (`OPEN + OPEN`) stay in `AI`.

## 4. Hero Selection, Level Dropdown, Wargear & Prestige Rules

- **Level dropdown (`1–20`):** In `SOLO` and `AI`, use the compact `1–20` level selector inside your rank frame on Hero Selection. XP progress, level-based wargear unlocks, and Next Wargear previews update for your isolated mod profile without touching `LastStand.sav`.
- **Detached wargear editing:** Right-click an available item or drag it onto a compatible slot. Equipping a 1-hand or 2-hand weapon updates weapon/off-hand compatibility automatically. Unequipping a replacement item restores compatible starter gear for that hero and slot. Press **Ready** to save.
- **Lowering levels:** Lowering a hero's level keeps still-eligible gear, restores starter items in required slots that became locked, and clears newly locked accessories. Raise the level again later and re-equip unlocked items if you want them back.
- **Prestige / Elite accessories:** Regular wargear unlocks with the `1–20` level you choose. Level-0 Prestige/Elite items require already being unlocked on the host's `LastStand.sav`, and cannot be equipped on AI companions.

## 5. AI Companion Tactics & In-Match Behavior

- **Combat & team support:** AI companions prioritize reviving downed allies when it is safe, capture and defend Victory Points, retreat and kite at low health using jump or teleport abilities when available, trigger the Mekboy's **Big Kaboom** detonation safely against nearby enemies, and (Eldar Farseer) perform tactical self-escapes, blink-revives, and **group teleport** rescues.
- **High-resolution HUD scaling (`>1200p`):** Unmodified *Dawn of War II* caps in-match HUD scaling at `1.0x` (`1200p`), which makes unit bars, portraits, and ability buttons small on `1440p` and `4K` monitors. Both `LSS` and `LSSFS` automatically lift this cap so the in-match HUD scales cleanly above `1200p` (behavior on `1080p`/`1200p` displays and `VANILLA` / `FINAL STAND` online compatibility are unaffected).
- **`LSSFS` companion & summon fixes:** Keeps FS's native Nightbringer model and animations (with its HUD portrait and `sfx_idle` sound), applies summon HUD portraits (`Nightbringer`, `Kroot Protector`, `Necron Immortals`, `Necron Warriors`), the Eldar Farseer's summoned `Ranger` squad-tab badge, and stock icons for 7 broken or empty legacy Necron armors/accessories (including `Monolithic Diadem` and `Raiment of the Overlord`) safely in memory without altering Final Stand attribute archives (preserving stock `FINAL STAND` online compatibility), fixes FS unit textures (`Nightbringer`, Necrons, Tau, etc.) that lacked mipmaps so they render properly at any `Texture Detail` setting (not just `Ultra`), shares fog-of-war across allied units and minions, protects unique protectors with duplicate-summon guards, and lets summoned vehicles (`Looted Tank`, `Chimera`, `Deff Dread`, `MekWagon`, `Boss Wagon`) fight autonomously while still responding to manual move and ability commands.

## 6. Settings & Troubleshooting FAQ

- **Settings files:** `LSS` stores your `SOLO`/`AI` preferences in `LSS/LSS.ini` (with optional release diagnostics disabled by default via `[diagnostics] logs=0`), while `LSSFS` stores its preferences in `LSSFS/LSSFS.ini`. Neither file alters `LastStand.sav`, and both are preserved across updates, repairs, and uninstalls unless **Remove settings (INI)** is checked. (Technical schema details: [Settings & Persistence](../../src/storage/config/CONFIGURATION.md).)
- **Steam Play launched vanilla Retribution:** Steam's **Play** button always runs unmodified `DOW2.exe`. Launch via `LssLauncher.exe` or `LssFsLauncher.exe` whenever you want to play `LSS` or `LSSFS`.
- **The Start button is grayed out:** Hover over **Start** for the live tooltip explanation — common causes are an empty `OPEN` slot, a guest currently editing their hero/wargear, a mod or version mismatch between party members, or an unconfirmed `CUSTOM` slot in `LSSFS`.
- **"Lobby Unavailable" popup when clicking an invite link:** The host has left the lobby, already pressed **Start**, or all `OPEN` seats in that party are currently full. If a guest leaves or the host opens another `OPEN` slot before pressing **Start**, trying the same link again succeeds once discovery unpauses.
- **Steam says the game is already running after a crash:** Make sure no leftover `DOW2.exe` or crash-reporter window is still open, or restart Steam to clear the stuck running status, then start the game again from the mod launcher.
- **Final Stand updated and `LSSFS` warns or needs a refresh:** If Final Stand updates through its own launcher, open `LssFsLauncher.exe` and click **Reinstall** so `LastStandPatch.dll` stays in sync. If Final Stand is a newer hotfix, the launcher shows an amber compatibility notice while keeping core features available.
