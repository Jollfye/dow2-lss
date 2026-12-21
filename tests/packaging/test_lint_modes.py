#!/usr/bin/env python3
"""Verify that partial lint is explicit and combined lint stays fail-closed."""

from __future__ import annotations

import importlib
import importlib.util
import io
import json
import sys
import tempfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

import pytest

try:
    from allure_helpers import (
        allure,
        attach_json,
        check_eq,
        check_false,
        check_in,
        check_true,
        hide_params,
    )
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    _tests_dir = str(Path(__file__).resolve().parents[1])
    if _tests_dir not in sys.path:
        sys.path.insert(0, _tests_dir)
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    check_eq = _allure_helpers.check_eq
    check_false = _allure_helpers.check_false
    check_in = _allure_helpers.check_in
    check_true = _allure_helpers.check_true
    hide_params = _allure_helpers.hide_params

_TESTS_ROOT = Path(__file__).resolve().parents[1]

ROOT = Path(__file__).resolve().parents[2]
LINT_SCRIPT = ROOT / "scripts" / "lint.py"
_SPEC = importlib.util.spec_from_file_location("lss_lint", LINT_SCRIPT)
assert _SPEC is not None and _SPEC.loader is not None
lint = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(lint)

NATIVE_INPUTS = {
    "--compile-commands": ROOT / "out" / "lint-mode-tests" / "compile_commands.json",
    "--profile-dir": ROOT / "out" / "lint-mode-tests" / "profile",
    "--loadout-dir": ROOT / "out" / "lint-mode-tests" / "loadout",
    "--runtime-identity-dir": ROOT / "out" / "lint-mode-tests" / "runtime-identity",
}


def native_args(omit: str | None = None) -> list[str]:
    return [
        item
        for option, path in NATIVE_INPUTS.items()
        if option != omit
        for item in (option, str(path))
    ]


def invoke(arguments: list[str]) -> tuple[int, str, str]:
    stdout, stderr = io.StringIO(), io.StringIO()
    with (
        mock.patch.object(sys, "argv", [str(LINT_SCRIPT), *arguments]),
        redirect_stdout(stdout),
        redirect_stderr(stderr),
    ):
        result = lint.main()
    return result, stdout.getvalue(), stderr.getvalue()


@pytest.fixture
@allure.title("Temporary compile-database lint workspace")
def lint_workspace(request: pytest.FixtureRequest) -> Path:
    temp_dir = tempfile.TemporaryDirectory(prefix="lss_lint_ws_")
    with allure.step("Create isolated compile-database workspace directory"):
        workspace = Path(temp_dir.name).resolve()
        attach_json("Temporary lint workspace", {"root": str(workspace)})

    def cleanup() -> None:
        with allure.step("Remove temporary lint workspace directory"):
            temp_dir.cleanup()

    request.addfinalizer(cleanup)
    return workspace


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Python-Only Mode")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Python-only mode runs pinned Ruff policy and skips native analyzers")
@allure.description(
    "Contributors checking Python packaging scripts locally or in CI can run `--python-only` "
    "without building C++ compile databases first.\n\n"
    "This test verifies that:\n\n"
    "1. `--python-only` invokes Ruff with `--isolated`, `--no-cache`, `--target-version py310`, and `E4,E7,E9,F`;\n"
    "2. native input validation and Cppcheck execution are skipped explicitly.\n\n"
    "**Technical terms:**\n\n"
    "1. `--python-only` — CLI flag running `run_ruff` without Cppcheck or Clang-Tidy.\n"
    "2. `E4,E7,E9,F` — pinned Ruff error/pyflakes rule categories enforced by `scripts/lint.py`."
)
def test_python_only_runs_the_existing_ruff_policy_without_native_checks() -> None:
    with allure.step("Invoke scripts/lint.py with --python-only and mocked tool runner"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
            mock.patch.object(lint, "run", return_value=True) as run,
            mock.patch.object(lint, "require_native_inputs") as native,
        ):
            result, stdout, _ = invoke(["--python-only"])
        arguments = run.call_args.args[2]
        attach_json(
            "Python-only lint invocation",
            {"exit_code": result, "tool": run.call_args.args[0], "ruff_args": [str(a) for a in arguments], "stdout": stdout},
        )

    with allure.step("Verify Ruff arguments and skipped native checks"):
        check_eq("Exit code = 0", result, 0)
        check_eq("require_native_inputs call count = 0", native.call_count, 0)
        check_eq("Tool runner call count = 1", run.call_count, 1)
        check_eq("Tool name = Ruff", run.call_args.args[0], "Ruff")
        check_eq(
            "Ruff prefix flags match pinned policy",
            arguments[:5],
            ["check", "--isolated", "--no-cache", "--target-version", "py310"],
        )
        check_in("Ruff selects E4,E7,E9,F", "E4,E7,E9,F", arguments)
        check_in("Ruff receives lint.py source path", LINT_SCRIPT, arguments)
        check_in("Stdout notes Cppcheck skipped", "Cppcheck: not run (--python-only)", stdout)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Python-Only Mode")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Python-only mode fails closed when Ruff fails or Python sources are missing")
