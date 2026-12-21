"""Read directory entries and checked members from a supported SGA5 archive."""
from __future__ import annotations

from dataclasses import dataclass
import os
from pathlib import Path
import struct
from typing import Iterator, NamedTuple
import zlib

from ui.codec import toolchain


class Member(NamedTuple):
    path: str
    relative: int
    stored: int
    size: int
    flags: int


@dataclass(frozen=True)
class ArchiveIndex:
    path: Path
    identity: tuple
    data_start: int
    index_start: int
    raw: bytes
    directories: int
    directory_count: int
    files: int
    file_count: int
    names: int
    first_directory: int
    past_directory: int
    first_file: int
    past_file: int

    def name(self, relative: int) -> str:
        start = self.names + relative
        end = self.raw.find(b"\0", start)
        toolchain.require(self.names <= start <= end < len(self.raw) and
                          (start == self.names or self.raw[start - 1] == 0), "SGA_NAME_OFFSET", str(self.path))
        return self.raw[start:end].decode("ascii").replace("\\", "/").lower()

    def members(self, *, directory_prefix: str = "", directory_suffix: str = "") -> Iterator[Member]:
        for index in range(self.first_directory, self.past_directory):
            directory, _, _, first, end = struct.unpack_from("<IHHHH", self.raw, self.directories + 12 * index)
            folder = self.name(directory)
            if not folder.startswith(directory_prefix) or not folder.endswith(directory_suffix):
                continue
            toolchain.require(first <= end <= self.file_count and
                              (first == end or self.first_file <= first <= end <= self.past_file),
                              "SGA_FILE_SPAN", f"{self.path}: {folder}")
            for number in range(first, end):
                filename, relative, stored, size, _, flags = struct.unpack_from(
                    "<IIIIIH", self.raw, self.files + 22 * number)
                name = self.name(filename)
                toolchain.require(name and "/" not in name, "SGA_FILE_NAME", name)
                yield Member(f"{folder}/{name}" if folder else name, relative, stored, size, flags)

    def current(self) -> None:
        path = toolchain.checked_existing(self.path, "file", "SGA_ARCHIVE")
        toolchain.require(toolchain.file_identity(path.lstat()) == self.identity, "SGA_ARCHIVE_CHANGED", str(path))

    def fact(self) -> dict:
        return {"path": str(self.path), "bytes": self.identity[2], "index_bytes": len(self.raw),
                "index_sha256": toolchain.sha(self.raw)}

    def read_member(self, member: Member, pin: tuple[int, str]) -> bytes:
        size, digest = pin
        toolchain.require(member.size == size, "SGA_MEMBER_BOUNDS", member.path)
        payload = self.read_payload(member, size)
        toolchain.require(toolchain.sha(payload) == digest, "SGA_MEMBER_IDENTITY_MISMATCH", member.path)
        return payload

    def read_payload(self, member: Member, maximum_size: int) -> bytes:
        """Read a CRC-checked member of an archive that the caller has authenticated."""
        size = member.size
        offset = self.data_start + member.relative
        start = offset - 260
        toolchain.require(0 < size <= maximum_size and self.data_start <= start < offset and
                          0 < member.stored <= size and offset + member.stored <= self.index_start,
                          "SGA_MEMBER_BOUNDS", member.path)
        self.current()
        with self.path.open("rb") as stream:
            toolchain.require(toolchain.file_identity(os.fstat(stream.fileno())) == self.identity,
                              "SGA_ARCHIVE_CHANGED", str(self.path))
            stream.seek(start)
            prefix = stream.read(260)
            packed = stream.read(member.stored)
            toolchain.require(len(prefix) == 260 and len(packed) == member.stored and
                              toolchain.file_identity(os.fstat(stream.fileno())) == self.identity,
                              "SGA_MEMBER_READ", member.path)
        self.current()

        basename = prefix[:256].split(b"\0", 1)[0].decode("ascii").lower()
        toolchain.require(basename == member.path.rsplit("/", 1)[-1], "SGA_MEMBER_NAME", member.path)
        if member.flags in (256, 512):
            decoder = zlib.decompressobj()
            payload = decoder.decompress(packed, size + 1)
            toolchain.require(decoder.eof and not decoder.unused_data and not decoder.unconsumed_tail,
                              "SGA_MEMBER_STREAM", member.path)
        else:
            toolchain.require(member.flags == 0 and member.stored == size, "SGA_MEMBER_COMPRESSION", member.path)
            payload = packed
        crc, = struct.unpack_from("<I", prefix, 256)
        toolchain.require(len(payload) == size and zlib.crc32(payload) == crc,
                          "SGA_MEMBER_IDENTITY_MISMATCH", member.path)
        return payload


def read_index(raw_path: Path, alias: str) -> ArchiveIndex:
    path = toolchain.checked_existing(raw_path, "file", "SGA_ARCHIVE")
    before = toolchain.file_identity(path.lstat())
    with path.open("rb") as stream:
        opened = os.fstat(stream.fileno())
        header = stream.read(196)
        toolchain.require(len(header) == 196 and header[:12] == b"_ARCHIVE\x05\x00\x00\x00", "SGA_FORMAT", str(path))
        size, base, offset, end_index, _ = struct.unpack_from("<5I", header, 0xAC)
        toolchain.require(base == len(header) and offset >= base and end_index == 1 and
                          24 <= size <= 8 * 1024 * 1024 and offset + size == opened.st_size,
                          "SGA_INDEX_BOUNDS", str(path))
        stream.seek(offset)
        index = stream.read(size)
        after = toolchain.file_identity(os.fstat(stream.fileno()))
    toolchain.require(len(index) == size and before == toolchain.file_identity(opened) == after ==
                      toolchain.file_identity(path.lstat()), "SGA_ARCHIVE_CHANGED", str(path))

    toc, toc_count, dirs, dir_count, files, file_count, names, _ = struct.unpack_from("<IHIHIHIH", index)
    toolchain.require(toc == 24 and toc_count > 0 and dirs == toc + 138 * toc_count and
                      files == dirs + 12 * dir_count and names == files + 22 * file_count and names < size,
                      "SGA_INDEX_LAYOUT", str(path))
    matching = [row for row in struct.iter_unpack("<64s64s5H", index[toc:dirs])
                if row[0].split(b"\0", 1)[0].lower() == alias.encode("ascii").lower()]
    toolchain.require(len(matching) == 1, "SGA_INDEX_LAYOUT", str(path))
    _, _, first_dir, past_dir, first_file, past_file, root = matching[0]
    toolchain.require(first_dir <= root < past_dir <= dir_count and first_file <= past_file <= file_count,
                      "SGA_TOC_BOUNDS", str(path))
    return ArchiveIndex(path, before, base, offset, index, dirs, dir_count, files, file_count, names,
                        first_dir, past_dir, first_file, past_file)
