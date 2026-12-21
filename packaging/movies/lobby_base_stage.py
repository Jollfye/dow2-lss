"""Validate movie structure and record producer source identities."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import stat
import struct
import sys

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
from ui.codec import gfx_codec  # noqa: E402


class Refusal(Exception):
    def __init__(self, name: str, detail: str = ""):
        super().__init__(name)
        self.name, self.detail = name, detail


def require(condition: bool, name: str, detail: str = "") -> None:
    if not condition:
        raise Refusal(name, detail)


def file_id(value: os.stat_result) -> tuple:
    return value.st_dev, value.st_ino, value.st_size, value.st_mtime_ns


def file_fact(raw_path: Path, label: str) -> tuple[dict, tuple]:
    """Record the source/tool actually used and refuse changes during the read."""
    try:
        path = raw_path.resolve(strict=True)
        with path.open("rb") as stream:
            before = os.fstat(stream.fileno())
            require(stat.S_ISREG(before.st_mode), label + "_unreadable", "not a regular file")
            hasher = hashlib.sha256()
            total = 0
            for block in iter(lambda: stream.read(1024 * 1024), b""):
                hasher.update(block)
                total += len(block)
            after = os.fstat(stream.fileno())
        final = path.stat()
    except OSError as exc:
        raise Refusal(label + "_unreadable", str(exc)) from exc
    require(
        file_id(before) == file_id(after) == file_id(final) and total == after.st_size,
        label + "_changed_during_read",
    )
    return {"path": str(path), "bytes": total, "sha256": hasher.hexdigest().upper()}, file_id(after)


def movie_shape(raw: bytes, label: str, tag_count: int) -> dict:
    """Check the complete top-level tag stream used by the transformation."""
    try:
        movie = gfx_codec.Movie(raw, label)
        require(
            movie.sig == b"GFX" and movie.version == 8 and movie.file_length == len(raw),
            label + "_header_mismatch",
        )
        require(len(movie.tags) == tag_count, label + "_tag_count_mismatch")
        position = movie.first_tag
        for index, tag in enumerate(movie.tags):
            end = tag.body + tag.len
            require(
                tag.off == position
                and tag.body >= tag.off + 2
                and end <= len(raw)
                and len(tag.raw) == end - tag.off,
                label + "_tag_bounds_mismatch",
            )
            require(
                tag.code != 0 or (index == len(movie.tags) - 1 and tag.len == 0), label + "_end_tag_mismatch"
            )
            position = end
        require(movie.tags and movie.tags[-1].code == 0 and position == len(raw), label + "_end_tag_mismatch")
        return {
            "tags": len(movie.tags),
            "first_tag": movie.first_tag,
            "file_length": movie.file_length,
            "version": movie.version,
        }
    except (ValueError, IndexError, struct.error, SystemExit) as exc:
        raise Refusal(label + "_malformed", str(exc)) from exc
