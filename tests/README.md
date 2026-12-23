# Testing LSS and LSSFS

Start with the player action that can fail. Prioritize lost settings, a blocked Start, or the wrong hero or gear entering a normal match. Put the regression at the lowest level that can observe that failure. For a defect spanning two systems, also check what crosses the boundary.

| Layer | What it proves | Examples in this tree |
| --- | --- | --- |
| Rules and transformations | A known input produces the expected selection, level, equipment or resource | C++ tests under `core/` and `lobby/`, Python tests of roster generation and locale data |
| Offline integration | Several product components agree on the same player state | Disk-backed settings reload, hero-editor Ready and Cancel callbacks, guest lobby projections, Lua receiver and mission fixtures |
| Game acceptance | The game displays or applies the result during play | A focused run of the affected variant, a visible lobby or inventory readback, or a host and guest observing the same match |

### Choosing a regression

Group equivalent inputs into parameterized cases. Use boundary values for levels or health thresholds, decision tables for competing actions, and short state sequences for Ready, Cancel, target loss or a second match. At integration boundaries, exercise the real callback signature and assert the observable result. Retain a case when it detects a distinct failure. Consolidate duplicates once the remaining tests cover their behavior. Reserve game smoke tests for an ordinary journey and details such as rendering and sound.

| Player risk | First checks | Evidence for feature acceptance |
| --- | --- | --- |
| Settings disappear after Ready or a restart | `host_editor_draft` or `companion_ready_settings`, then `config_persistence` for a real disk round trip | Reopen the affected hero in the same mode and check a different mode retained its own profile |
| Wrong weapon after changing level | `hero_gear_edit` and `level_gear_normalization` cover eligibility. `config_persistence` reopens the LSSFS host profile. The Final Stand mission fixture checks all seven equipment cells supplied for a SOLO host | Compare the saved loadout with the gear worn by the spawned hero, including after Back |
| Wrong hero or an ordinary party cannot Start | `session_rules`, `match_runtime`, and the affected Lua mission fixture | Start the affected party and identify its heroes during loading and in the match |
| Guest sees stale gear or Ready | `guest_lobby_projection` and the relevant editor or slot control | Compare host and guest after an edit, Cancel and Ready |
| Installer loses settings during replacement | Run the affected `launcher_install_lss` or `launcher_install_lssfs` case. It checks exact INI bytes after repair, update, removal and reinstall | Repeat with the packaged launcher in a disposable installation |
| Invite link fails to join, pause/unpause, or escalate `SOLO -> AI` | `lobby_invite_link`, `lobby_invite_ui_and_config`, `open_party_sync`, `uri_protocol_and_join`, and `test_lobby_copy_link_button.py` | Click Share `<` in `OPEN`/`VANILLA`, test cold/warm URI join and RelicLink pause (`Lobby Unavailable`) -> unpause -> `Start` rotation |

Add a negative case when it changes the outcome a player would experience, such as Cancel after editing. A new race, hero or mode merits its own fixture when it has different data or behavior. Use a small authored fixture for portable tests and record native observations separately. A local replay can verify the data sent to the engine. Rendering, audio and physical peer delivery require the relevant game observation.

### Native checks in Windows CI

The complete runner registers 40 default CTests with a writable persistence fixture (39 native C++ suites totaling 821 cases plus the unified `lua_mission_suites` C++ + embedded Lua 5.1 runner covering 86 cases across all 6 Lua suites when `LSS_ENABLE_ALLURE=ON`, totaling 907 CTest cases, plus a conditional CTest, `final_stand_host_equipment_roster`, adding 16 full-roster cases when `-DLSS_FINAL_STAND_ROSTER_DIR` is supplied). Every native suite also builds cleanly without GoogleTest/Allure under `LSS_ENABLE_ALLURE=OFF` (`-fno-exceptions -fno-rtti`) for `lss-native-lint-context`. A unit (`module`) test here exercises one set of rules or one component with supplied inputs; an `integration` test crosses into another product component, a real file, or the Windows runtime. The table groups each C++ executable by its principal assertion. [CTest declarations](../CMakeLists.txt)

