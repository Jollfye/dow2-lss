#!/usr/bin/env python3
"""Verify Allure 3 CI summary generation and GitHub Actions metadata emission."""

from __future__ import annotations

import importlib
import importlib.util
import json
import os
import sys
import tempfile
from pathlib import Path
from unittest import mock

import pytest

try:
    from allure_helpers import (
        allure,
        attach_json,
        attach_text,
        check_eq,
        check_false,
        check_in,
        check_true,
    )
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    _tests_dir = str(Path(__file__).resolve().parents[1])
    if _tests_dir not in sys.path:
        sys.path.insert(0, _tests_dir)
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    attach_text = _allure_helpers.attach_text
    check_eq = _allure_helpers.check_eq
    check_false = _allure_helpers.check_false
    check_in = _allure_helpers.check_in
    check_true = _allure_helpers.check_true

PUBLIC = Path(__file__).resolve().parents[2]
SCRIPT_PATH = PUBLIC / "scripts" / "write_allure_summary.py"
_SPEC = importlib.util.spec_from_file_location("lss_write_allure_summary", SCRIPT_PATH)
assert _SPEC is not None and _SPEC.loader is not None
summary_mod = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(summary_mod)


@pytest.fixture
@allure.title("Temporary Allure summary workspace")
def summary_workspace(request: pytest.FixtureRequest) -> Path:
    temp_dir = tempfile.TemporaryDirectory(prefix="lss_allure_summary_")
    with allure.step("Create temporary directory for synthetic allure-results"):
        workspace = Path(temp_dir.name).resolve()
        attach_json("Summary test workspace", {"root": str(workspace)})

    def cleanup() -> None:
        with allure.step("Remove temporary Allure summary workspace"):
            temp_dir.cleanup()

    request.addfinalizer(cleanup)
    return workspace