@allure.description(
    "A lint script must never succeed silently if Ruff reports violations or if source discovery "
    "finds zero Python files.\n\n"
    "This test verifies that:\n\n"
    "1. Ruff returning failure yields exit code `1`;\n"
    "2. empty `python_sources()` returns exit code `1` without invoking Ruff.\n\n"
    "**Technical terms:**\n\n"
    "1. `python_sources` — helper enumerating `.py` files under `scripts/`, `packaging/`, and `tests/`.\n"
    "2. `run_ruff` — wrapper returning `False` immediately when `sources` is empty."
)
def test_python_only_fails_when_ruff_fails_or_sources_are_missing() -> None:
    with allure.step("Invoke --python-only when Ruff reports lint errors"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
            mock.patch.object(lint, "run", return_value=False),
        ):
            fail_rc, _, _ = invoke(["--python-only"])
        attach_json("Ruff failure result", {"exit_code": fail_rc})
        check_eq("Exit code when Ruff fails = 1", fail_rc, 1)

    with allure.step("Invoke --python-only when python_sources() returns empty list"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[]),
            mock.patch.object(lint, "run") as run,
        ):
            empty_rc, _, empty_err = invoke(["--python-only"])
        attach_json("Empty Python source discovery result", {"exit_code": empty_rc, "stderr": empty_err})
        check_eq("Exit code when sources missing = 1", empty_rc, 1)
        check_eq("Tool runner not called when sources missing", run.call_count, 0)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Combined Mode CLI Validation")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Combined mode rejects invocation missing required flag: {missing_option}")
@allure.description(
    "Combined lint must refuse to run with partial native inputs so a missing generated header "
    "directory cannot be silently skipped.\n\n"
    "This test verifies that:\n\n"
    "1. omitting `{missing_option}` raises `SystemExit(2)` during CLI argument validation before any analyzer runs.\n\n"
    "**Technical terms:**\n\n"
    "1. `validate_required_native_args` — parser validator enforcing all four native directory/database flags.\n"
    "2. `NATIVE_INPUTS` — required combined-lint options (`--compile-commands`, `--profile-dir`, `--loadout-dir`, `--runtime-identity-dir`)."
)
@pytest.mark.parametrize("missing_option", list(NATIVE_INPUTS))
def test_combined_mode_requires_each_native_argument_before_running(missing_option: str) -> None:
    args = native_args(omit=missing_option)
    with allure.step(f"Invoke combined lint omitting {missing_option}"):
        attach_json("CLI args with omitted option", {"missing_option": missing_option, "args": args})
        with (
            mock.patch.object(lint, "python_sources") as sources,
            mock.patch.object(lint, "run") as run,
            pytest.raises(SystemExit) as exc_info,
        ):
            invoke(args)

    with allure.step("Verify parser exited with code 2 before running analyzers"):
        check_eq("SystemExit code = 2", exc_info.value.code, 2)
        check_eq("python_sources call count = 0", sources.call_count, 0)
        check_eq("Tool runner call count = 0", run.call_count, 0)


