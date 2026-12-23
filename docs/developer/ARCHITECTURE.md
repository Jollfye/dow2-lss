# Architecture

The codebase cleanly separates product rules and presentation from *Dawn of War II* native hooks and variant wiring inside `public/src/`. Every release installs one launcher executable (`LssLauncher.exe` or `LssFsLauncher.exe`), one x86 runtime DLL (`LSS.dll` or `LSSFS.dll`), and one user INI (`LSS.ini` or `LSSFS.ini`), with `LSS.sga` / `LSSFS.sga` and ten `*.ucs` locale catalogs.

## High-Level Flow & Ownership

```mermaid
flowchart TD
    Launcher["LssLauncher.exe or LssFsLauncher.exe"] -->|"Validates & installs"| Cfg["ConfigurationService (LSS.ini or LSSFS.ini)"]
    Launcher -->|"Launches via Steam"| Game["DOW2.exe"]
    Game -->|"Loads & mounts .sga"| Runtime["LSS.dll or LSSFS.dll"]
    Runtime -->|"Validates build & admission"| Gate["adapters/dow2/runtime/game_image + match_admission"]
    Runtime -->|"Owns mode, drafts & snapshot"| Coord["core/session (SessionCoordinator & Publisher)"]
    Coord <-->|"Borrowed synchronous ports"| Adapters["adapters/dow2/ui (Screens & Detached Movie)"]
    Coord <-->|"Variant profiles & rules"| Variants["variants/lss or variants/lssfs"]
```

- **Dependency direction:** `variants/{lss,lssfs}/`, `ui/`, and `adapters/dow2/` depend inward on `core/`. Core rules never touch native engine pointers or files directly; synchronous ports supply validated game values.
- **Identity guarantees:** The host's hero and race always track the player's actual Last Stand selection; AI companions stay `AI Companion 1` and `AI Companion 2`.
- **Launcher & mod profiles:** `LssLauncher.exe` and `LssFsLauncher.exe` share window, Steam discovery, portable install/update/uninstall transactions, media switches, and native bootstrap while targeting Retribution (`LSS`) or Final Stand (`LSSFS` over `LastStandPatch.dll`).

### Shared Additive AS2 Hero, Preview & Lobby Flow

Both **LSS** and **LSSFS** drive native hero previews, additive hero ActionScript (`hero_level*.as`, `hero_rewards.as`, `hero_rank.as`), and matchmaking lobby controls (`last_stand_matchmaking.gfx`) through shared screen adapters under `adapters/dow2/ui/` alongside the detached AS2 inventory movie (`detached_inventory_movie.{h,cpp}`).

```mermaid
flowchart LR
    Movie["GFX Movies (Hero & Matchmaking AS2)"] <-->|"fscommand / Receive_* callbacks"| HeroAdapt["adapters/dow2/ui/hero_selection & lobby"]
    HeroAdapt <-->|"Equipment preview & paint windows"| Preview["native_last_stand_equipment_preview & preview_paint"]
    HeroAdapt <-->|"Shared mode, slot & countdown views"| Ui["ui/{controls,lobby} (Engine-Free)"]
    HeroAdapt <-->|"Variant screen owners"| Screens["variants/{lss,lssfs}/{hero_selection,lobby}"]
    Screens <-->|"Synchronous state ports"| Coord["core/session & core/editor"]
```

<details>
<summary>Layer split: engine-free ui/ vs native adapters/dow2/ui/ and variant screen owners</summary>

- **`src/ui/` (engine-independent):** Holds pure presentation logic, dropdown caption builders, level labels, and copied physical-cell view formatting (`ui/lobby/`, `ui/controls/`) with zero native engine pointers or movie handles.
- **`src/adapters/dow2/ui/` (native game adapter):** Owns Scaleform/GFx callback dispatch, stub-page detours, native movie `Invoke` marshaling, localizer reads, hero preview/equipment painting (`native_last_stand_equipment_preview`, `native_last_stand_preview_paint`), additive hero callbacks (`native_hero_movie_callbacks`), shared lobby controls (`last_stand_lobby_{callbacks,view}`), and the detached inventory movie (`detached_inventory_movie`).
- **`src/variants/{lss,lssfs}/`:** Connects variant-specific binary offsets, host profiles, rosters, and mission rules into those shared screen adapters (`lss_hero_preview`, `lss_lobby_callbacks`, `lss_lobby_pump`, `final_stand_lobby_callbacks`, `final_stand_hero_callbacks`).