| Layer and subject | CTest names | Observed boundary |
| --- | --- | --- |
| Unit · party and loadout rules | `session_rules`, `match_runtime`, `hero_gear_edit`, `level_gear_normalization`, `twin_linked_preview`, `final_stand_host_equipment` | Party composition and Start eligibility, frozen identity and draws, equipment cells, level changes, Twin-linked weapon mapping, Final Stand weapon placement and requirement compatibility |
| Unit · edits and saved data | `editor_draft`, `host_editor_draft`, `companion_ready_settings`, `companion_settings_projection`, `config_contract` | Staging, Ready, Cancel, profile isolation and INI codec round trips in memory |
| Unit · lobby controls and cards | `lobby_mode_selection`, `companion_slot_controls`, `guest_lobby_projection`, `companion_lobby_loadout_presentation`, `lobby_rank_emblem`, `lobby_text_catalog`, `lobby_invite_ui_and_config` | Menu selection and callback order, guest row and equipment values, 12-hero level rank gem/badge formatting and host row publication, text lookup and fallback, Share button visibility, `SOLO -> AI` guest-arrival transitions, deferred modal-editor pause inputs, and dev-only base URL override rules |
| Unit · native adapter inputs | `hero_selection_roster_identity`, `local_match_map_selection`, `lobby_return_lifecycle`, `native_lobby_wargear_hover` | Copied hero rows, chosen map, debrief and stop signals, emitted hover callback bytes |
| Integration · editor and native adapters | `host_native_editor`, `host_fscommand_replay`, `native_last_stand_party_snapshot`, `native_ui_stub_page_search` | Editor coordinator and draft, callback execution in a fixture process, party reads from fixture memory, Windows page allocation |
| Integration · party state | `open_party_sync` | Local host and guest state machines exchange captured messages, advance through Ready, countdown and cancellation, and execute reversible full-lobby invite pause/unpause and Start-only Steam lobby rotation |
| Integration · files and launcher components | `config_persistence`, `launcher_version`, `launcher_update`, `install_primitives` | Real INI writes, recovery and reload, descriptor version reads, GitHub Release self-update verification/ZIP extraction/rollback, manifests, path encoding and file hashing |
| Integration · installer lifecycle | `launcher_install_lss`, `launcher_install_lssfs` | Real installer API and filesystem. Authored payloads cover fresh install, repair of missing and changed translations, update, both settings-removal choices (including staged `LSSFS\Data` removal in `LSSFS`) and reinstall for each variant. |
| Unit & Integration · invite links & URI protocol | `lobby_invite_link`, `uri_protocol_and_join` | Canonical link/code parsing & formatting, zero-restart and cold-start named-pipe IPC roundtrips (without `+connect_lobby`, including cooperative launch-wait shutdown cancellation and release rejection of dev opcodes), readiness gate, pause/rotation rules, and per-user `HKCU` URI handler registration & ownership-safe removal |
| Unit & Integration · Final Stand runtime parity | `final_stand_summon_portraits`, `final_stand_wargear_icons`, `final_stand_native_map_stage` | In-memory `SimEngine.dll` `SquadUIExt::icon_name` / Ranger `decorator_name` patching & `Wargear` `+0x25C` Necron icon overrides with atomic fail-closed guards; raw Final Stand `.pak` staging into isolated `LSSFS\Data` for all 16 native maps, allowlist/CRC32/duplicate/reparse guards, and cleanup |
| Unit · online compatibility | `online_compatibility_identity` | Checks local and vanilla compatibility guard tokens, patch-signature identity and online isolation |

### Python and Lua in Windows CI

The packaging runner executes via `pytest` when installed (with pure-`unittest` fallback otherwise) and currently runs **14 suites (103 parameterized tests)** in one process. Ruff (`0.17.3`) is a separate static check. [Python discovery](packaging/run_all.py) · [CI workflow](../.github/workflows/offline-ci.yml)

#### Python packaging suites (14 suites, 103 tests)