def _invoke_with_missing_native_inputs() -> tuple[int, str, list[str]]:
    with (
        mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
        mock.patch.object(lint, "run", return_value=True) as run,
        mock.patch.object(Path, "is_file", return_value=False),
    ):
        result, _, stderr = invoke(native_args())
    return result, stderr, [c.args[0] for c in run.call_args_list]


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Combined Mode Native Input Guard")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Combined mode fails closed when generated native headers are missing on disk")
@allure.description(
    "If CMake has not generated the expected native header files yet, combined lint must fail "
    "clearly instead of running Cppcheck on incomplete inputs.\n\n"
    "This test verifies that:\n\n"
    "1. when generated header `is_file()` checks return `False`, combined mode runs Ruff and fails with exit code `1` and `missing generated native inputs`.\n\n"
    "**Technical terms:**\n\n"
    "1. `require_native_inputs` — preflight checking generated header files and `compile_commands.json`.\n"
    "2. `Path.is_file` — filesystem check scoped strictly inside the invocation block so test reporting stays intact."
)
def test_combined_mode_fails_on_missing_native_inputs() -> None:
    with allure.step("Invoke combined lint while Path.is_file reports missing native files"):
        result, stderr, tool_calls = _invoke_with_missing_native_inputs()
        attach_json(
            "Missing native inputs result",
            {"exit_code": result, "tool_calls": tool_calls, "stderr": stderr},
        )

    with allure.step("Verify fail-closed exit code and error diagnostic after Ruff"):
        check_eq("Exit code = 1", result, 1)
        check_in("Stderr mentions missing generated native inputs", "missing generated native inputs", stderr)
        check_eq("Tool runner call count = 1 (Ruff only)", len(tool_calls), 1)
        check_eq("First tool = Ruff", tool_calls[0], "Ruff")


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Combined Mode Truth Table")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Combined mode truth table: ruff_ok={ruff_ok}, cppcheck_ok={cppcheck_ok} -> exit {expected_exit}")
@allure.description(
    "Combined CI lint must pass if and only if both Python (Ruff) and C++ (Cppcheck) succeed.\n\n"
    "This test verifies the complete 2x2 truth table:\n\n"
    "1. `(True, True)` returns exit code `0`;\n"
    "2. `(False, True)`, `(True, False)`, and `(False, False)` all run both tools and return exit code `1`.\n\n"
    "**Technical terms:**\n\n"
    "1. `-D__CPPCHECK__=1` — preprocessor macro passed to Cppcheck for analyzer-specific guards.\n"
    "2. `run_ruff` / `Cppcheck` — sequential analyzers combined in `lint.main()`."
)
@pytest.mark.parametrize(
    ("ruff_ok", "cppcheck_ok", "expected_exit"),
    [
        (True, True, 0),
        (False, True, 1),
        (True, False, 1),
        (False, False, 1),
    ],
)
@hide_params("expected_exit")
def test_combined_mode_requires_both_ruff_and_cppcheck_to_pass(
    ruff_ok: bool, cppcheck_ok: bool, expected_exit: int
) -> None:
    with allure.step(f"Invoke combined lint with ruff_ok={ruff_ok}, cppcheck_ok={cppcheck_ok}"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
            mock.patch.object(lint, "require_native_inputs", return_value=1) as native,
            mock.patch.object(lint, "run", side_effect=[ruff_ok, cppcheck_ok]) as run,
        ):
            actual_exit, _, _ = invoke(native_args())
        called_tools = [call.args[0] for call in run.call_args_list]
        cppcheck_flags = run.call_args_list[1].args[2]
        attach_json(
            "Combined lint truth-table row",
            {
                "ruff_ok": ruff_ok,
                "cppcheck_ok": cppcheck_ok,
                "expected_exit": expected_exit,
                "actual_exit": actual_exit,
                "tools": called_tools,
            },
        )

    with allure.step("Verify combined exit code and analyzer invocation"):
        check_eq(f"Exit code = {expected_exit}", actual_exit, expected_exit)
        check_eq("require_native_inputs call count = 1", native.call_count, 1)
        check_eq("Executed tools = [Ruff, Cppcheck]", called_tools, ["Ruff", "Cppcheck"])
        check_in("Cppcheck defines __CPPCHECK__=1", "-D__CPPCHECK__=1", cppcheck_flags)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Final Stand Standalone Mode")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lint")
