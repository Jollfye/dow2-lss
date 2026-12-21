# Allure Reporting & Living Test Documentation Rules

This guide defines the mandatory conventions for annotating automated tests and generating **Allure 3** reports for `public/`. Follow these rules alongside [Contributor rules](../../AGENTS.md), [Product tests](../../tests/README.md), and [Offline checks](OFFLINE_TESTS.md).

---

## 1. Purpose & English-Only Policy

- All Allure metadata (`epic`, `feature`, `story`, titles), `description` blocks, `step` names, visible `parameter` names/values, attachment names, JSON payload keys, and fixture titles in `public/` MUST be written in **clear, natural English** (`reportLanguage: "en"`).
- Treat Allure output as **living test documentation**, not a debug trace. Every test must read clearly to:
  1. **a player** who recognizes the *Dawn of War II: Retribution* / *Final Stand* UI visually (screens, slots, modes, fog of war, companions, launcher actions); and
  2. **a developer** maintaining C++17 native logic, embedded Lua 5.1 SCAR scripts, or Python packaging tools.
- Clear living documentation keeps the test model compact by surfacing missing edge cases and redundant checks.

---

## 2. Approved Polyglot Toolchain

Use established libraries cleanly rather than hand-rolling custom `*-result.json` serializers:

| Runtime | Framework / Library | Notes & Constraints |
| --- | --- | --- |
| **Report generator** | **Allure 3 CLI** (`allure`) | Awesome UI (`singleFile: false` by default for scalable CI, GitHub Pages, and local HTTP viewing via `-OpenAllure` / `allure open --host 127.0.0.1`; opt-in `ALLURE_SINGLE_FILE=1` / `-AllureSingleFile` for compact offline `file://` sharing; `reportLanguage: "en"`, `groupBy: ["epic", "feature", "story"]`, `testingPyramid` with `layers: ["module", "integration", "system"]`). |
| **C++17** | GoogleTest + [`Jollfye/allure-cpp`](https://github.com/Jollfye/allure-cpp) (`main`) | Provides 64-bit ms timestamps, `IFileService` binary-safe writes (creating missing output directories), step-scoped attachments + `allure::attachJson`, `StepType::GENERIC_STEP` without `"Action: "` prefixes, singleton label/parameter deduplication, suite label inheritance, dynamic `framework` labels, and no synthetic `ALLURE_ID`. Always define `PrintTo(...)` for `TEST_P` structs. |
| **Lua 5.1 (SCAR)** | Embedded Lua 5.1.5 inside GoogleTest | Bridge C API helpers `allure_step(name, fn)`, `allure_param(name, value [, mode])`, and `allure_attach(name, content [, mimeType])` into `allure-cpp`, and tag tests with `.label("language", "lua")` and `.tag("lua")`. |
| **Python** | `pytest>=8.3,<9` + `allure-pytest>=2.16,<3` | **Pin `pytest` below `9.0`** while `allure-pytest` produces unclosed `::<lambda>` teardown steps on `pytest 9.x`. Discover legacy `unittest` suites with a lightweight pytest setup hook supplying default `epic`/`feature`/`story`/`layer` labels without editing legacy test files unless migrating them. |

### Report Output Mode (`singleFile` vs Multi-File)

- **Default (`singleFile: false`):** Generates a standard multi-file Allure 3 HTML directory suited for CI artifacts, GitHub Pages, large test suites, and media attachments. Because browsers block `file://` CORS requests for `widgets/*.json` and chunked `data/` files, view multi-file reports over local HTTP via `-OpenAllure` in `scripts/run_offline_checks.ps1`, `allure open --host 127.0.0.1 <report-dir>`, or `python -m http.server`. For Allure TestOps, upload raw `allure-results/` directly without generating HTML.
- **Portable offline sharing (`ALLURE_SINGLE_FILE=1` / `-AllureSingleFile`):** Bundles the report into one `index.html` openable directly over `file://` without a web server. Use only for compact text/JSON suites — avoid embedding screenshots, videos, or multi-megabyte logs in `singleFile` mode because Base64 encoding inflates file size and slows browser rendering.

### Unified Polyglot Run Metadata

When aggregating GoogleTest (`C++` + `Lua 5.1`) and `pytest` (`Python`) into one `allure-results` directory, overwrite `allure-results/environment.properties` and `allure-results/executor.json` immediately before running `allure generate`:

```properties
Project=DoW II: Last Stand (LSS / LSSFS)
OS=Windows
Frameworks=GoogleTest + pytest
Languages=C++17, Lua 5.1, Python 3.11
Architecture=x86 (native) / x64 (Python)
```

---

## 3. Testing Pyramid (`layer`) & Mandatory BDD Labels

The Allure 3 testing pyramid chart matches `label.name === "layer"` case-insensitively and expects bottom-to-top ordering `["module", "integration", "system"]`. Never invent alternative layer names (`unit`, `e2e`, `smoke`, `functional`, `component`, etc.):

| `layer` value | Scope | Typical examples in `public/` |
| --- | --- | --- |
| `module` | Isolated rules, codecs, slot commands, RBF placement transforms, or single Lua SCAR rules with synthetic/in-memory fixtures | Hero gear edit rules, level normalization, RBF slot placement, random squad pool order, single Nightbringer FOW ownership rule |
| `integration` | Cross-component contracts, real repository JSON/localization catalogs, full 272-rule hero gear catalogue sweeps, multi-hook SCAR lifecycles, disk-backed INI persistence, or installer/filesystem flows | Full 8-hero gear catalog contract, `Survive.StartPlayers` + invalid `Squad*` pruning, locale catalog validation, config persistence, `open_party_sync` |
| `system` | End-to-end packaged launcher installation/removal flows or full game acceptance scenarios | Packaged single-EXE launcher flows, multi-PC lobby/match acceptance |

### Mandatory Labels on Every Annotated Test

- **Behavior hierarchy:** `epic`, `feature`, `story`
- **Pyramid layer:** `layer` (`module` | `integration` | `system`)
- **Ownership & triage:** `owner` (e.g., `lss-core`, `lss-packaging`, `lssfs-mission`), `severity` (`blocker` | `critical` | `normal` | `minor` | `trivial`), `tag` (always include runtime tag `cpp`, `lua`, or `python`)
- **TMS link (optional):** `AS_ID` with an explicit numeric case ID when tracked. Never emit synthetic hash values as `ALLURE_ID` or `AS_ID`.

---

## 4. Titles & Dual-Audience Descriptions

- **Display title:** Short, descriptive English behavior summary (plus scenario name for parameterized cases). Never expose raw C++/Python method names as the primary title.
- **Mandatory Markdown `description` on every annotated test** (including every parameterized test):
  1. **Player / UI behavior first:** Explain clearly what a player sees or expects in the lobby, hero editor, wargear panel, launcher, or mission. Use Markdown numbered lists (`1.`, `2.`, `3.`) when listing multiple verified behaviors.
  2. **`**Technical terms:**` glossary:** Whenever code identifiers, slot indices, formats, or engine hooks appear, end the description with a blank line, `**Technical terms:**`, another blank line, and a **numbered Markdown list with one term per line** (never combine multiple definitions with semicolons on a single line):

```markdown
In the Last Stand loadout screen, a hero has 7 equipment slots: 3 accessory slots, armor, commander wargear, main weapon, and off-hand.

This test verifies that:

1. starter armor cannot be removed, leaving the armor slot protected;
2. selecting an accessory without choosing a specific cell auto-places it in the first empty accessory slot;
3. an equipped accessory can be removed cleanly, and clearing an empty slot again is rejected safely.

**Technical terms:**

1. `cell 0..2` — three hero accessory slots.
2. `cell 3` — hero armor slot.
3. `auto-slot` (`cell 7`) — command that picks the first available accessory slot.
4. `ordinal` — numeric item identifier in the hero gear catalogue.
```

---

## 5. Steps, Nesting & Expected-Value Assertion Substeps

- **Factual phrasing:** Name steps cleanly as concrete actions or states (`Prepare starting loadout`, `Attempt to clear starter armor`, `Compute random hero pool`, `Verify final hero pool`). Avoid vague prefixes like `"We check..."` or `"Testing..."`.
- **Never number steps manually:** Do NOT prefix step names with `"1. "`, `"2. "`, `"1) "`, etc. — Allure 3 numbers steps automatically.
- **No legacy `"Action: "` prefixes:** `allure::step(...)` emits `StepType::GENERIC_STEP` without prepending `"Action: "`.
- **Explicit expected-value assertion leaf substeps:** Group assertions under a verification step where each checked invariant or field is its own child substep stating the exact expected value. Every verified condition displays its own green checkmark and pinpoints the exact mismatch on failure.
- **Natural nesting depth:** Nesting is not limited to 2 levels; use 2, 3, or 4 levels wherever it clarifies logical boundaries (`Action -> Verification group -> Expected-value assertion leaf`).
- **Avoid `@allure.step` on Python helpers with large dict arguments:** Use explicit `with allure.step(...)` blocks plus step-scoped JSON attachments so raw Python dicts are not dumped inline as step parameters.

---

## 6. Step-Scoped Attachments

- Always attach artifacts **inside the exact step or fixture setup step** that constructs, mutates, or checks that payload. Do not leave orphaned top-level attachments at the end of `Test body`.
- Prefer structured UTF-8 JSON (`application/json` via `allure::attachJson`, `allure_attach(..., "application/json")`, or `allure.attachment_type.JSON`) with descriptive field names paired with raw indices (for example `"cell_3_armor"` alongside cell numbers, `"<empty>"` for empty slots).

---

## 7. Parameters & Fixtures (`Set up` / `Tear down`)

- **No duplicate visible parameters:**
  - **C++ `TEST_P`:** Define `PrintTo(...)` so raw bytes are never printed as hex, and hide GoogleTest's automatic `"value"` parameter via `.hiddenParameter("value", tc.displayName)` whenever semantic display parameters are added.
  - **Python `@pytest.mark.parametrize`:** Pre-register internal/helper/duplicated parametrize arguments (`case_name`, `expected_*`, or args duplicated by human-readable parameters) as `HIDDEN` inside a `@pytest.hookimpl(tryfirst=True)` `pytest_runtest_setup` hook before `allure-pytest` finalizes parameters. This preserves unique `historyId` values per case while keeping `Parameters` and the left test tree clean.
- **Parameter visibility modes:** Use default visibility for key case inputs, `HIDDEN` for raw JSON payloads, command IDs, or internal helper parameters, and `MASKED` for tokens/secrets.
- **Clean fixtures:** Give `pytest` fixtures readable names with `@allure.title("...")` and register a named teardown callback via `request.addfinalizer(cleanup)` rather than anonymous `yield` teardowns (which generate `::0` / `::1` noise).

---

## 8. Idiomatic Examples

### C++17 (GoogleTest + `allure-cpp`)

```cpp
allure::step("Attempt to clear starter armor from armor slot [cell 3]", [&]() {
    const bool removed = lss::ui::ApplyHeroGearCommand(
        0u, 1u, starter, lss::ui::kHeroGearClearCommand + 3u, acceptPorts, &gear);

    allure::step("Verify starter armor remains protected", [&]() {
        allure::step("Clear command is rejected (result = false)", [&]() {
            EXPECT_FALSE(removed);
        });
        allure::step("Armor slot [cell 3] remains ordinal 0 (starter armor)", [&]() {
            EXPECT_EQ(At(gear, 3u), 0u);
        });
    });
    allure::attachJson("Slots after armor clear attempt", FormatGearSnapshotJson(gear));
});
```

### Lua 5.1 (Embedded inside GoogleTest)

```lua
allure_step("Periodic fog-of-war (FOW) update tick", function()
    revealCalls = {}
    intervalCallbacks[1].fn()

    local tracked = Survive.data.lssTrackedFowSquads ~= nil and Survive.data.lssTrackedFowSquads[sqId] ~= nil
    allure_attach("Lua FOW tracking table state", stateJson, "application/json")

    allure_step("Verify tracking and map reveal state", function()
        allure_step("Squad present in FOW tracking table = " .. tostring(expectTracked), function()
            assert(tracked == expectTracked, "tracked mismatch: " .. tostring(tracked))
        end)
        allure_step("FOW revealed around (44, 55) radius 45 = " .. tostring(expectReveal), function()
            assert(sawReveal == expectReveal, "reveal mismatch: " .. tostring(sawReveal))
        end)
    end)
end)
```

### Python (`pytest` + `allure-pytest`)

```python
@pytest.fixture
@allure.title("Synthetic Final Stand hero catalogue")
def roster_catalogue(request: pytest.FixtureRequest):
    with allure.step("Prepare synthetic catalogue of 12 heroes (8 playable, 4 locked)"):
        rows = [{"blueprint": f"sbps/hero_{index}"} for index in range(12)]
        roster = {"heroes": rows}
        allure.attach(
            json.dumps(roster, indent=2),
            name="Synthetic hero catalogue (8 playable + 4 locked)",
            attachment_type=allure.attachment_type.JSON,
        )

    def cleanup() -> None:
        with allure.step("Release temporary roster catalogue"):
            rows.clear()

    request.addfinalizer(cleanup)
    return roster
```

---

## 9. Verification Checklist (Quality Gates)

Before considering any Allure-enabled test update complete, inspect `allure-results/` (`*-result.json`, `*-container.json`) and run `allure agent inspect allure-results`:

1. All tests pass (`status == "passed"`) with 64-bit millisecond timestamps (`start`, `stop >= 1700000000000`).
2. All annotated tests declare `epic`, `feature`, `story`, and valid `layer` (`module`, `integration`, or `system`), with zero duplicate singleton labels and zero synthetic `ALLURE_ID`.
3. Every annotated test has a clear English Markdown `description` written for both players and developers, with `**Technical terms:**` formatted as a multiline numbered Markdown list whenever internal terms appear.
4. Zero steps have manual leading numbers (`^\d+[.)]\s`) or `"Action: "` prefixes; verification blocks end with explicit expected-value assertion child steps.
5. Every attachment sits inside the step or fixture step that produced/used it (zero orphaned top-level `attachments`, and the very first executed test retains its attachments on a clean `allure-results/` folder).
6. Zero duplicate visible parameters, zero raw hex byte strings from missing `PrintTo`, and zero inline `@allure.step` dict dumps.
7. Fixture containers in `*-container.json` contain zero `::<lambda>` entries and every `befores`/`afters` item has `stop` and `status == "passed"`.
8. `allure agent inspect allure-results` exits cleanly with zero errors.

---

## 10. GitHub Actions CI & Zero-Bloat GitHub Pages Publishing

The workflow in [Offline checks CI workflow](../../.github/workflows/offline-ci.yml) keeps GitHub Free storage usage minimal while publishing a live Allure 3 report on every `main` run:

1. **Pull requests & every push (`standalone` job):**
   - Runs `scripts/run_offline_checks.ps1` and emits a Markdown breakdown into `$GITHUB_STEP_SUMMARY` via [Allure summary script](../../scripts/write_allure_summary.py) (`totals`, `testingPyramid` layers, runtimes, epics, and capped failed/broken tables).
   - Uploads raw `allure-results` only on failure or when `workflow_dispatch` explicitly enables `upload_allure_results`, with `retention-days: 7`, so normal passing runs consume zero artifact quota.
2. **GitHub Pages on `main` pushes (`publish-allure-pages` job):**
   - Runs only when the repository is public (or `vars.ENABLE_ALLURE_PAGES == 'true'` is set on paid GitHub plans) and skips gracefully if GitHub Pages is not yet enabled; private repositories on GitHub Free keep running `$GITHUB_STEP_SUMMARY` cleanly without Pages errors.
   - Stages `allure-results` with a minimal `retention-days: 1` handoff artifact and deploys a unified `out/pages-site` snapshot via `actions/upload-pages-artifact` + `actions/deploy-pages` (overwriting the single published snapshot instead of appending commits to a `gh-pages` branch): `site/` is served at `/` (player showcase + `/join/{lss,lssfs}/` invite bounce pages) and the multi-file Allure 3 report is served at `/allure/`.
   - Preserves trend charts using Allure 3's compact `history.jsonl` enabled via `ALLURE_HISTORY_PATH` / `ALLURE_HISTORY_LIMIT` (default `30` runs) in [Allure 3 config](../../allurerc.mjs), restored cleanly from `/allure/history/history.jsonl` on the previous Pages deployment (with GitHub Actions Cache as fallback) without `gh-pages` branch bloat.
3. **One-time repository prerequisite (once public):** Ensure GitHub repository **Settings → Pages → Build and deployment → Source** is set to **GitHub Actions** before expecting live Pages publication.