| Suite | Layer and assertions |
| --- | --- |
| [test_allure_summary.py](packaging/test_allure_summary.py) | Unit. Checks polyglot `allure-results` rollups by pyramid layer/runtime/epic, failure table escaping and `--max-failures` capping, and GitHub Actions `executor.json` metadata emission. |
| [test_final_stand_random_roster.py](packaging/test_final_stand_random_roster.py) | Unit. A small selector fixture checks playable heroes and preservation of the existing RANDOM order. |
| [test_final_stand_host_equipment_rules.py](packaging/test_final_stand_host_equipment_rules.py) | Unit. Synthetic RBF attribute fixtures check weapon slot mapping (`PrimaryWeapon` / `OffhandWeapon`) and full equipment requirement encoding. |
| [test_final_stand_lobby.py](packaging/test_final_stand_lobby.py) | Unit and SWF integration. Checks `Receive_SetDropDownSelection` emits `OnLssFsNativeMapSelected` strictly for `dropDownIndex == 0` with early-return ordering and zero constant-pool refs, and verifies derived Final Stand lobby output when local donors are present. |
| [test_final_stand_nightbringer.py](packaging/test_final_stand_nightbringer.py) | Unit and archive rules. Checks unified `LSSFS.module` stock `[attrib:common]` parity and `[data:common]` `LSSFS\Data` + `LSSFS.sga` ordering, SGA5 `Buffer` (`512`) vs `Stream` (`256`) compression rules, and (when local Final Stand donors are present) `DATA`-only Nightbringer `sfx_idle` motiontree, 9 summon portrait/tab DDS textures, and zero `ATTRIB` TOC / `.rbf` overrides. |
| [test_final_stand_tank_and_scenarios.py](packaging/test_final_stand_tank_and_scenarios.py) | Unit and asset integration. Checks scenario safe `Marker_FromName`/`EGroup_FromName` wrappers, shared `ai_companion_tactics_scar.h` hash parity, and Final Stand mission overlay injection. |
| [test_lint_modes.py](packaging/test_lint_modes.py) | Unit and tool integration. Checks argument routing, failure propagation and compile-database selection. Tool invocations in routing cases are simulated. |
| [test_lobby_copy_link_button.py](packaging/test_lobby_copy_link_button.py) | Unit and SWF integration. Verifies native-housed Share (`<`) button artwork (with fail-closed missing-housing guard) and AVM1 click/hover/copied handlers across 10 locales, `LSS` Row 3 vertical axis alignment (`ty=5655`), `LSSFS` `DefineSprite 142 -> 1132` deduplication, `DefineScalingGrid` guards, and negative controls. |
| [locale_catalogs_test.py](packaging/locale_catalogs_test.py) | Resource integration. Matches catalogue IDs, locale order, encoded bytes, 10-locale Start/prompt parity, C++ `lobby_text_catalog` fallback parity, and launcher staging across both variants. |
| [test_native_binaries.py](packaging/test_native_binaries.py) | Binary validator unit suite. Uses synthetic PE32/PE32+ images in memory to check x86 verification, GCC runtime rejection, System32/API-set resolution and export guards. |
| [test_native_hooks.py](packaging/test_native_hooks.py) | Static hook and ABI contracts. Verifies all **38 shipped hook windows** (including `invite_event_notify` at `0x0045CCFB`, `countdown_skip` at `0x004491C9`, and `hud_scale_clamp` at `0x00B7C1F0`) are declared in source, pairwise disjoint and clear of Final Stand hooks; checks **165 `k*Va`/`k*Bytes` byte pins** (including `0x005E7C20`, `0x00558E00`, and `0x00451E56`), retired Start detour guards, the 116-byte GameStop stub, static + `--game-exe` verification of the `Spooge.dll` mip-clamp guard alongside `DOW2.exe`, and in-memory negative controls. |
| [test_adapt_version.py](packaging/test_adapt_version.py) | File integration. Inspects synthetic installations, archives and map caches for supported versions, changed content and bad inputs. |
| [test_public_repo_integrity.py](packaging/test_public_repo_integrity.py) | Repository contracts. Checks native recipe pins, architecture, paths, legal notices, versions, Markdown links and descriptor helpers. |
| [test_ui_typography_and_guest_rules.py](packaging/test_ui_typography_and_guest_rules.py) | Source, bytecode and Windows font-metric checks for level captions, guest controls, host ready-indicator tooltip AVM1 tails, slot rules, rank emblem Art/AS2 inverse, and Final Stand packaging. |

