# Background Live QA on a Secondary Display

Both `LssLauncher.exe` and `LssFsLauncher.exe` support non-intrusive background QA on a secondary monitor (physical or virtual) so an automated test runner, script, or AI agent can drive live `DOW2.exe` flows while the user keeps normal foreground focus and mouse control on Display 1.

Ordinary player launches without `--background` leave window activation, cursor clipping, and audio completely unchanged.

## 1. Display Setup & Selection (`--display`)

- **Dynamic display resolution (no hardcoded coordinates):** Windows display indices (`1..16`, matching Windows **Settings → System → Display**) are resolved dynamically through `QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS)` + `DisplayConfigGetDeviceInfo` and paired with `GetMonitorInfoW` work areas in `src/utils/windows_display.{h,cpp}` (`lss::win32::FindDisplayWorkArea` / `FindSecondaryMonitorWorkArea`).
- **Flag semantics:**
  - `--background` alone moves both the launcher and `DOW2.exe` onto the **first non-primary monitor**.
  - `--display <N>` or `--display=<N>` (`1..16`) selects a specific 1-based Windows display (malformed or out-of-range values like `0`, `02`, `-1`, `17`, or `2x` fail fast before launch).
- **Virtual display setup tip:** On a single-monitor workstation, you can add a secondary display using an optional external third-party virtual display driver not bundled with the mod (for example, [VirtualDrivers/Virtual-Display-Driver](https://github.com/VirtualDrivers/Virtual-Display-Driver), `MttVDD`, verified on `26.12.3`), installed outside the repository and Steam directories (such as `%LOCALAPPDATA%\Programs\VirtualDisplayDriver`) and arranged **diagonally at the top-right corner** of Display 1 in Windows Display Settings so accidental pointer movement across screen edges or bottom-right hot zones cannot wander onto Display 2.

## 2. Launching in Background Mode

Pass the four independent QA switches (and optional `--display`) to either built launcher ([Launcher Packages](LAUNCHER_PACKAGE.md)):

```powershell
LssFsLauncher.exe --window --no-movies --no-sound --background
# Or target an explicit Windows Settings display number:
LssLauncher.exe --window --no-movies --no-sound --background --display 2
```

- `--window` forces windowed mode (`-window`), `--no-movies` skips intro cinematics (`-nomovies`), and `--no-sound` mutes audio (`-nosound`).
- `--background` starts both the launcher and Steam's `DOW2.exe` launch non-activating (`SW_SHOWNOACTIVATE` + bottom Z-order), forwards `-forceactive -lss-background`, and arms the pinned focus/cursor/`WM_SIZE` guards across three separated modules ([Architecture](ARCHITECTURE.md)):
  - `src/utils/windows_display.{h,cpp}` (`lss::win32`): CCD / monitor work-area resolution.
  - `src/launcher/launch/game_window_placement.{h,cpp}` (`lss_launcher`): early `DOW2.exe` SHA-256 verification, pre-show guard application, and bottom Z-order secondary-monitor placement with post-move confirmation checks.
  - `src/adapters/dow2/runtime/services/background_focus_guard.{h,cpp}` (`lss::dow2`): byte-pinned `Platform.dll` focus/activation/`SetVisible`/`Restore`/`SetCursorPos`/`ClipCursor` suppression plus `Spooge.dll` non-activating `SetWindowPos` and startup `dxdiagn.dll` `WM_SIZE` completeness guards.
- **Manual user focus stays safe:** If a user intentionally clicks or focuses `DOW2.exe` during a background run, the game responds normally and returns cleanly to background rendering once focus moves back to another application.

## 3. Non-Intrusive Automation Protocol (Harness-Agnostic)

Any automation harness, UIA driver, or script can execute full end-to-end flows without moving the OS mouse or stealing foreground focus:

1. **Launcher controls (Win32 + UIA):**
   - Start `LssLauncher.exe` or `LssFsLauncher.exe` with `--window --no-movies --no-sound --background [--display <N>]`.
   - Read controls and window captures using UI Automation without calling `SetForegroundWindow`, then invoke **Play** (and later **Close**) using non-activating UIA background invoke patterns. Avoid clicking **Remove** or **Reinstall** unless intentionally testing install transactions.
2. **In-game `DOW2.exe` input ([`scripts/bg_input.py`](../../scripts/bg_input.py)):**
   - Avoid OS-global `SendInput`, `SetForegroundWindow`, or `SetCursorPos`.
   - `scripts/bg_input.py` stays intentionally DPI-unaware so Win32 `GetWindowRect` / `GetClientRect` coordinates match `DOW2.exe` client `lParam` coordinates, posting `WM_MOUSEMOVE`, `WM_LBUTTONDOWN`/`UP`, `WM_RBUTTONDOWN`/`UP`, and `WM_MOUSEWHEEL` directly via `PostMessageW`:

```powershell
# Inspect current target HWND, foreground EXE, OS cursor position, client rect, and optional file hashes:
python -B scripts/bg_input.py --action probe

# Map coordinates directly from a captured PNG screenshot of the game window:
python -B scripts/bg_input.py --action click --coord-space png --png menu.png --x 783 --y 838

# Scroll level dropdowns / lists and drag-drop Wargear items without cursor capture:
python -B scripts/bg_input.py --action wheel --coord-space png --png wargear.png --x 640 --y 420 --delta -1 --ticks 3
python -B scripts/bg_input.py --action drag --coord-space png --png wargear.png --x 520 --y 410 --to-x 810 --to-y 410 --steps 20 --duration-ms 450
```

3. **Verification & log correlation:**
   - Pair non-activating window screenshots (captured without UIA timeouts on the game HWND) with engine markers in `Documents\My Games\Dawn of War II - Retribution\LogFiles\warnings.txt` and runtime diagnostics when testing dev builds ([Offline Checks](OFFLINE_TESTS.md)).

## 4. Preflight, Teardown & Safety Checklist

- **Clean machine preflight & postflight:** Confirm no stray `DOW2.exe`, launcher, or crash reporter processes remain and Steam `AppID 56400` `Running == 0`.
- **State preservation:** Record and re-check SHA-256 of the user's `LastStand.sav` and `LSS.ini` / `LSSFS.ini` before and after runs unless the test explicitly targets persistence (see [Player Guide](../player/PLAYER_GUIDE.md)).
- **Safe exit & boundaries:** Exit `DOW2.exe` cleanly through its in-game menu (`EXIT` → `YES`) via `scripts/bg_input.py`, close the launcher window without focusing, never enter public matchmaking or send online invitations without explicit user approval, and never modify vanilla `*.sga` archives or Steam binaries.
