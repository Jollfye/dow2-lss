"""Shared Allure 3 helpers and leaf assertion steps with stdlib fallback."""
from __future__ import annotations

from collections.abc import Callable, Iterable
from contextlib import nullcontext
import json
from typing import Any

try:
    import allure as _allure
except ImportError:  # pragma: no cover - allows bare python execution without pytest/allure
    _allure = None  # type: ignore[assignment]

try:
    import pytest as _pytest
except ImportError:  # pragma: no cover
    _pytest = None  # type: ignore[assignment]


class _NoOpAttachmentType:
    JSON = "application/json"
    TEXT = "text/plain"


class _NoOpParameterMode:
    DEFAULT = None
    HIDDEN = "hidden"
    MASKED = "masked"


class _NoOpSeverity:
    BLOCKER = "blocker"
    CRITICAL = "critical"
    NORMAL = "normal"
    MINOR = "minor"
    TRIVIAL = "trivial"


class _NoOpDynamic:
    def parameter(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def label(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def title(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def description(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def epic(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def feature(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def story(self, *_args: Any, **_kwargs: Any) -> None:
        pass

    def tag(self, *_args: Any, **_kwargs: Any) -> None:
        pass


class _NoOpAllure:
    attachment_type = _NoOpAttachmentType()
    parameter_mode = _NoOpParameterMode()
    severity_level = _NoOpSeverity()
    dynamic = _NoOpDynamic()

    @staticmethod
    def _identity_decorator(*_args: Any, **_kwargs: Any) -> Callable[[Any], Any]:
        def _wrap(fn: Any) -> Any:
            return fn
        return _wrap

    epic = staticmethod(_identity_decorator)
    feature = staticmethod(_identity_decorator)
    story = staticmethod(_identity_decorator)
    label = staticmethod(_identity_decorator)
    tag = staticmethod(_identity_decorator)
    severity = staticmethod(_identity_decorator)
    id = staticmethod(_identity_decorator)
    title = staticmethod(_identity_decorator)
    description = staticmethod(_identity_decorator)

    @staticmethod
    def step(_title: str) -> Any:
        return nullcontext()

    @staticmethod
    def attach(*_args: Any, **_kwargs: Any) -> None:
        pass


allure = _allure if _allure is not None else _NoOpAllure()


def hide_params(*names: str) -> Callable[[Any], Any]:
    if _pytest is not None:
        return _pytest.mark.allure_hide_params(*names)
    return lambda fn: fn


def attach_json(name: str, payload: Any) -> None:
    allure.attach(
        json.dumps(payload, ensure_ascii=False, indent=2),
        name=name,
        attachment_type=allure.attachment_type.JSON,
    )


def attach_text(name: str, content: str) -> None:
    allure.attach(
        content,
        name=name,
        attachment_type=allure.attachment_type.TEXT,
    )


def check_true(label: str, condition: bool) -> None:
    with allure.step(label):
        assert condition, label


def check_false(label: str, condition: bool) -> None:
    with allure.step(label):
        assert not condition, label


def check_eq(label: str, actual: Any, expected: Any) -> None:
    with allure.step(label):
        assert actual == expected, f"{label}: expected {expected!r}, got {actual!r}"


def check_ne(label: str, actual: Any, unexpected: Any) -> None:
    with allure.step(label):
        assert actual != unexpected, f"{label}: unexpected {unexpected!r}"


def check_in(label: str, member: Any, container: Iterable[Any]) -> None:
    with allure.step(label):
        assert member in container, f"{label}: {member!r} missing"