</details>

### Shared Detached Inventory Protocol

Both **LSS** (host + `CUSTOM` companion wargear) and **LSSFS** (host + companion wargear) drive `last_stand_inventory.gfx` through the shared detached AS2 movie adapter in `adapters/dow2/ui/wargear/detached_inventory_movie.{h,cpp}` (`namespace lss::dow2`).

```mermaid
sequenceDiagram
    participant Caller as "Variant Editor (LSS or LSSFS)"
    participant Adapter as "detached_inventory_movie (lss::dow2)"
    participant Movie as "last_stand_inventory.gfx (detached_inventory.as)"
    Caller->>Adapter: "BeginDetachedInventory (owner, hero, level)"
    Adapter->>Movie: "Receive_LssFsHostInventoryBegin"
    loop Eligible & Stock Gear
        Caller->>Adapter: "AddDetachedInventoryItem"
        Adapter->>Movie: "Receive_LssFsHostInventoryAdd"
    end
    Caller->>Adapter: "PresentDetachedInventory (slots, level, XP)"
    Adapter->>Movie: "Receive_LssFsHostInventoryPresent"
    loop Player Clicks Item or Clear
        Caller->>Adapter: "Poll / Step detached command"
        Adapter->>Movie: "Receive_LssFsHostInventoryEdit"
        Caller->>Adapter: "Update draft (hero_gear_edit / LSSFS)"
    end
    alt Ready Confirmed
        Caller->>Adapter: "EndDetachedInventory & commit settings"
    else Back or Cancel
        Caller->>Adapter: "EndDetachedInventory & discard draft"
    end
    Adapter->>Movie: "Receive_LssFsHostInventoryEnd"
```

## Package Layout & Variant Symmetry

`variants/lss/` and `variants/lssfs/` mirror the same top-level screen organization around the shared core and `adapters/dow2/` layer:

| Package (`public/src/`) | Role |
| --- | --- |
| `core/` | Pure rules, state & protocol: `model/{heroes,wargear,rules}`, `editor/` (`editor_draft`, `host_editor_draft`, `hero_gear_edit`, `companion_ready_settings`), `network/` (`lobby_invite_link`, `lobby_invite_ipc_protocol`, `lobby_invite_ipc_client`), `session/` (`SessionCoordinator`, `SessionPublisher`, `session_state`) + `session/profiles/` (frozen paint/profile/projection), `match/` (`MatchRuntime`) |
| `src/ui/` | Engine-independent `lobby/` presentation (`lobby_mode_selection`, `lobby_text_catalog`, `lobby_invite_ui_state`, `companion_lobby_loadout_presentation`, `guest_lobby_projection`) and `controls/` (`level_control_labels`) — zero native engine handles |
| `src/storage/` | `config/` (`ConfigurationService`, `settings_codec`, `ini_reader`, dev-only `lobby_invite_base_url` — see [Settings Guide](../../src/storage/config/CONFIGURATION.md)) and `save/` (native `LastStand.sav` protection) |
| `src/utils/` | Shared helpers: `windows_sha256`, `windows_display`, `windows_thread_status_scope`, `scoped_bool_flag` |
| `src/bootstrap/` & `src/launcher/` | Built-in `DOW2.exe` injector/verification (`bootstrap/{injector,verification}`) and desktop launcher UI/installer/URI join (`launcher/{LastStandLauncher.cpp,window,launch/{game_window_placement,lobby_cold_join,...},install/{...,uri_protocol_registration}}`) |
| `src/adapters/dow2/` | Native game adapters: `runtime/{game_image,services}`, `network/{online_compatibility_identity,open_party_sync,lobby_invite_ipc_server}`, `match_admission/`, `match/`, `game_state/` (root logger/snapshot/hook support + `validate_gate/` release gate), and `ui/{controls/{...,native_message_box},hero_selection/{callbacks,roster,preview},loading,lobby/{lobby_sync_controller.{h,cpp},controls,lifecycle,party,start/lobby_local_start_countdown.{h,cpp}},results,wargear,localization}/` |
| `src/variants/lss/` & `src/variants/lssfs/` | Symmetrical variant wiring per screen around shared `core/network/` + `adapters/dow2/network/` |