def _write_result(results_dir: Path, filename: str, payload: dict[str, object]) -> None:
    results_dir.mkdir(parents=True, exist_ok=True)
    (results_dir / filename).write_text(json.dumps(payload, indent=2), encoding="utf-8")


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("CI Reporting & GitHub Pages Publication")
@allure.story("Polyglot test summary aggregation across pyramid layers")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "allure", "ci")
@allure.title("Aggregates C++, Lua 5.1, and Python results by pyramid layer, runtime, and live report URL")
@allure.description(
    """After every CI workflow run completes, GitHub Actions renders a Markdown Job Summary showing pass counts, testing-pyramid distribution, runtimes, and a direct link to the published Allure 3 report.

This test verifies that:

1. polyglot result files (`cpp`, `lua`, `cpython3`) roll up exact pass totals and combined duration;
2. `module`, `integration`, and `system` testing-pyramid rows and normalized runtime labels (`C++`, `Lua 5.1`, `Python`) render accurately;
3. providing `--report-url` embeds a normalized HTTPS link to the live Allure 3 GitHub Pages site.

**Technical terms:**

1. `write_allure_summary.py` — pure-stdlib helper reading `*-result.json` files into GitHub Step Summary Markdown.
2. `testingPyramid` labels — `layer` labels classified strictly into `module`, `integration`, and `system`."""
)
def test_summary_for_passing_polyglot_results(summary_workspace: Path) -> None:
    results_dir = summary_workspace / "allure-results"
    summary_file = summary_workspace / "step-summary.md"

    with allure.step("Write synthetic C++, Lua 5.1, and Python Allure result files"):
        sample_results = [
            (
                "01-result.json",
                {
                    "name": "Hero gear validation",
                    "status": "passed",
                    "start": 1000,
                    "stop": 1450,
                    "labels": [
                        {"name": "epic", "value": "Hero Editor & Wargear"},
                        {"name": "feature", "value": "Gear Edit"},
                        {"name": "layer", "value": "module"},
                        {"name": "language", "value": "cpp"},
                    ],
                },
            ),
            (
                "02-result.json",
                {
                    "name": "Nightbringer FOW tracking",
                    "status": "passed",
                    "start": 2000,
                    "stop": 2300,
                    "labels": [
                        {"name": "epic", "value": "AI Companion & Clone Tactics"},
                        {"name": "feature", "value": "SCAR FOW"},
                        {"name": "layer", "value": "integration"},
                        {"name": "language", "value": "lua"},
                    ],
                },
            ),
            (
                "03-result.json",
                {
                    "name": "Public repo integrity",
                    "status": "passed",
                    "start": 3000,
                    "stop": 3250,
                    "labels": [
                        {"name": "epic", "value": "Packaging, Assets & Quality Gates"},
                        {"name": "feature", "value": "Repo Integrity"},
                        {"name": "layer", "value": "integration"},
                        {"name": "language", "value": "cpython3"},
                    ],
                },
            ),
        ]
        for filename, payload in sample_results:
            _write_result(results_dir, filename, payload)
        attach_json("Synthetic polyglot result fixtures", [item[1] for item in sample_results])

    with allure.step("Generate Markdown Job Summary with live report link"):
        rc = summary_mod.main(
            [
                "--results-dir",
                str(results_dir),
                "--summary-file",
                str(summary_file),
                "--checks-outcome",
                "success",
                "--report-url",
                "https://jollfye.github.io/dow2-lss/allure",
            ]
        )
        rendered = summary_file.read_text(encoding="utf-8")
        attach_text("Rendered Markdown Job Summary", rendered)

    with allure.step("Verify totals, pyramid counts, runtimes, and report link"):
        check_eq("CLI exit code = 0", rc, 0)
        check_in("Outcome banner reports success", "`success`", rendered)
        check_in("Totals show 3 passed and 3 total", "3 passed, 0 failed, 0 broken, 0 skipped (**3 total**", rendered)
        check_in("Module layer count = 1", "| `module` | 1 |", rendered)
        check_in("Integration layer count = 2", "| `integration` | 2 |", rendered)
        check_in("System layer count = 0", "| `system` | 0 |", rendered)
        check_in("C++ runtime listed", "| C++ | 1 |", rendered)
        check_in("Lua 5.1 runtime listed", "| Lua 5.1 | 1 |", rendered)
        check_in("Python runtime listed", "| Python | 1 |", rendered)
        check_in(
            "Report URL is normalized with trailing slash",
            "[https://jollfye.github.io/dow2-lss/allure/](https://jollfye.github.io/dow2-lss/allure/)",
            rendered,
        )


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("CI Reporting & GitHub Pages Publication")
@allure.story("Failed and broken test highlighting with Markdown escaping and row cap")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "allure", "ci")
@allure.title("Highlights failed and broken tests cleanly, escapes Markdown, and respects --max-failures")
@allure.description(
    """When any CI check fails, developers need an immediate summary table in GitHub Actions without downloading archives first, while keeping the summary compact below GitHub's size limit.

This test verifies that:

1. `failed` and `broken` results populate the `Failed / Broken Tests` table with sanitized single-line messages;
2. Markdown table delimiters (`|`, backticks, newlines) in failure messages are escaped so table columns never break;
3. exceeding `--max-failures` caps rendered rows and appends a total-failure notice.

**Technical terms:**

1. `--max-failures` — upper bound on rendered failure table rows in GitHub Step Summary.
2. `_escape_md_cell` — helper normalizing whitespace and escaping `|`/`\\`` characters."""
)
def test_summary_highlights_failed_and_broken_tests_with_cap(summary_workspace: Path) -> None:
    results_dir = summary_workspace / "allure-results"
    summary_file = summary_workspace / "failure-summary.md"

    with allure.step("Write 1 passing, 2 failed, and 1 broken Allure results"):
        fixtures = [
            ("ok-result.json", {"name": "Passing case", "status": "passed", "labels": [{"name": "epic", "value": "Core"}]}),
            (
                "fail1-result.json",
                {
                    "name": "Stub|overflow\ncase",
                    "status": "failed",
                    "statusDetails": {"message": "Expected 0 | got 65\nin `BuildStub`"},
                    "labels": [
                        {"name": "epic", "value": "Multiplayer & Native Runtime"},
                        {"name": "feature", "value": "Hover Stub"},
                    ],
                },
            ),
            (
                "fail2-result.json",
                {
                    "name": "Broken runtime call",
                    "status": "broken",
                    "statusDetails": {"trace": "Exception at step 2"},
                    "labels": [{"name": "epic", "value": "Storage"}],
                },
            ),
            (
                "fail3-result.json",
                {
                    "name": "Third failure omitted by cap",
                    "status": "failed",
                    "statusDetails": {"message": "Third error"},
                    "labels": [{"name": "epic", "value": "Core"}],
                },
            ),
        ]
        for filename, payload in fixtures:
            _write_result(results_dir, filename, payload)

    with allure.step("Generate failure summary capped at --max-failures 2"):
        rc = summary_mod.main(
            [
                "--results-dir",
                str(results_dir),
                "--summary-file",
                str(summary_file),
                "--checks-outcome",
                "failure",
                "--max-failures",
                "2",
            ]
        )
        rendered = summary_file.read_text(encoding="utf-8")
        attach_text("Capped failure summary", rendered)

    with allure.step("Verify escaped Markdown cells and failure cap notice"):
        check_eq("CLI exit code = 0", rc, 0)
        check_in("Failed/broken header present", "### Failed / Broken Tests", rendered)
        check_in("Pipe escaped in error cell", "Expected 0 \\| got 65 in 'BuildStub'", rendered)
        check_in("Truncation notice reports 2 of 3 failures", "Showing 2 of 3 failing/broken tests.", rendered)
        check_false("Third capped failure name omitted from table", "Third failure omitted by cap" in rendered)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("CI Reporting & GitHub Pages Publication")