@allure.title("Final-stand-only mode validates LSSFS compile database directly")
@allure.description(
    "When building only the Final Stand (LSSFS) variant, `--final-stand-only` routes directly "
    "to the LSSFS compile-database validator without requiring LSS-only loadout headers.\n\n"
    "This test verifies that:\n\n"
    "1. `--final-stand-only` calls `require_final_stand_inputs` instead of `require_native_inputs`;\n"
    "2. stdout reports `LSSFS, 3 public native translation units` and runs Ruff and Cppcheck.\n\n"
    "**Technical terms:**\n\n"
    "1. `--final-stand-only` — CLI flag validating the standalone `LSSFS` build inputs.\n"
    "2. `require_final_stand_inputs` — validator verifying Final Stand roster, mount, and runtime identity headers."
)
def test_final_stand_only_mode_uses_the_addon_database_directly() -> None:
    args = [
        "--final-stand-only",
        "--compile-commands",
        str(NATIVE_INPUTS["--compile-commands"]),
        "--runtime-identity-dir",
        str(NATIVE_INPUTS["--runtime-identity-dir"]),
        "--profile-dir",
        str(NATIVE_INPUTS["--profile-dir"]),
        "--final-stand-roster-dir",
        "out/final-stand-roster",
    ]
    with allure.step("Invoke scripts/lint.py with --final-stand-only"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
            mock.patch.object(lint, "require_native_inputs") as standalone,
            mock.patch.object(lint, "require_final_stand_inputs", return_value=3) as final_stand,
            mock.patch.object(lint, "run", return_value=True) as run,
        ):
            result, stdout, _ = invoke(args)
        called_tools = [call.args[0] for call in run.call_args_list]
        attach_json("Final-stand-only lint result", {"exit_code": result, "tools": called_tools, "stdout": stdout})

    with allure.step("Verify LSSFS validator routing and output"):
        check_eq("Exit code = 0", result, 0)
        check_in("Stdout reports LSSFS unit count", "LSSFS, 3 public native translation units", stdout)
        check_eq("require_native_inputs not called", standalone.call_count, 0)
        check_eq("require_final_stand_inputs called once", final_stand.call_count, 1)
        check_eq("Executed tools = [Ruff, Cppcheck]", called_tools, ["Ruff", "Cppcheck"])


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Compile Database Completeness")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Final-stand-only validator requires dual compile contexts for shared sources and exact include roots")
@allure.description(
    "Shared C++ files compiled into both `LSSFS.dll` and `LssFsLauncher.exe` must appear in "
    "`compile_commands.json` with exact target counts and generated include directories.\n\n"
    "This test verifies that:\n\n"
    "1. matching 3-entry `lssfs-lint-sources.txt` and `compile_commands.json` passes and returns `3`;\n"
    "2. dropping a duplicate shared-source entry fails with `missing: .*final_stand_profile`;\n"
    "3. pointing a launcher compile entry at the wrong generated include root fails with `generated include directory does not match`.\n\n"
    "**Technical terms:**\n\n"
    "1. `lssfs-lint-sources.txt` — expected translation-unit manifest generated by CMake for `LSSFS`.\n"
    "2. `compile_commands.json` — Ninja/CMake compilation database checked by `require_final_stand_inputs`."
)
def test_final_stand_only_requires_both_compile_contexts_for_shared_sources(lint_workspace: Path) -> None:
    with allure.step("Populate synthetic LSSFS headers, sources, and compile database"):
        build = lint_workspace / "build"
        roster = lint_workspace / "roster"
        mount = build / "generated" / "final-stand"
        identity = build / "generated" / "final-stand-runtime"
        profile = lint_workspace / "game_state"
        for header in (
            roster / "final_stand_roster.generated.h",
            roster / "final_stand_random_pool.generated.h",
            roster / "final_stand_debrief_portraits.generated.h",
            roster / "final_stand_host_equipment.generated.h",
            mount / "final_stand_mount_identity.h",
            identity / "runtime_build_identity.h",
            profile / "last_stand_results_windows.h",
            profile / "last_stand_preview_windows.h",
        ):
            header.parent.mkdir(parents=True, exist_ok=True)
            header.touch()

        shared = "src/variants/lssfs/runtime/final_stand_profile.cpp"
        launcher = "src/launcher/LastStandLauncher.cpp"
        for source in (shared, launcher):
            (lint_workspace / source).parent.mkdir(parents=True, exist_ok=True)
            (lint_workspace / source).touch()
        (build / "lssfs-lint-sources.txt").write_text(f"{shared}\n{shared}\n{launcher}\n", encoding="utf-8")
        commands = [
            {
                "file": str(lint_workspace / source),
                "directory": str(build),
                "arguments": ["g++", "-m32", "-I", str(include)],
            }
            for source, include in ((shared, mount), (shared, mount), (launcher, identity))
        ]
        database = build / "compile_commands.json"
        attach_json("LSSFS synthetic compile database", {"entry_count": len(commands), "sources": [shared, shared, launcher]})

    with mock.patch.object(lint, "ROOT", lint_workspace):
        with allure.step("Verify valid 3-unit LSSFS compile database passes"):
            database.write_text(json.dumps(commands), encoding="utf-8")
            unit_count = lint.require_final_stand_inputs(database, roster, identity, profile)
            check_eq("Verified LSSFS unit count = 3", unit_count, 3)

        with allure.step("Drop one shared compile entry and verify missing unit fails"):
            database.write_text(json.dumps(commands[1:]), encoding="utf-8")
            with pytest.raises(ValueError, match=r"missing: .*final_stand_profile"):
                lint.require_final_stand_inputs(database, roster, identity, profile)

        with allure.step("Corrupt launcher include directory and verify include-root check fails"):
            commands[2]["arguments"][-1] = str(roster)
            database.write_text(json.dumps(commands), encoding="utf-8")
            with pytest.raises(ValueError, match="generated include directory does not match"):
                lint.require_final_stand_inputs(database, roster, identity, profile)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Compile Database Completeness")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "lint")