#### Lua 5.1 mission & simulation suites (6 suites, 86 scenarios)

All six Lua suites support dual execution: direct standalone `lua5.1.exe` execution with zero-overhead no-op Allure stubs, and GoogleTest + embedded Lua 5.1.5 execution (`lua_mission_suites` CTest) emitting rich Allure 3 steps and step-scoped JSON attachments.

| Suite | Layer and assertions |
| --- | --- |
| [configured_host_receiver_test.lua](packaging/configured_host_receiver_test.lua) | Mission integration & receiver rules (10 scenarios). Runs the standalone receiver against supplied player, squad and configuration callbacks. Checks loadouts, paint ownership, host-only/malformed payload boundaries and stale data across local and guest perspectives. |
| [test_final_stand_mission_overlay.lua](lua/test_final_stand_mission_overlay.lua) | Mission integration (9 scenarios). Exercises SOLO, CUSTOM, RANDOM, OPEN, `playerCount < 3` / duplicate `playerId` rejections and stock passthrough. CI uses the portable SCAR fragment; supplying the generated mission header also exercises the assembled player setup and AI assertions. |
| [test_final_stand_ork_tank.lua](lua/test_final_stand_ork_tank.lua) | Mission simulation (16 scenarios). Verifies `final_stand_mission_runtime.scar` safe wrappers, real extracted `SCENARIO_SAFE_LOOKUPS` lines from Python, and `final_stand_summoned_vehicles.scar` autonomous vehicle AI with player-order interrupt and resumption. |
| [test_ai_companion_tactics.lua](lua/test_ai_companion_tactics.lua) | Mission simulation (24 scenarios). Verifies `ai_companion_tactics.scar` DPS-aware revive commitment under fire, multi-AI coordination, victory point capture/defense, low-HP survival/retreat, target scoring, and toggled/active wargear ability usage across LSS and LSSFS. |
| [test_doppelganger_and_clones.lua](lua/test_doppelganger_and_clones.lua) | Mission simulation (9 scenarios). Verifies Wave 16/20 clone AI tactics (`wave_clone`), team-isolated revive/VP handling, `doppelganger_runtime.scar` nil-argument/non-hero/vehicle guards, enhanced attributes, and sorcerer-clone anti-loop guards. |
| [test_ability_mechanics.lua](lua/test_ability_mechanics.lua) | Mission simulation (18 scenarios). Verifies `ability_runtime.scar` co-op/caster/team/nil/protector-limit guards, `ability_targeting.scar` unit-type and empty-world bounds, and `ai_companion_tactics.scar` swap-pair gating and smart toggle hysteresis across LSS and LSSFS. |

### Parallel execution and focused entry points

CTest workers have separate processes. The descriptor and installer tests use process-specific directories. The persistence test creates a fresh child under its configured fixture root. Concurrent native runner invocations need distinct build directories. Python tests temporarily change process-wide arguments, import paths and mocks, so their runner executes them sequentially. Each Lua fixture runs in its own process. [Offline commands](../docs/developer/OFFLINE_TESTS.md)

An individual Python module such as [test_lint_modes.py](packaging/test_lint_modes.py) runs a subset of the same packaging assertions. Running `-Area Native -NativeTest config_persistence` invokes the persistence executable with a fresh fixture, and the executable also accepts a companion-kind-only option. The OPEN party fixture provides focused case groups and file-based palette handoff for replay. The version-adaptation suite already exercises the `--check-pins` path. Count a test once when the full and focused entry points call the same assertions.

### Local game-input, binary and asset checks

Checks that inspect proprietary game files, compiled release binaries or FFDec/Archiver tools are integrated into [the offline runner](../scripts/run_offline_checks.ps1) as explicit opt-in parameters:

