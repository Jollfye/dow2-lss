# Last Stand Settings & Persistence

`ConfigurationService` is the single process-wide owner of `LSS/LSS.ini` only, implementing atomic revision-checked commits, crash recovery via `LSS-CONFIG-2` journals, Windows path/handle validation, and per-group quarantine. (`LSSFS/LSSFS.ini` has its own independent persistence module documented below and shares only low-level INI/paint helpers.)

```mermaid
stateDiagram-v2
    [*] --> Unloaded
    Unloaded --> CONFIG_ABSENT : "Load() file missing"
    Unloaded --> CONFIG_OK : "Load() valid snapshot"
    Unloaded --> CONFIG_RECOVERY_REQUIRED : "Load() stray journal or temp"
    CONFIG_RECOVERY_REQUIRED --> Unloaded : "Recover() outside loader lock"
    CONFIG_ABSENT --> Prepared : "PrepareCommit()"
    CONFIG_OK --> Prepared : "PrepareCommit()"
    Prepared --> Staged : "StageCommit()"
    Staged --> Published : "PublishStaged()"
    Published --> CONFIG_OK : "FinishStaged() retires journal"
    Staged --> CONFIG_OK : "AbortStaged() clean rollback"
    Published --> CONFIG_RECOVERY_REQUIRED : "Partial failure keeps journal"
```

- **Build dependencies:** Compile `config_service.cpp`, `settings_codec.cpp`, [`src/utils/windows_sha256.cpp`](../../utils/windows_sha256.cpp), `hero_identity.cpp`, and `gear_catalog.cpp` with `advapi32`.
- **Mutual exclusion & thread model:** Keep installer and game runtime mutually exclusive. Serialize all calls (including `snapshot()`) on one owner; background callbacks read immutable startup copies or published session snapshots, never concurrently read the live service reference. Native game saves (`LastStand.sav`) are neither inputs nor outputs here.

---

<details>
<summary>Windows Path, Ancestor Handle & Reparse-Point Safety</summary>