@allure.story("Missing directory handling and GitHub Actions executor metadata emission")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "allure", "ci")
@allure.title("Handles missing results gracefully and writes environment.properties plus GitHub executor.json")
@allure.description(
    """If an early configure or build failure occurs before tests execute, the summary helper must still succeed and record CI build metadata for diagnostics.

This test verifies that:

1. a missing `allure-results` directory reports an informative status message without failing;
2. `--write-ci-metadata` creates `environment.properties` and `executor.json` with GitHub Actions `buildOrder`, `buildUrl`, `buildName`, and `reportUrl` fields.

**Technical terms:**

1. `--write-ci-metadata` — CLI flag writing Allure 3 `environment.properties` and `executor.json`.
2. `GITHUB_RUN_NUMBER` / `GITHUB_RUN_ID` — GitHub Actions environment variables mapped to `buildOrder` and `buildUrl`."""
)
def test_summary_handles_empty_or_missing_results_and_writes_ci_metadata(summary_workspace: Path) -> None:
    missing_dir = summary_workspace / "absent-results"
    meta_dir = summary_workspace / "meta-results"
    summary_file = summary_workspace / "missing-summary.md"

    with allure.step("Render summary for non-existent results directory"):
        rc_missing = summary_mod.main(
            [
                "--results-dir",
                str(missing_dir),
                "--summary-file",
                str(summary_file),
                "--checks-outcome",
                "failure",
            ]
        )
        missing_text = summary_file.read_text(encoding="utf-8")
        attach_text("Missing directory summary", missing_text)

    with allure.step("Write CI metadata under simulated GitHub Actions environment"):
        fake_env = {
            "GITHUB_SERVER_URL": "https://github.com",
            "GITHUB_REPOSITORY": "Jollfye/dow2-lss",
            "GITHUB_RUN_ID": "987654321",
            "GITHUB_RUN_NUMBER": "42",
            "GITHUB_REF_NAME": "main",
            "GITHUB_SHA": "abcdef1234567890",
        }
        with mock.patch.dict(os.environ, fake_env, clear=False):
            rc_meta = summary_mod.main(
                [
                    "--results-dir",
                    str(meta_dir),
                    "--write-ci-metadata",
                    "--report-url",
                    "https://jollfye.github.io/dow2-lss/allure",
                ]
            )
        executor_data = json.loads((meta_dir / "executor.json").read_text(encoding="utf-8"))
        env_props = (meta_dir / "environment.properties").read_text(encoding="utf-8")
        attach_json("Generated executor.json", executor_data)

    with allure.step("Verify missing-results notice and GitHub Actions executor metadata"):
        check_eq("Missing directory run exits 0", rc_missing, 0)
        check_in("Missing results notice emitted", "No `allure-results` directory produced", missing_text)
        check_eq("Metadata write exits 0", rc_meta, 0)
        check_eq("executor type = github", executor_data.get("type"), "github")
        check_eq("buildOrder = 42", executor_data.get("buildOrder"), 42)
        check_eq(
            "buildUrl points to workflow run",
            executor_data.get("buildUrl"),
            "https://github.com/Jollfye/dow2-lss/actions/runs/987654321",
        )
        check_eq(
            "reportUrl includes trailing slash",
            executor_data.get("reportUrl"),
            "https://jollfye.github.io/dow2-lss/allure/",
        )
        check_in("executor buildName contains run and commit", "Run #42 - main - abcdef1", executor_data.get("buildName", ""))
        check_in("environment.properties declares DoW II: Last Stand", "Project=DoW II: Last Stand (LSS / LSSFS)", env_props)


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