| Screen Package | `variants/lss/` | `variants/lssfs/` |
| --- | --- | --- |
| `runtime/` | Core (`dll_entry`, `last_stand_runtime`, `native_settings`), `hooks/` (`native_last_stand_{bindings,installation,tick}`), `game_image/` (`native_game_image`, `native_runtime_access`, `native_read_failure`) | Entry & config (`final_stand_host`, `final_stand_profile`, `final_stand_settings`) |
| `network/` | Uses `adapters/dow2/network/` (`online_compatibility_identity`, `open_party_sync`) | Uses `adapters/dow2/network/` (`online_compatibility_identity`, `open_party_sync`) + `match/host/final_stand_open_admission.{h,cpp}` |
| `lobby/` | `controls/` (`lss_lobby_callbacks`, `lss_lobby_pump`, `native_lobby_localization`), `party/` (`native_companion_defaults`, `native_companion_lobby_level`, `native_lobby_loadout`), `start/` (`native_local_start`, `native_local_start_paint`, `native_local_match_map`, `native_lobby_countdown_chat`) + `native_lobby_{lifecycle,preview}` | `controls/` (`final_stand_lobby_callbacks`), `start/` (`final_stand_local_start`) + `final_stand_local_lobby`, `final_stand_local_lobby_view` |
| `hero_selection/` | `host/` (`lss_host_hero_editor`, `host_native_editor`, `native_host_stock_snapshot`), `companion/` (`lss_companion_hero_editor`, `native_companion_draft`), `preview/` (`lss_hero_preview`), `roster/` (`lss_hero_roster`) | `host/` (`final_stand_host_level_editor`), `companion/` (`final_stand_companion_hero_editor`), `preview/` (`final_stand_host_preview`), `progression/` (`final_stand_hero_progress`), `callbacks/` (`final_stand_hero_callbacks`), `roster/` (`final_stand_roster`) + `final_stand_hero_editor` |
| `wargear/` | `sessions/` (`detached_inventory_editor`, `native_{host,companion}_inventory_session`, `native_host_loadout`), `catalog/` (`native_wargear_{catalogue,level,record}`), `presentation/` (`native_wargear_{operations,presentation}`) | `final_stand_host_inventory_editor`, `final_stand_host_equipment`, `final_stand_party_wargear`, `final_stand_gear_presentation`, `final_stand_wargear_icons` |
| `loading/` | Uses `adapters/dow2/ui/loading/` | `final_stand_loading_party` -> `adapters/dow2/ui/loading/` |
| `match/` | `native_match_hud`, `native_game_stop` (+ `core/match/` & `adapters/dow2/match/`) | `host/` (`final_stand_local_game_info`, `final_stand_local_host`, `final_stand_open_admission`, `final_stand_scenario_start`, `final_stand_native_map_stage`), `mission/` (`final_stand_mission_lua`, `final_stand_local_progression`, `final_stand_match_hud`, `final_stand_summon_portraits`) |
| `results/` | `native_local_debrief` -> `adapters/dow2/ui/results/` | `final_stand_debrief_party` -> `adapters/dow2/ui/results/` |

---

## Developer Onboarding: Hooking, SCAR Injection, Scaleform & Memory Safety

New contributors modifying native DoW2 hooks, SCAR bridges, or UI movies should follow these five architectural invariants:

- **Process launch & DLL bootstrap:**
  - `LssLauncher.exe` verifies `DOW2.exe` (`LSS_SUPPORTED_GAME_SHA256`) and `LSS\LSS.dll` against the compile-time `runtime_build_identity.h` (`kRuntimeImageSha256` / `kRuntimeImageSize`), launches `DOW2.exe -modname LSS` via Steam, resolves `LoadLibraryW` in the target via `dll_injector.cpp` (direct address, module RVA, or the target's export directory when `LoadLibraryW` is hooked), injects `LSS.dll` with `CreateRemoteThread`, and awaits `LastStandRuntimeStatusV1` `Ready`. `LssFsLauncher.exe` verifies Final Stand files and `LSSFS\fsmods\LSSFS.dll` against `runtime_build_identity.h`, then launches `DOW2.exe -modname LSSFS` via Steam so `LSSFS.module` / `LSSFS.config` loads `LSSFS.dll` natively.
  - Inside `DOW2.exe`, `LSS.dll`'s `DllMain` spawns `LastStandRuntimeWorker` outside the loader lock (`LSSFS.dll` initializes via `InitOnceExecuteOnce`). Both establish `VerifiedGameImage` (`verified_game_image.h`) by hashing `DOW2.exe` once at startup and checking `GetModuleHandleW(nullptr)` / `image_base` before arming hooks.
- **Native hooks & stub allocation:**
  - `validate_entry.S` (`_ValidateDetourEntry@12` at `0x0041A271`) captures the caller's entry `ESP` in assembly before GCC's stack realignment moves `EBP`, forwards `entry_esp` plus the three `GameInfo::Validate` arguments to `_ValidateDetourImpl@16`, and cleans up with `ret $12`.
  - Detours needing out-of-line `rel32` trampolines use `native_stub_page_allocator.{h,cpp}` (`AllocStubPageFor`), which walks `MEM_FREE` pages within signed 32-bit `rel32` reach of `siteVa`, `handlerVa`, and `resumeVa` (`FitsRel32` / `StubReachOk`), emits a register/flag/SSE-preserving stub (`pushfd; pushad; ...; popad; popfd; <stolen bytes>; jmp resume`), and aborts if any `k*Va` / `k*Bytes` boundary pin fails.
  - All 38 shipped hook windows and 165 `k*Va`/`k*Bytes` pins are checked offline for overlap, `LastStandPatch.dll` clearance, and (with `--game-exe`) exact `.text` bytes and Capstone instruction boundaries in `tests/packaging/test_native_hooks.py`.
  - Both `LSS` and `LSSFS` share [`hud_scale_guard.cpp`](../../src/adapters/dow2/runtime/services/hud_scale_guard.cpp) on `DOW2.exe` (`0x00B7C1F0`) to lift the `1.0x` HUD panel cap on `>1200p` displays, while `LSSFS` also installs [`final_stand_texture_mip_guard.cpp`](../../src/variants/lssfs/runtime/final_stand_texture_mip_guard.cpp) on `Spooge.dll` so missing-mipmap FS textures load on all `Texture Detail` settings.
  - Opt-in `--background` (`-lss-background`) / `--display <N>` background QA splits monitor enumeration (`src/utils/windows_display.{h,cpp}`), early process placement (`src/launcher/launch/game_window_placement.{h,cpp}`), and pinned `Platform.dll` / `Spooge.dll` patching (`src/adapters/dow2/runtime/services/background_focus_guard.{h,cpp}`, inactive on ordinary player launches).
- **Memory safety guards (`adapters/dow2/runtime/game_image/native_memory_guard.h`):**
  - Use `PageExecutableInImage` (verifies `MEM_COMMIT`, `MEM_IMAGE`, `AllocationBase == imageBase`, and execute protection), `RangeReadable`, `PageCovers`, `PageWritable`, and `CopyCString` / `CopyWideString`. The string and range helpers query `VirtualQuery` once per virtual-memory region rather than per byte in hot paths, preventing page-straddle faults and unbounded reads.
- **SCAR injection & `dataCRC` split:**
  - `LSS` hooks `SimEngine`'s `Scar::StartScript` IAT slot (`0x00F8816C` called from `0x00427ABE`) in `match_mission_bridge.cpp` and loads compiled SCAR/Lua buffers (`ai_companion_tactics_scar.h` + `configured_loadout_scar.h`) straight into the `LuaConfig` `lua_State` after `SOLO`/`AI` gating — leaving `LSS.sga` free of `.scar` overrides so `VANILLA` `dataCRC` parity stays untouched.
  - `LSSFS` keeps zero `survive` `.scar` files AND zero `.rbf` attribute files in `LSSFS.sga` (`DATA` TOC only), and `LSSFS.module` (`transform_lssfs_direct`) leaves `[attrib:common]` byte-identical to stock `finalstand.module` — preserving 100% stock Final Stand `dataCRC` and `GetSyncToken` parity for `FINAL STAND` online play. Mission Lua embeds in `final_stand_mission_lua.generated.h` (`final_stand_mission_lua.cpp`), the 4 summon HUD portraits (`fs_nightbringer`, `tau_kroot`, `necron_immortal`, `necron_warrior`) and Ranger squad-tab `SquadUIExt::decorator_name` overrides are applied in memory after `PropertyBagGroupManager::LoadAll()` completes (`final_stand_summon_portraits.cpp`), the 7 broken/empty Necron `Wargear` icon paths (5 legacy diadems including `Monolithic Diadem`, `Raiment of the Overlord`, and `nec_flayed_mantle`) are restored in memory to their stock `005_data.sga` / `content_data.sga` paths post-`LoadAll()` (`final_stand_wargear_icons.cpp`), and native Final Stand `.pak` arenas stage cleanly into isolated `folder.01 = LSSFS\Data` (`final_stand_native_map_stage.cpp`) while `lssfs-local` `DATA`-only assets (`nightbringer.motiontree` `sfx_idle` audio, summon `.dds` textures, debrief portraits, decorators, ability icons, and local arenas) ship inside `LSSFS.sga` in `[data:common]`.
- **Scaleform / AVM1 patching model:**
  - *Additive `DoAction` splicing* (`hero_movie_splice.py`, `party_movie.py`, `inventory_movie.py`, `matchmaking_movie.py`, `final_stand_lobby.py`): compiles modular AS2 (`assets/{shared,final_stand}/ui/*.as`), splices AVM1 bytecode cleanly, preserves original SWF tag ordering, and verifies a byte-exact preimage inverse back to the donor.
  - *Isolated FFDec XML roundtrip skin transplant* (`hero_level_skin.py`, `matchmaking_movie.py` scroll stage): extracts a pinned character-ID closure (e.g., compact dropdown/scrollbox definitions), remaps IDs past existing movie characters to avoid collisions, and splices only the resulting definitions and exports.

---

## Detailed Internals & Contracts

<details>
<summary>Runtime Component Tree & Launcher/Installer Lifecycle</summary>

```text
LssLauncher.exe / LssFsLauncher.exe     desktop window from ZIP or mod folder
  |-- portable install transaction      atomic install, update, repair, keep/delete INI
  |     `-- ConfigurationService        validates, creates, or preserves INI
  |-- DOW2.exe                          Retribution (-modname LSS) or Final Stand profile
  `-- built-in bootstrap loader         verifies DOW2.exe, loads runtime DLL, awaits Ready
        `-- LSS.dll / LSSFS.dll         process-lifetime runtime image
              |-- Runtime host          startup ordering, status, game-build checks
              |-- ConfigurationService  serialized UI/engine settings owner
              |-- Validate caller gate  required readiness + optional developer probes
              |-- Screen adapters       lobby, hero_selection, wargear, loading, results
              |-- Match runtime & HUD   frozen participants, XP suppression, HUD level
              `-- Coordinator & drafts  SessionCoordinator, SessionPublisher, EditorDraftOwner
```

- Launchers check for pending settings recovery before starting the game and wait for self-exit during installed uninstall.
- Both runtimes share `adapters/dow2/ui/results/` (`CaptureLocalLastStandDebrief` / `ShowLocalLastStandDebrief`) to render local participant results without altering official XP.
- **LSS progression protection:** guards score, XP tasks, match reporting, and profile saves from Start through editable lobby return (`VANILLA` remains untouched).
- **LSSFS progression & scenario binding:** maps lobby map index to playable `.pak`/scenario records, binds the host's blueprint loadout and frozen companion tuple via mission Lua, and suppresses wave/completion XP only while the bound local scenario generation matches.

</details>

<details>
<summary>Per-Module Presentation & Adapter Ownership</summary>

- **`lobby_mode_selection`:** Owns global selector labels (`VANILLA`, `SOLO`, `AI`), legacy mode mapping, effective mode logic, and populate/mirror/readback rules via synchronous per-call ports. Form tokens do not prove readability; reentrancy, thread, and native image guards stay in the native caller.
- **`companion_slot_controls`:** Owns slot item vectors (`AI_RANDOM`, `AI_CUSTOM`, `EMPTY`, `OPEN`), per-slot population witnesses, and readback checks. After populate and mirror settle, changed companion kind/level pairs commit via `ConfigurationService` before preview publication (200 ms poll interval).
- **`lobby_text_catalog`:** Owns process-lifetime localized string buffers, resource IDs, fallbacks, and one-attempt state; native UTF-16 lookup and movie invocation stay behind caller guards.
- **`companion_lobby_loadout_presentation`:** Owns copied physical-cell loadout views and resolves hover descriptions against published session generations while borrowing native pointers synchronously.
- **`hero_gear_edit`:** Owns slot-aware detached wargear eligibility, two-handed/single-handed toggling, and starter restoration shared across host and companion detached inventory sessions.
- **`hero_selection_roster_identity`, `native_hero_roster` & `hero_selection_roster_rows`:** Own the generation-tagged eight-hero filename-to-PBG join and row copy validation shared by LSS and LSSFS (values are identity tokens, never native lifetime guarantees).
- **`local_match_map_selection`:** Owns captured local map identity, readiness, application, and readback verification.
- **`lobby_return_lifecycle`:** Owns debrief and Game Stop witnesses to re-arm editable lobby state after match completion without retaining per-call ports.
- **Public lobby invite links & IPC (`core/network/` + `adapters/dow2/network/lobby_invite_ipc_server` + `launcher/launch/lobby_cold_join.h`):** Parses and formats canonical 32-bit `platformLobbyID` links (`dow2lss://`, `dow2lssfs://`, `https://...#<8hex>`, raw 8-hex), handles per-PID named-pipe warm and cold-start joins from the Main Menu or Lobby via `WorldwideInvitationService` (`manager+0x1C10`) — cold launches omit `+connect_lobby` and poll the runtime pipe with cooperative shutdown cancellation until `online_compatibility_identity` and Relic Online login are ready — and surfaces a non-blocking Scaleform OK modal (`FEMessageBoxManager` `0x01090B80`/`0x01090B94` via `ui/controls/native_message_box`) when `OnInvitationEvent` (`0x0045CCFB`) reports a stale or paused lobby. Development-only IPC opcodes (`0xFE`/`0xFD`) compile out cleanly unless `LSS_ENABLE_DEVELOPMENT_PROFILE=ON`.
- **Reversible RelicLink pause/unpause & `SOLO -> AI` arrival (`open_party_sync` + `lobby_invite_ui_state`):** Continuously evaluates host pause state on every lobby tick (never paused when `member_count == 1`; paused to `platformlobbyID = 0` via `0x005E7C20` `WorldwideUpdatePlatformLobbyIDAsync` + `0x00558E00` `AsyncJobDriver::StartDynamic` under `manager+0x10C` when `member_count >= 2` fills all joinable seats; unpaused back to `original_lo32` when a seat opens), permanently rotates the Steam lobby only on match `Start`, and transitions `SOLO -> AI` on 2nd-human arrival while deferring UI rewrites cleanly behind active Hero/Wargear modal editors in both `LSS` and `LSSFS`.

</details>

<details>
<summary>Hero, Wargear & Resource Data Owners</summary>

| Owner | Data Domain |
| --- | --- |
| `core/model/heroes/hero_identity.h/.cpp` | Standalone hero IDs, settings tokens, blueprint paths, portraits |
| `core/model/wargear/gear_catalog.h/.cpp` | Gear unlock level, slot cell class, and compatibility rules |
| `adapters/dow2/ui/lobby/party/lobby_party_resources.h` | Shared neutral portrait/wargear textures for lobby cards |
| `adapters/dow2/runtime/services/companion_loadout_resources.h/.cpp` | Verified embedded companion art and cell snapshot loaders |
| `cmake/GenerateUnifiedResources.cmake` | Build-time generated C++ art expectation header (`companion_expected_art_by_ordinal.inc`) |
| `adapters/dow2/ui/hero_selection/roster/{hero_selection_roster_identity,native_hero_roster,hero_selection_roster_rows}.h/.cpp` | Native roster row capture, validation, and PBG join |

- Native roster indices, mission ordinals, and physical gear cells live in separate domains and translate explicitly across adapters.
- Engine adapters read definitions under verified game-build guards, rejecting unmapped items rather than inferring unlock levels from visuals. Runtime item checks validate native items against the independent immutable expected-art table.

</details>

<details>
<summary>Session Coordinator, Drafts, Projection & Provider Leases</summary>

- **`SessionCoordinator` & `EditorDraftOwner`:** `Back` retains the draft; `Cancel` discards it only after native editor cleanup finishes cleanly (with retry without re-saving); `Ready` captures required native values, commits configuration, and publishes an immutable snapshot via `SessionPublisher`.
- **`companion_ready_settings`:** Performs copied snapshot readback, candidate merge, native gear/paint validation, and expected-revision commit using borrowed ports without owning persistent state.
- **`host_editor_draft`:** Owns separate `SOLO` and `AI` host edit drafts keyed by mode, hero, and generation (`Back` retains; `Ready` commits; `Cancel` discards).
- **`level_gear_normalization` & `settings_values`:** Enforce deterministic downlevel gear replacement and exact host/companion persisted readback comparison.
- **`companion_settings_projection`:** Projects companion profiles into session tuples under the shared whole-profile absence rule.
- **`MatchRuntime` & leases:** Binds frozen participant tuples checked against live engine rows at spawn. Runtime provider leases cover active calls, close admission on failure, drain safely outside `DllMain` loader locks, keep unhook-unsafe patches pinned rather than faking teardown, and avoid waiting during process detach.

</details>

<details>
<summary>Final Stand (LSSFS) Native C-API Contracts (LssFs*V1)</summary>

- **Hero editor progress & callbacks:**
  - `LssFsResolveHeroProgressV1` joins an observed hero selection by blueprint and PBG, returning authored XP thresholds, next reward metadata, and matching native item IDs.
  - `LssFsDecodeHeroEditorCallbackV1` decodes and validates level-selection and reward-hover callbacks against fresh editor state on the UI thread.
  - `LssFsResolveHeroWargearLevelV1` resolves earliest normal unlock levels and native prestige requirements against the hero's Final Stand catalogue.
  - `LssFsPrepareHeroEditorLevelSelectionV1` & `LssFsConfirmHeroEditorLevelSelectionV1` validate a level change against retained/default gear (`LastStandRoster` + native loadout checks) and confirm movie acknowledgement for the matching `(owner, hero, displayedLevel)`.
- **Mission loadout, local start & mission binding:**
  - `LssFsPrepareCompanionMissionLoadoutV1` projects AI squad blueprints and cell-ordered wargear paths formatted for Final Stand's LuaConfig string table.
  - `LssFsReadLocalStartSelectionV1` verifies matchmaking Start mode and map index; `LssFsPublishLocalCompanionPlanV1` freezes the validated party plan.
  - `LssFsBindLocalCompanionMissionV1` registers the LuaConfig callback against mission state/generation/host ID; `LssFsTakeLocalCompanionPlan` consumes the plan once (`Cancel` retires pending generations).
  - At Start, `RANDOM` draws from the heroes enabled in the stock Final Stand selector. It pairs the selected squad with gear from that hero's Final Stand unlocks, using the companion editor's equipment rules. The mission receives both together. In `OPEN`, the host and guest derive the same loadout from the host's match data.
  - A bound party skips `EMPTY` seats, uses its heroes for doppelgangers and suppresses initial and wave XP. An unbound match uses the stock Final Stand party and XP rules.

</details>

<details>
<summary>Configuration Defaults, Embedded Tables & Verification Scope</summary>

- **`LSS.ini` / `LSSFS.ini`:** Startup captures an immutable snapshot copy for background callbacks; UI/engine edits serialize through one owning thread (`ConfigurationService`). `VANILLA` and `FINAL STAND` ignore mod host-profile overrides while preserving user config across upgrades (no silent future-schema rewrites).
  A CUSTOM companion remembers a stock chapter by its game identifier and a player-created scheme by its Army Painter name. The native adapter resolves the current row within the hero’s race. Army Painter owns the colours and badge.
- **Optional diagnostics (`[diagnostics]`):** Release builds seed `logs`, `tracing`, and `developer_probes` `0` (`OFF`); explicit development setup profiles seed them `1` (`ON`) only when creating new settings. Required validation, safety, readiness, and recovery operate independently of logging.
- **Embedded data & verification:** Companion art and cell tables are required hash-verified data embedded into `LSS.dll` (see [Packaging Hub](../../packaging/README.md) and [Provenance](../legal/PROVENANCE.md)). Code checks verify PE32/i686 calling conventions, byte pins, fail-closed refusals, and memory lifetimes; 2-PC real-peer `OPEN` networking and stock online compatibility are live-verified for `LSS` and `LSSFS` (3-PC live acceptance awaits a third test machine). See [Native Build](BUILD.md) and [Launcher Packages](LAUNCHER_PACKAGE.md).

</details>