@allure.title("Native compile database requires matching standalone/Final-Stand variant sources and include flags")
@allure.description(
    "Whether analyzing standalone LSS or combined LSS + Final Stand, `require_native_inputs` "
    "enforces strict agreement between `--final-stand-roster-dir`, `lss-lint-sources.txt`, and `compile_commands.json`.\n\n"
    "This test verifies that:\n\n"
    "1. standalone and combined compile databases succeed only when the roster flag, source manifest, and `-I` include roots match;\n"
    "2. mismatched counts, unexpected entries, missing variant units, or stale `-I` paths fail with `ValueError`.\n\n"
    "**Technical terms:**\n\n"
    "1. `lss-lint-sources.txt` — expected C++ source manifest checked against `compile_commands.json`.\n"
    "2. `--final-stand-roster-dir` — optional roster directory enabling combined Final Stand translation-unit validation."
)
def test_native_database_requires_the_configured_variant_sources(lint_workspace: Path) -> None:
    with allure.step("Populate synthetic standalone and Final Stand native database fixtures"):
        headers = lint_workspace / "headers"
        roster = lint_workspace / "final-stand-roster"
        headers.mkdir()
        roster.mkdir()
        for name in (
            "build_profile.h",
            "last_stand_hero_editor_windows.h",
            "last_stand_results_windows.h",
            "last_stand_preview_windows.h",
            "configured_loadout_scar.h",
            "runtime_build_identity.h",
        ):
            (headers / name).touch()
        (roster / "final_stand_roster.generated.h").touch()

        shared = lint_workspace / "src" / "core" / "hero.cpp"
        final_stand = lint_workspace / "src/variants/lssfs/hero_selection/progression/final_stand_hero_progress.cpp"
        inventory = lint_workspace / "src/adapters/dow2/ui/wargear/native_last_stand_inventory.cpp"
        for source in (shared, final_stand, inventory):
            source.parent.mkdir(parents=True, exist_ok=True)
            source.touch()
        commands = [
            {"file": str(shared), "directory": str(lint_workspace), "arguments": ["g++", "-m32"]},
            {
                "file": str(final_stand),
                "directory": str(lint_workspace),
                "arguments": ["g++", "-m32", "-I", str(roster)],
            },
        ]
        database = lint_workspace / "compile_commands.json"
        source_list = lint_workspace / "lss-lint-sources.txt"
        standalone_sources = shared.relative_to(lint_workspace).as_posix() + "\n"
        combined_sources = standalone_sources + final_stand.relative_to(lint_workspace).as_posix() + "\n"
        args = (database, headers, headers, headers)
        attach_json(
            "Native database fixture layout",
            {"standalone_sources": standalone_sources.strip(), "combined_sources": combined_sources.strip().splitlines()},
        )

    with mock.patch.object(lint, "ROOT", lint_workspace):
        with allure.step("Verify standalone LSS database checks pass and reject mismatched roster or duplicates"):
            source_list.write_text(standalone_sources, encoding="utf-8")
            database.write_text(json.dumps(commands[:1]), encoding="utf-8")
            check_eq("Standalone native unit count = 1", lint.require_native_inputs(*args), 1)
            with pytest.raises(ValueError, match="must be supplied together"):
                lint.require_native_inputs(*args, roster)
            database.write_text(json.dumps([commands[0], commands[0]]), encoding="utf-8")
            with pytest.raises(ValueError, match=r"unexpected: .*hero\.cpp"):
                lint.require_native_inputs(*args)

        with allure.step("Verify combined database rejects missing Final Stand entry"):
            source_list.write_text(combined_sources, encoding="utf-8")
            database.write_text(json.dumps(commands[:1]), encoding="utf-8")
            with pytest.raises(ValueError, match=r"missing: .*final_stand"):
                lint.require_native_inputs(*args, roster)

        with allure.step("Verify combined database passes when complete and rejects absent roster or stale sources"):
            database.write_text(json.dumps(commands), encoding="utf-8")
            check_eq("Combined native unit count = 2", lint.require_native_inputs(*args, roster), 2)
            with pytest.raises(ValueError, match="must be supplied together"):
                lint.require_native_inputs(*args)
            source_list.write_text(standalone_sources, encoding="utf-8")
            with pytest.raises(ValueError, match=r"unexpected: .*final_stand"):
                lint.require_native_inputs(*args)

        with allure.step("Verify mismatched Final Stand generated include directory fails"):
            source_list.write_text(combined_sources, encoding="utf-8")
            commands[1]["arguments"] = ["g++", "-m32", "-I", str(headers)]
            database.write_text(json.dumps(commands), encoding="utf-8")
            with pytest.raises(ValueError, match="generated include directory does not match"):
                lint.require_native_inputs(*args, roster)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Source Discovery & Parallel Job Forwarding")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lint")
