"""Shared helpers for local game-asset and movie producer regressions."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys

ASSETS_TESTS_DIR = Path(__file__).resolve().parent
PUBLIC = ASSETS_TESTS_DIR.parents[1]
PACKAGING = PUBLIC / "packaging"
OUT = PUBLIC / "out"

if str(ASSETS_TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(ASSETS_TESTS_DIR))
if str(PACKAGING) not in sys.path:
    sys.path.insert(0, str(PACKAGING))

from ui.codec import toolchain  # noqa: E402

_REPARSE = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)


def require(condition: bool, detail: str) -> None:
    if not condition:
        raise AssertionError(detail)


def identity(path: Path) -> tuple[int, str]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
            size += len(chunk)
    return size, digest.hexdigest().upper()


def stat_identity(path: Path) -> tuple[int, int, int]:
    info = path.lstat()
    return (info.st_size, info.st_mtime_ns, info.st_nlink)


def safe_directory(path: Path) -> None:
    for item in reversed((path, *path.parents)):
        info = item.lstat()
        require(
            stat.S_ISDIR(info.st_mode)
            and not stat.S_ISLNK(info.st_mode)
            and not (getattr(info, "st_file_attributes", 0) & _REPARSE),
            f"directory is not a plain directory: {item}",
        )


def validate_run_id(run_id: str) -> str:
    require(re.fullmatch(r"[a-z0-9]{1,20}", run_id) is not None, f"invalid run id: {run_id}")
    return run_id


def run_subprocess(command: list[str], *, timeout: int = 240, cwd: Path = PUBLIC) -> subprocess.CompletedProcess:
    return subprocess.run(
        command,
        cwd=cwd,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
        check=False,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    )


def assert_refusal(result: subprocess.CompletedProcess, reason: str, *, exact: bool = False) -> None:
    require(result.returncode == 2, f"expected refusal 2, got {result.returncode}: {result.stderr}")
    response = json.loads(result.stderr)
    got_reason = response.get("reason", "")
    matched = got_reason == reason if exact else got_reason.startswith(reason)
    require(response.get("status") == "REFUSED" and matched, f"expected {reason}, got {response}")


def expect_toolchain_refusal(function, reason: str) -> None:
    try:
        function()
    except toolchain.Refusal as exc:
        require(exc.reason == reason, f"expected {reason}, got {exc.reason}: {exc.detail}")
    else:
        raise AssertionError(f"expected {reason}")


def ensure_out() -> Path:
    safe_directory(PUBLIC)
    if not os.path.lexists(OUT):
        OUT.mkdir()
    safe_directory(OUT)
    return OUT


def cleanup_out_prefix(prefix: str) -> None:
    if not os.path.lexists(OUT):
        return
    safe_directory(OUT)
    resolved_out = OUT.resolve(strict=True)
    for child in list(OUT.iterdir()):
        if not child.name.startswith(prefix):
            continue
        info = child.lstat()
        require(
            stat.S_ISDIR(info.st_mode)
            and not stat.S_ISLNK(info.st_mode)
            and not (getattr(info, "st_file_attributes", 0) & _REPARSE)
            and child.resolve(strict=True).parent == resolved_out,
            f"refusing unsafe cleanup target: {child}",
        )
        shutil.rmtree(child)
