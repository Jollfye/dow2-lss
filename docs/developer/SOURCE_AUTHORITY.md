# Product source layout

This directory is the product authoring root. Edit source directly here; do
not create a second product source tree from generated output.

| Location | Responsibility |
| --- | --- |
| `src/core/` | Rules (`model/{heroes,wargear,rules}`), editor drafts (`editor/`), session state & frozen profiles (`session/profiles/`), and match state (`match/`) |
| `src/ui/` | Shared engine-independent screen presentation models (`lobby/`, `controls/`), including `guest_lobby_projection.{h,cpp}` |
| `src/adapters/dow2/` | Native game adapters: runtime (`runtime/{game_image,services}`), network (`network/{online_compatibility_identity,open_party_sync}`), match admission (`match_admission/`), mission/progression (`match/`), release `Validate` gate & diagnostics (`game_state/{validate_gate}`), and screen adapters (`adapters/dow2/ui/`) |
| `src/adapters/dow2/ui/` | Native form/movie bindings organized by screen: `controls/`, `hero_selection/{callbacks,roster,preview}/`, `loading/`, `lobby/{lobby_sync_controller.{h,cpp},controls,lifecycle,party,start}/`, `localization/`, `results/`, and `wargear/` |
| `src/variants/lss/`, `src/variants/lssfs/` | Variant-specific bindings in symmetrical screen subpackages (`runtime/{hooks,game_image}`, `lobby/{controls,lifecycle,party,start}`, `hero_selection/{host,companion,preview,progression,callbacks,roster}`, `wargear/{sessions,catalog,presentation}`, `loading/`, `match/{host,mission}`, `results/`) |
| `src/storage/config/` | INI, configuration and recovery |
| `src/storage/save/` | Native Last Stand profile storage |
| `src/utils/` | Shared utility functions with explicit platform names where needed |
| `src/core/network/` | Shared wire packet codecs, invite links & IPC protocol (`party_sync_protocol`, `lobby_invite_link`, `lobby_invite_ipc_protocol`, `lobby_invite_ipc_client`) |
| `src/launcher/` | Entrypoint (`LastStandLauncher.cpp`), desktop window (`window/`), game launch (`launch/`), and install transactions (`install/`) |
| `src/bootstrap/` | Process injector (`injector/`) and game/runtime verification (`verification/`) |
| `assets/{shared,last_stand,final_stand}/` | Common UI/SCAR/localization inputs, launcher artwork, documentation key art (`assets/shared/docs/`, master [hero_banner_full.png](../../assets/shared/docs/hero_banner_full.png) and cropped README banner [hero_banner.png](../../assets/shared/docs/hero_banner.png)), generated Retribution ability targeting data, and Final Stand resources |
| `cmake/`, `CMakeLists.txt`, `build.ps1` | Native build recipes |
| `packaging/{config,docs,movies,tables,final_stand,ui/{codec,lobby,hero,final_stand}}/` | Grouped UI movie, archive (`movies/ui_archive.py`), wargear table, INI/pin config, and Final Stand recipes |
| `scripts/` | Offline checks (`run_offline_checks.ps1`), version inspection (`adapt_version.py`), locale catalog builder (`lss_locale_catalogs.py`), background QA input helper (`bg_input.py`), game/scroll input packets (`game_inputs/`, `ui_scroll_inputs/`), and Python/C++ lint (`lint.py`) |
| `tests/{assets,controls,core,hero_selection,launcher,lobby,lua,match,network,packaging,storage,wargear}/` | Screen-grouped offline product regression checks |
| `docs/{player,developer,legal}/` | Player guide, developer build/architecture docs, and provenance ledger |

Generated headers, extracted game files, catalogs, binaries and package stages
are local outputs, not authoring sources. The normal build uses explicitly
supplied, supported inputs; see [build](BUILD.md) and
[resource preparation](ASSET_PREPARATION.md). Native image/ABI checks and
runtime behavior must be preserved when editing.
