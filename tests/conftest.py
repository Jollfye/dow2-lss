"""Pytest configuration and Allure 3 test-documentation hooks."""
from __future__ import annotations

try:
    import allure
except ImportError:  # pragma: no cover - standalone Python fallback
    allure = None  # type: ignore[assignment]

import pytest


def pytest_configure(config: pytest.Config) -> None:
    config.addinivalue_line(
        "markers",
        "allure_hide_params(*names): hide specified parametrize arguments in Allure report parameters.",
    )


@pytest.hookimpl(tryfirst=True)
def pytest_runtest_setup(item: pytest.Item) -> None:
    if allure is None:
        return

    if hasattr(item, "callspec"):
        marker = item.get_closest_marker("allure_hide_params")
        if marker is not None:
            for param_name in marker.args:
                if param_name in item.callspec.params:
                    allure.dynamic.parameter(
                        param_name,
                        item.callspec.params[param_name],
                        mode=allure.parameter_mode.HIDDEN,
                    )

    if hasattr(item, "iter_markers"):
        has_allure_labels = any(
            mark.name in {"allure_label", "allure_id"}
            for mark in item.iter_markers()
        )
        if not has_allure_labels:
            allure.dynamic.epic("Packaging & Build")
            allure.dynamic.feature("Legacy Unittest Suite")
            allure.dynamic.story(item.path.name)
            allure.dynamic.label("layer", "module")
            allure.dynamic.tag("python")
            allure.dynamic.tag("legacy-unittest")
            allure.dynamic.label("owner", "lss-packaging")