@allure.title("Python source discovery includes test files and -j worker count forwards to Cppcheck")
@allure.description(
    "All Python test suites must be covered by Ruff, and `-j` must propagate cleanly to native "
    "analyzers while rejecting non-positive worker counts.\n\n"
    "This test verifies that:\n\n"
    "1. `lint.python_sources()` includes this test file alongside `scripts/` and `packaging/` modules;\n"
    "2. `-j 4` forwards `['-j', '4']` to Cppcheck, while `--jobs 0` fails with `SystemExit(2)`.\n\n"
    "**Technical terms:**\n\n"
    "1. `python_sources` — recursive Python file collector across `scripts/`, `packaging/`, and `tests/`.\n"
    "2. `positive_jobs` — argparse type validator rejecting worker counts `<= 0`."
)
def test_python_sources_includes_tests_and_jobs_forwarded_to_cppcheck() -> None:
    with allure.step("Discover Python sources and verify tests, scripts, and packaging coverage"):
        sources = lint.python_sources()
        this_file = Path(__file__).resolve()
        has_scripts = any(path.is_relative_to(ROOT / "scripts") for path in sources)
        has_packaging = any(path.is_relative_to(ROOT / "packaging") for path in sources)
        attach_json(
            "Discovered Python source coverage",
            {"total_files": len(sources), "includes_this_test": this_file in sources, "has_scripts": has_scripts, "has_packaging": has_packaging},
        )
        check_in("Test suite itself is in python_sources()", this_file, sources)
        check_true("scripts/*.py present in python_sources()", has_scripts)
        check_true("packaging/*.py present in python_sources()", has_packaging)

    with allure.step("Verify -j 4 forwards to Cppcheck and --jobs 0 exits with code 2"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
            mock.patch.object(lint, "require_native_inputs", return_value=1),
            mock.patch.object(lint, "run", return_value=True) as run,
        ):
            rc, _, _ = invoke(["-j", "4", *native_args()])
        cppcheck_args = run.call_args_list[1].args[2]
        idx = cppcheck_args.index("-j")
        check_eq("Exit code with -j 4 = 0", rc, 0)
        check_eq("Cppcheck -j argument = 4", cppcheck_args[idx + 1], "4")

        with pytest.raises(SystemExit) as error:
            invoke(["--jobs", "0", "--python-only"])
        check_eq("--jobs 0 exits with code 2", error.value.code, 2)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Clang-Tidy CLI Flag Validation")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lint", "clang-tidy")
@allure.title("Clang-Tidy rejects invalid flag combination: {case_label}")
@allure.description(
    "Invalid flag combinations such as `--clang-tidy-only` without a compile database or "
    "mixing `--python-only` with Clang-Tidy must fail immediately during argument parsing.\n\n"
    "This test verifies that:\n\n"
    "1. `{case_label}` raises `SystemExit(2)` before invoking any analyzer.\n\n"
    "**Technical terms:**\n\n"
    "1. `--clang-tidy-only` — standalone Clang-Tidy mode requiring `--compile-commands`.\n"
    "2. `--with-clang-tidy` — additive Clang-Tidy flag incompatible with `--python-only`."
)
@pytest.mark.parametrize(
    ("case_label", "cli_args"),
    [
        ("--clang-tidy-only without --compile-commands", ["--clang-tidy-only"]),
        ("--python-only combined with --with-clang-tidy", ["--python-only", "--with-clang-tidy"]),
        ("--python-only combined with --clang-tidy-only", ["--python-only", "--clang-tidy-only"]),
    ],
)
@hide_params("cli_args")
def test_clang_tidy_cli_rejects_missing_or_conflicting_flags(case_label: str, cli_args: list[str]) -> None:
    with allure.step(f"Invoke scripts/lint.py with invalid flags ({case_label})"):
        attach_json("Invalid Clang-Tidy CLI arguments", {"case_label": case_label, "cli_args": cli_args})
        with pytest.raises(SystemExit) as exc_info:
            invoke(cli_args)

    with allure.step("Verify parser exits with status 2"):
        check_eq("SystemExit code = 2", exc_info.value.code, 2)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Clang-Tidy Routing")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lint", "clang-tidy")