- **Pinned executable hooks and ABI (`-GameExe`, optional `-CapstonePath`):** Validates SHA-256 and PE headers on a caller-supplied `DOW2.exe`, checks all discovered `k*Va`/`k*Bytes` pins against the binary, verifies Start/Debrief/GameStop ABI bytes (and Capstone instruction boundaries when Capstone is supplied) and runs image negative controls (`--selftest`).
- **Release binary PE32/import/export audit (`-Area Binaries -BuiltArtifactsDir`):** Inspects compiled `LSS.dll`, `LssLauncher.exe`, `LSSFS.dll` and `LssFsLauncher.exe` in pure stdlib to prove x86 PE32 format, zero MinGW runtime DLL dependencies, System32/API-set-only imports and absence of retired exports.
- **Asset, movie and UI archive chain (`-Area Assets` -> [assets/run_all.py](assets/run_all.py)):** Exercises all seven game-input producers (`test_art_producer.py`, `test_companion_art_generation.py`, `test_matchmaking_movie.py`, `test_hero_movie.py` with [hero_editor_lifecycle_fixture.js](assets/hero_editor_lifecycle_fixture.js), `test_party_movie.py`, `test_inventory_movie.py` and optional `test_ui_archive.py`), cleaning scratch directories automatically unless `-KeepAssetOutput` is passed.

### Adding and running checks

- Register new C++ cases with the test declarations in the root CMake project. An individual case can build and run by its CTest name.
- Place Python packaging suites in `tests/packaging/` and name them `test_*.py` or `*_test.py`. The public runner discovers them automatically. Both naming patterns share one Python process.
- Keep state local to each test. Storage integration uses a disposable fixture directory. The game runs separately from compilation and offline tests.
- During development, rerun the case that reproduces the bug and the closest unaffected control. For a finished feature, run complete offline CI and record the outstanding native or multiplayer observations.

### Allure reporting and living test documentation

When adding or updating Allure 3 instrumentation for C++, Lua 5.1, or Python suites, follow [Allure reporting rules](../docs/developer/ALLURE_REPORTING.md). Write all metadata, dual-audience descriptions (with multiline numbered `**Technical terms:**` glossaries), factual steps, expected-value leaf substeps, parameters, and step-scoped JSON attachments in English, and tag every test with `epic`, `feature`, `story`, and canonical pyramid `layer` (`module`, `integration`, or `system`).

Across the unified default offline run (`-Area All`), Allure collects **1010** test results spanning C++17 (`821`), Python (`103`), and Lua 5.1 (`86`), plus **16** conditional cases when `LSS_FINAL_STAND_ROSTER_DIR` is supplied. Default reports build in multi-file lazy-chunk mode (`singleFile: false` in `allurerc.mjs`); because browsers block `file://` CORS for `widgets/*.json`, view them over local HTTP with `-OpenAllure`, `allure open --host 127.0.0.1`, or `python -m http.server`, or pass `-AllureSingleFile` when a portable standalone `index.html` bundle is needed.

### Game acceptance

Use one short route for the behavior that changed. For a level or equipment fix, equip a known high-level item and an eligible low-level item. Lower the level, confirm, reopen the profile, and start the match. Check the replacement in its actual hand and the retained item in its original slot. For a RANDOM roster change, use the deterministic offline draw to cover every eligible hero. One observed match can then check the transition from lobby to loading to the hero that actually spawns.

Record the variant, build, steps, expected and observed result, and any boundary still awaiting a game or a guest PC. Repeat on the other variant when it uses a different catalogue, screen or mission adapter.

Public CI exercises the installer API with two authored releases and checks both the sibling variant’s settings and an unrelated save. For installation end-to-end, run the packaged launcher in a disposable root and check its actual archive, embedded payloads and user-facing management flow. Gameplay end-to-end requires a real launcher and game, a lobby action, loading and an observed match outcome. Multiplayer acceptance also requires observations from the participating PCs. [Launcher packages](../docs/developer/LAUNCHER_PACKAGE.md)

The Windows commands, tool requirements and build-directory options are in [Offline checks](../docs/developer/OFFLINE_TESTS.md).
