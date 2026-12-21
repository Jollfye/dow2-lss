"""Read the field names and typed entries in Retribution attribute records."""
from __future__ import annotations

import struct
from typing import NamedTuple

BOOLEAN, FLOAT, INTEGER, STRING, TABLE = range(5)


class FormatError(ValueError):
    def __init__(self, section: str, detail: str):
        super().__init__(detail)
        self.section = section


def read_megabinary(data: bytes) -> tuple[list[str], list[tuple[int, int]]]:
    if int.from_bytes(data[:4], "little") != 0x12345678:
        raise FormatError("megabinary_framing", "the header magic is not 0x12345678")
    count = int.from_bytes(data[4:8], "little")
    position = 8
    names = []
    for _ in range(count):
        size = int.from_bytes(data[position:position + 4], "little")
        start = position + 4
        if not 0 < size <= 512 or start + size > len(data):
            raise FormatError("megabinary_framing", f"name {len(names)} has an invalid length {size}")
        names.append(data[start:start + size].decode("latin-1"))
        position = start + size
    records = []
    while position + 4 <= len(data):
        size = int.from_bytes(data[position:position + 4], "little")
        start = position + 4
        if not size or start + size > len(data):
            break
        records.append((start, size))
        position = start + size
    if len(records) != count:
        raise FormatError("megabinary_framing", f"{len(records)} record bodies for {count} names")
    return names, records


def read_fieldnames(raw: bytes) -> list[str]:
    count = int.from_bytes(raw[:4], "little")
    end = 4 + 4 * count
    keys = []
    for index in range(count):
        start = 4 + int.from_bytes(raw[4 + 4 * index:8 + 4 * index], "little")
        stop = raw.find(b"\0", start)
        if start != end or stop < start or any(byte < 32 or byte > 126 for byte in raw[start:stop]):
            raise FormatError("fieldnames", f"key {index}")
        keys.append(raw[start:stop].decode("ascii"))
        end = stop + 1
    if end != len(raw):
        raise FormatError("fieldnames", "strings do not consume the file")
    return keys


class Field(NamedTuple):
    name: str
    kind: int
    value: int
    offset: int


class RbfDocument:
    def __init__(self, data: bytes, keys: list[str], *, offset: int = 0):
        if len(data) < 40 or data[:8] != b"RBF V0.1":
            raise FormatError("framing", f"body {offset}")
        table, tables, index, indices, entry, entries, string, strings = struct.unpack_from("<8I", data, 8)
        if not (table == 40 and table + 8 * tables == index and index + 4 * indices == entry
                and entry + 8 * entries == string and string + strings == len(data)):
            raise FormatError("framing", f"section bounds at {offset}")
        self.data, self.keys, self.offset = data, keys, offset
        self.table, self.tables = table, tables
        self.index, self.indices = index, indices
        self.entry, self.entries = entry, entries
        self.string = string

    def fields(self, table: int) -> list[Field]:
        if not 0 <= table < self.tables:
            raise FormatError("reference", f"table {table}")
        count, first = struct.unpack_from("<2I", self.data, self.table + 8 * table)
        # A single entry points straight to the data table.
        if count == 1:
            entry_ids = (first,)
        else:
            if first + count > self.indices:
                raise FormatError("reference", f"table {table} index span")
            entry_ids = struct.unpack_from(f"<{count}I", self.data, self.index + 4 * first)
        result = []
        for entry_id in entry_ids:
            if entry_id >= self.entries:
                raise FormatError("reference", f"data {entry_id}")
            position = self.entry + 8 * entry_id
            kind, key, raw = struct.unpack_from("<HHI", self.data, position)
            if kind > TABLE or key >= len(self.keys):
                raise FormatError("reference", f"type/key at data {entry_id}")
            result.append(Field(self.keys[key], kind, raw, self.offset + position + 4))
        return result

    def field(self, table: int, name: str, kind: int) -> Field:
        found = [field for field in self.fields(table) if field.name == name]
        if len(found) != 1 or found[0].kind != kind:
            raise FormatError("field", f"{self.offset}: {name} expected one type{kind} field")
        return found[0]

    def text(self, value: int) -> str:
        start = self.string + value
        if start + 4 > len(self.data):
            raise FormatError("reference", f"string {value}")
        size, = struct.unpack_from("<I", self.data, start)
        end = start + 4 + size
        if end > len(self.data):
            raise FormatError("reference", f"string {value} length")
        return self.data[start + 4:end].decode("utf-8")