@allure.title("Clang-Tidy-only skips Ruff and Cppcheck (tidy_ok={tidy_ok} -> exit {expected_exit})")
@allure.description(
    "Developers running targeted Clang-Tidy analysis via `--clang-tidy-only` should bypass Ruff "
    "and Cppcheck while still propagating Clang-Tidy pass/fail exit codes.\n\n"
    "This test verifies that:\n\n"
    "1. `--clang-tidy-only` skips `python_sources()` and `run()` (Ruff/Cppcheck);\n"
    "2. custom `--clang-tidy` executable and `-j 3` are forwarded to `run_clang_tidy`, returning `{expected_exit}`.\n\n"
    "**Technical terms:**\n\n"
    "1. `run_clang_tidy` — parallel Clang-Tidy runner consuming a sanitized compilation database.\n"
    "2. `--clang-tidy` — CLI option overriding the default `clang-tidy` binary path."
)
@pytest.mark.parametrize(("tidy_ok", "expected_exit"), [(True, 0), (False, 1)])
@hide_params("expected_exit")
def test_clang_tidy_only_skips_ruff_and_cppcheck(tidy_ok: bool, expected_exit: int) -> None:
    args = [
        "--clang-tidy-only",
        "--compile-commands",
        str(NATIVE_INPUTS["--compile-commands"]),
        "--clang-tidy",
        "custom-clang-tidy",
        "-j",
        "3",
    ]
    with allure.step(f"Invoke --clang-tidy-only with mocked run_clang_tidy={tidy_ok}"):
        with (
            mock.patch.object(lint, "python_sources") as sources,
            mock.patch.object(lint, "run") as run,
            mock.patch.object(lint, "run_clang_tidy", return_value=tidy_ok) as tidy,
        ):
            result, _, _ = invoke(args)
        attach_json(
            "Clang-Tidy-only execution summary",
            {
                "tidy_ok": tidy_ok,
                "actual_exit": result,
                "executable": tidy.call_args.args[0],
                "jobs": tidy.call_args.args[2],
            },
        )

    with allure.step("Verify Ruff/Cppcheck skipped and Clang-Tidy status propagated"):
        check_eq(f"Exit code = {expected_exit}", result, expected_exit)
        check_eq("python_sources call count = 0", sources.call_count, 0)
        check_eq("Ruff/Cppcheck runner call count = 0", run.call_count, 0)
        check_eq("run_clang_tidy call count = 1", tidy.call_count, 1)
        check_eq("Forwarded clang-tidy executable = custom-clang-tidy", tidy.call_args.args[0], "custom-clang-tidy")
        check_eq("Forwarded worker jobs = 3", tidy.call_args.args[2], 3)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Clang-Tidy Routing")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lint", "clang-tidy")