- Accepts only absolute UTF-8 Windows paths; device paths (`\\.\`, `\\?\`), alternate data streams, `.`/`..` dot segments, and any reparse-point or symlink component are refused.
- Opens ancestor directories and the final settings leaf one component at a time relative to held handles (`OBJ_DONT_REPARSE`, no delete sharing).
- During writes, the exclusively held journal keeps the final parent directory non-empty across pathname renames.
- Locked, unreadable, oversized, or unsafe files never count as fallback defaults. Unexpected `.lss-journal`, `.lss-backup`, or `.lss-tmp` files trigger `CONFIG_RECOVERY_REQUIRED`.
- Invoke `Recover()` explicitly outside loader locks and retry `Load()` before reading or writing preferences (Setup invokes recovery automatically before changing settings).

</details>

<details>
<summary>LSS-CONFIG-2 Journal, Staged Commit & Visibility Gap</summary>

- **Commit stages:**
  1. `PrepareCommit`: serializes candidate with expected revision and observed preimage identity.
  2. `StageCommit`: writes and holds `.lss-journal` (`LSS-CONFIG-2` with parent/journal/old/staged file IDs, byte sizes, and SHA-256 hashes) plus staged `.lss-tmp`, flushing both before rename.
  3. `PublishStaged`: promotes verified bytes via non-overwriting renames (`AbortStaged` restores preimage or preserves artifacts if destination changed externally).
  4. `FinishStaged`: retires preimage/backup and journal, then advances the service revision.
- **Visibility gap & recovery guarantees:** Replacing an existing file with two non-overwriting renames leaves a tiny visibility gap; interrupted `LSS-CONFIG-2` states either roll back cleanly (if old object remains) or keep the verified new object (after old object retirement). Corrupt/unknown/`LSS-CONFIG-1` journals are preserved untouched and refused.
- Recovery re-verifies every held parent, journal, destination, temp, and backup ID/hash before acting and never deletes or overwrites unexpected foreign files.
- **Identical-byte optimization & durability limits:** Ordinary `Commit()` accepts identical-byte external replacements between `Load()` and `Commit()`, whereas the explicit prepared API strictly enforces the original observed file ID. Writes use write-through handles and `FlushFileBuffers` (sudden power-loss filesystem ordering remains platform-dependent).

</details>

<details>
<summary>Cross-Process Mutex & Thread Affinity</summary>

- Mutations and checked loads nonblockingly acquire `<root>\LSS\LSS.ini`'s checked-root mutex (matching the installer's mutex name and recursive same-thread behavior).
- Active staged plans hold the mutex across steps on one thread and refuse cross-thread operations; destroying a live stage on the wrong thread leaks the handle intentionally rather than corrupting shared state, leaving artifacts for explicit recovery.

</details>

<details>
<summary>LSS.ini V1 Schema, Defaults, Origins & [lss-invalid-v1] Quarantine</summary>

- **INI layout (`LSS/LSS.ini`):** `[lss] version=1`, `[lobby] global_mode=VANILLA|SOLO|AI` + `native_ai_hero_stage=0|1`, `[diagnostics] logs=0|1`, `tracing=0|1`, `developer_probes=0|1` (plus optional dev-only `LobbyInviteBaseUrl=<http(s)://...>` validated by `lobby_invite_base_url.h`), plus `[ai]` companion slots (`EMPTY|OPEN|AI_RANDOM|AI_CUSTOM`) and eight per-hero profiles.
- **Defaults & future versions:** Release builds default diagnostics to `0` (`OFF`) and ignore `LobbyInviteBaseUrl` (honored only when built with `-DLSS_ENABLE_DEVELOPMENT_PROFILE=ON` for local/tunnel bounce testing); development setup enables diagnostics only on fresh creation. [Checked reference `LSS.ini`](../../../packaging/config/LSS.ini) illustrates release defaults (not bundled in ZIPs or read by Setup). Unknown future versions stay read-only and are never silently rewritten.
- **Validation, `OPEN` promotion & origins (`LastStandSettingsOrigins`):** Companion tuples validate via catalogue rules and synchronous native callbacks (`RevalidatePending` rechecks without disk I/O). Absent native providers mark groups `CONFIG_PENDING` (never Ready or fallback deletion); invalid scalar levels clamp to safe defaults on load and normalize on commit. Host selection is never overwritten by config. Programmatic `SOLO -> AI` / `OPEN` promotion on guest arrival (`KeepJoinedPlayersOpen`) persists `companions[slot].kind=OPEN` while keeping saved `AI_CUSTOM` hero builds and `SOLO` host profiles intact.
- **Quarantine (`[lss-invalid-v1]`):** Records invalid hero/gear/paint groups; masks quarantined groups even if contradictory normal keys exist, surviving unrelated commits until replaced by a complete natively validated update.

</details>

<details>
<summary>LSSFS.ini Persistence Schema & Atomic Replacement (final_stand_settings.cpp)</summary>

- **Ownership & shared helpers:** [`final_stand_settings.cpp`](../../variants/lssfs/runtime/final_stand_settings.cpp) owns `LSSFS/LSSFS.ini` directly (without `ConfigurationService`, `LSS-CONFIG-2` journals, or `[lss-invalid-v1]` quarantine) and reuses only `ini_reader.h` and `paint_scheme_ini.h`.
- **Schema versions (`[lssfs] version=1..5`):**
  - `1` (`kLobbyVersion`): `[lobby]` (`mode=FINAL_STAND|SOLO|AI`) and `[companion.1]` / `[companion.2]` (`kind=EMPTY|RANDOM`, `level=1..20`).
  - `2` (`kHostProfileVersion`): `[host.N]` profiles (`mode=SOLO|AI`, `hero`, `level=1..20`, `gear.1`..`gear.7`).
  - `3` (`kCompanionLoadoutVersion`): `CUSTOM` companion kind, `[companion.N]` `hero` selection, and `[companion.N.loadout.M]` (`hero`, `level`, `gear.1`..`gear.7`, `paint_race`, `paint_ordinal`, `paint_def`).
  - `4` (`kOpenSlotVersion`): `OPEN` companion slot kind.
  - `5` (`kPaintSchemeVersion`): optional `paint_scheme=` text on companion loadouts, plus optional `[diagnostics] LobbyInviteBaseUrl=<http(s)://...>` (validated up to 127 chars and ignored in release builds).
- **Atomic write & forward compatibility:** `SaveFinalStandSettings` preserves any higher existing version (`1..5`), writes the full file to `<path>.<pid>.<tid>.<tick>.tmp`, flushes via `FlushFileBuffers`, re-verifies the on-disk schema version did not change while staging, and replaces atomically with `MoveFileExW(..., MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING)`. Unknown versions `> 5` return `FutureVersion` and stay read-only. Guest arrival in `SOLO` adopts and persists `AI` mode plus promoted `OPEN` slots without overwriting saved `CUSTOM` companion builds or `SOLO` host profiles.

</details>
