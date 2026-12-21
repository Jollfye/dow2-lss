# Contributor guidance

Start with the [README](README.md), [player guide](docs/player/PLAYER_GUIDE.md),
[build guide](docs/developer/BUILD.md), [architecture](docs/developer/ARCHITECTURE.md)
and [provenance](docs/legal/PROVENANCE.md).

- Author product sources, build files, localization and packaging directly in
  this tree. Keep generated headers, extracted game material, tools, binaries
  and receipts in ignored output directories.
- Preserve the modular responsibilities of lobby, companion selection,
  loadout, session, loading and match. The normal release has one launcher EXE,
  one runtime DLL and one mutable user INI. Keep launcher presentation, local
  installation and native game start in their respective modules.
- Keep PE32/i686 ABI, native call and ownership rules, image and instruction
  guards, readiness and recovery. A build must not install or launch the game.
- Keep optional logs, tracing and developer probes off in release defaults.
  Required validation, readiness and recovery must work with diagnostics off.
- Preserve the host's actual selection, distinct companion identities, Back and
  Cancel behavior, supported settings and the uninstall keep/delete
  choice. Do not overwrite vanilla archives or modify Steam.
- Prioritize common actions that can lose settings, block Start or equip the wrong hero. Use the [test pyramid and scenario matrix](tests/README.md) to choose a portable regression and a check at the affected boundary.
- Run focused checks for the changed boundary and report their scope. A native
  build, asset reconstruction, package verification and game behavior are
  separate results. Follow [standalone checks](docs/developer/OFFLINE_TESTS.md),
  [build](docs/developer/BUILD.md),
  [Allure reporting rules](docs/developer/ALLURE_REPORTING.md), and
  [background live QA](docs/developer/BACKGROUND_QA.md).
- When authoring or updating Allure-annotated tests (`module` / `integration` /
  `system`), write all descriptions, steps, parameters, and attachments in
  English, state expected values in leaf assertion substeps, scope attachments
  to steps, avoid manual step numbering, and format technical glossaries as
  numbered Markdown lists per [Allure reporting rules](docs/developer/ALLURE_REPORTING.md).
- Supply supported game inputs and external tools explicitly. Do not treat an
  input pin, a local build, or the project [GNU General Public License v3.0](LICENSE) as permission
  to redistribute game-derived or third-party material. See
  [Third-Party Notices](THIRD_PARTY_NOTICES.md) and [Provenance](docs/legal/PROVENANCE.md).
- 2-PC real-peer OPEN joining and stock online compatibility are live-verified
  for LSS and LSSFS; 3-PC live acceptance (OPEN + OPEN) remains pending a third
  test machine — do not describe 3-PC live runs as proven.