@allure.title("Combined lint with --with-clang-tidy runs Ruff, Cppcheck, and Clang-Tidy (tidy_ok={tidy_ok} -> exit {expected_exit})")
@allure.description(
    "When `--with-clang-tidy` is enabled alongside combined lint, a Clang-Tidy failure must fail "
    "the overall run even when Ruff and Cppcheck succeed.\n\n"
    "This test verifies that:\n\n"
    "1. `--with-clang-tidy` executes Ruff, Cppcheck, and `run_clang_tidy`;\n"
    "2. Clang-Tidy status determines the combined exit code (`{expected_exit}`) when Ruff and Cppcheck pass.\n\n"
    "**Technical terms:**\n\n"
    "1. `--with-clang-tidy` — combined-lint flag enabling Clang-Tidy alongside Ruff and Cppcheck.\n"
    "2. `run_clang_tidy` — Clang-Tidy orchestration helper invoked after Cppcheck."
)
@pytest.mark.parametrize(("tidy_ok", "expected_exit"), [(True, 0), (False, 1)])
@hide_params("expected_exit")
def test_with_clang_tidy_runs_alongside_ruff_and_cppcheck(tidy_ok: bool, expected_exit: int) -> None:
    with allure.step(f"Invoke --with-clang-tidy with Ruff=True, Cppcheck=True, Clang-Tidy={tidy_ok}"):
        with (
            mock.patch.object(lint, "python_sources", return_value=[LINT_SCRIPT]),
            mock.patch.object(lint, "require_native_inputs", return_value=1),
            mock.patch.object(lint, "run", side_effect=[True, True]) as run,
            mock.patch.object(lint, "run_clang_tidy", return_value=tidy_ok) as tidy,
        ):
            result, _, _ = invoke(["--with-clang-tidy", *native_args()])
        called_tools = [call.args[0] for call in run.call_args_list]
        attach_json(
            "Combined + Clang-Tidy summary",
            {"tidy_ok": tidy_ok, "actual_exit": result, "tools": called_tools},
        )

    with allure.step("Verify all three analyzers ran and exit code matches Clang-Tidy outcome"):
        check_eq(f"Exit code = {expected_exit}", result, expected_exit)
        check_eq("Ruff and Cppcheck executed in order", called_tools, ["Ruff", "Cppcheck"])
        check_eq("run_clang_tidy call count = 1", tidy.call_count, 1)


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Static Analysis & Lint Routing")
@allure.story("Clang-Tidy Database Sanitization")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "lint", "clang-tidy")
@allure.title("Clang-Tidy database sanitization strips GCC-only flags, preserves defines, and infers MinGW target")
@allure.description(
    "MinGW GCC compilation flags such as `-mpreferred-stack-boundary` and `-mno-stackrealign` "
    "cause Clang-Tidy errors unless sanitized before analysis.\n\n"
    "This test verifies that:\n\n"
    "1. assembly `.S` entries are skipped while C++ `.cpp` entries are retained;\n"
    "2. GCC-only stack alignment flags are stripped without corrupting quoted `-D` macros or Windows include paths;\n"
    "3. `--target=i686-w64-windows-gnu` and `--sysroot` are inferred from the MinGW compiler path.\n\n"
    "**Technical terms:**\n\n"
    "1. `prepare_clang_tidy_database` — compile-database sanitizer producing Clang-compatible JSON and target flags.\n"
    "2. `i686-w64-windows-gnu` — 32-bit MinGW target triple passed via `--extra-arg` to Clang-Tidy."
)
def test_prepare_clang_tidy_database_sanitizes_flags_and_infers_mingw_target(lint_workspace: Path) -> None:
    with allure.step("Create synthetic MinGW toolchain layout and raw compile_commands.json"):
        mingw_root = lint_workspace / "mingw32"
        compiler = mingw_root / "bin" / "i686-w64-mingw32-g++.exe"
        compiler.parent.mkdir(parents=True)
        compiler.touch()
        (mingw_root / "i686-w64-mingw32").mkdir()

        cpp_a = lint_workspace / "src" / "a.cpp"
        asm_b = lint_workspace / "src" / "b.S"
        cpp_a.parent.mkdir(parents=True)
        cpp_a.touch()
        asm_b.touch()

        inc_win = lint_workspace / "inc\\nested"
        db_path = lint_workspace / "compile_commands.json"
        temp_out = lint_workspace / "sanitized"
        temp_out.mkdir()
        raw_db = [
            {
                "directory": str(lint_workspace),
                "file": "src\\a.cpp",
                "command": (
                    f'"{compiler}" -m32 -mpreferred-stack-boundary=2 -mno-stackrealign '
                    f'-DRO=LR\\"({inc_win})\\" -I "{inc_win}" -c src\\a.cpp'
                ),
            },
            {
                "directory": str(lint_workspace),
                "file": "src\\a.cpp",
                "arguments": [
                    str(compiler),
                    "-m32",
                    "-mpreferred-stack-boundary",
                    "2",
                    "-DFOO=1",
                    "-c",
                    "src\\a.cpp",
                ],
            },
            {
                "directory": str(lint_workspace),
                "file": "src\\b.S",
                "arguments": ["gcc", "-m32", "-c", "src/b.S"],
            },
        ]
        db_path.write_text(json.dumps(raw_db), encoding="utf-8")
        attach_json("Raw compile database entries", raw_db)

    with allure.step("Run prepare_clang_tidy_database and inspect sanitized output"):
        sanitized_db, unique_sources, extra_args = lint.prepare_clang_tidy_database(db_path, temp_out)
        sanitized_entries = json.loads(sanitized_db.read_text(encoding="utf-8"))
        attach_json(
            "Sanitized Clang-Tidy database output",
            {
                "unique_sources": [str(s) for s in unique_sources],
                "extra_args": extra_args,
                "entries": sanitized_entries,
            },
        )
        with allure.step("Verify inferred MinGW target, sysroot, and sanitized flags"):
            check_eq("Unique C++ sources = [a.cpp]", unique_sources, [cpp_a])
            check_in("Target triple inferred", "--extra-arg=--target=i686-w64-windows-gnu", extra_args)
            check_in("MinGW sysroot inferred", f"--extra-arg=--sysroot={mingw_root.as_posix()}", extra_args)
            check_eq("Sanitized entry count = 2 (assembly skipped)", len(sanitized_entries), 2)
            check_false(
                "-mpreferred-stack-boundary=2 stripped from entry 0",
                "-mpreferred-stack-boundary=2" in sanitized_entries[0]["arguments"],
            )
            check_false(
                "-mno-stackrealign stripped from entry 0",
                "-mno-stackrealign" in sanitized_entries[0]["arguments"],
            )
            check_in(
                "Quoted Windows macro preserved",
                f'-DRO=LR"({inc_win})"',
                sanitized_entries[0]["arguments"],
            )
            check_in("Include path preserved", str(inc_win), sanitized_entries[0]["arguments"])
            check_false(
                "Split -mpreferred-stack-boundary stripped from entry 1",
                "-mpreferred-stack-boundary" in sanitized_entries[1]["arguments"],
            )
            check_false(
                "Orphaned stack-boundary value '2' stripped from entry 1",
                "2" in sanitized_entries[1]["arguments"],
            )


if __name__ == "__main__":
    raise SystemExit(
        pytest.main(
            [
                "-c",
                str(_TESTS_ROOT / "pytest.ini"),
                "-o",
                f"rootdir={_TESTS_ROOT}",
                str(Path(__file__).resolve()),
                *sys.argv[1:],
            ]
        )
    )
