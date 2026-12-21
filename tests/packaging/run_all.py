#!/usr/bin/env python3
"""Run all public Python packaging test suites in one Python process."""

from __future__ import annotations

import os
from pathlib import Path
import sys
import time
import unittest


_DIR = Path(__file__).resolve().parent
_TESTS_ROOT = _DIR.parent
_PUBLIC_ROOT = _TESTS_ROOT.parent
_REQUIRED_MODULES = (
    "test_lint_modes",
    "locale_catalogs_test",
    "test_adapt_version",
    "test_final_stand_random_roster",
    "test_native_binaries",
    "test_native_hooks",
    "test_public_repo_integrity",
    "test_ui_typography_and_guest_rules",
    "test_lobby_copy_link_button",
)


def _discover_suite_paths() -> list[Path]:
    by_stem = {
        path.stem: path
        for pattern in ("test_*.py", "*_test.py")
        for path in _DIR.glob(pattern)
        if path.is_file()
    }
    missing = set(_REQUIRED_MODULES).difference(by_stem)
    if missing:
        print(f"Missing required packaging suites: {', '.join(sorted(missing))}", file=sys.stderr)
        sys.exit(1)
    return [by_stem[stem] for stem in sorted(by_stem)]


def _run_with_pytest(paths: list[Path]) -> int:
    import pytest

    for extra_path in (
        _TESTS_ROOT,
        _PUBLIC_ROOT / "packaging",
        _PUBLIC_ROOT / "scripts",
        _DIR,
    ):
        text = str(extra_path)
        if text not in sys.path:
            sys.path.insert(0, text)

    args = [
        "-c",
        str(_TESTS_ROOT / "pytest.ini"),
        "-o",
        f"rootdir={_TESTS_ROOT}",
        "-v",
    ]
    allure_dir = os.environ.get("LSS_ALLURE_RESULTS_DIR", "").strip()
    if allure_dir:
        Path(allure_dir).mkdir(parents=True, exist_ok=True)
        args.append(f"--alluredir={allure_dir}")
    args.extend(str(path) for path in paths)

    print(
        f"Public packaging tests (pytest): running {len(paths)} suites",
        flush=True,
    )
    return int(pytest.main(args))


def _run_with_unittest(paths: list[Path]) -> int:
    started = time.perf_counter()
    if str(_DIR) not in sys.path:
        sys.path.insert(0, str(_DIR))

    loader = unittest.defaultTestLoader
    suite = unittest.TestSuite()
    for path in paths:
        module = __import__(path.stem)
        loaded = loader.loadTestsFromModule(module)
        if not loaded.countTestCases():
            print(f"Public packaging tests: no tests discovered in {path.stem}", file=sys.stderr)
            return 1
        suite.addTests(loaded)

    total = suite.countTestCases()
    print(
        f"Public packaging tests: running {total} tests across {len(paths)} suites",
        flush=True,
    )
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    elapsed = time.perf_counter() - started
    print(f"Public packaging tests completed in {elapsed:.3f}s", flush=True)
    return 0 if result.wasSuccessful() else 1


def main() -> int:
    paths = _discover_suite_paths()
    if os.environ.get("LSS_USE_UNITTEST_RUNNER") != "1":
        try:
            import pytest  # noqa: F401
        except ImportError:
            pass
        else:
            return _run_with_pytest(paths)
    return _run_with_unittest(paths)


if __name__ == "__main__":
    sys.exit(main())
