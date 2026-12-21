#!/usr/bin/env python3
"""Verify built LSS & LSSFS PE32 x86 binaries, imports, and exports (pure stdlib).

Runs in two modes:
  1. Unit-test mode (`python -B tests/packaging/test_native_binaries.py` or pytest):
     builds synthetic PE32 / PE32+ binaries in memory to verify fail-closed checks
     for architecture, MinGW/GCC runtime DLLs, non-System32 imports, and exports.
  2. Artifact mode (`--build-root <dir>`): inspects built `LSS.dll`,
     `LssLauncher.exe`, `LSSFS.dll`, and `LssFsLauncher.exe` under `<dir>`.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib
import os
import re
import struct
import sys
from contextlib import AbstractContextManager
from pathlib import Path
from typing import Any

try:
    import pytest as _real_pytest
except ImportError:  # pragma: no cover - allows pure-stdlib CLI execution
    _real_pytest = None  # type: ignore[assignment]

try:
    from allure_helpers import (
        allure,
        attach_json,
        check_eq,
        check_false,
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
    check_true = _allure_helpers.check_true
    hide_params = _allure_helpers.hide_params

_TESTS_ROOT = Path(__file__).resolve().parents[1]

if _real_pytest is not None:
    pytest = _real_pytest
else:  # pragma: no cover - pure-stdlib fallback for bare --build-root invocations
    class _MarkStub:
        @staticmethod
        def parametrize(*_args: Any, **_kwargs: Any):
            return lambda fn: fn

    class _RaisesContext(AbstractContextManager["_RaisesContext"]):
        def __init__(self, expected: type[BaseException], match: str | None = None) -> None:
            self.expected = expected
            self.match = match
            self.value: BaseException | None = None

        def __exit__(self, exc_type: type[BaseException] | None, exc: BaseException | None, _tb: object) -> bool:
            if exc is None:
                raise AssertionError(f"Expected {self.expected.__name__} to be raised")
            if exc_type is None or not issubclass(exc_type, self.expected):
                return False
            if self.match is not None and not re.search(self.match, str(exc)):
                raise AssertionError(f"Pattern {self.match!r} not found in {str(exc)!r}")
            self.value = exc
            return True

    class _PytestStub:
        mark = _MarkStub()

        @staticmethod
        def raises(expected: type[BaseException], *, match: str | None = None) -> _RaisesContext:
            return _RaisesContext(expected, match=match)

    pytest = _PytestStub()


IMAGE_DIRECTORY_ENTRY_EXPORT = 0
IMAGE_DIRECTORY_ENTRY_IMPORT = 1
IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT = 13

MACHINE_NAMES = {
    0x014C: "i386",
    0x8664: "amd64",
    0x01C0: "arm",
    0x01C4: "armv7",
    0xAA64: "arm64",
}

_APISET_PREFIXES = ("api-ms-win-", "ext-ms-win-")
GCC_RUNTIME_PATTERNS = ("libstdc++", "libgcc", "libwinpthread", "libssp", "libgomp")

TARGETS = (
    ("LSS.dll", Path("mingw-x86") / "LSS.dll", True),
    ("LssLauncher.exe", Path("mingw-x86") / "LssLauncher.exe", False),
    ("LSSFS.dll", Path("mingw-x86-lssfs") / "LSSFS.dll", True),
    ("LssFsLauncher.exe", Path("mingw-x86-lssfs") / "LssFsLauncher.exe", False),
)

_SYNTHETIC_SYS32 = frozenset({"kernel32.dll", "user32.dll", "advapi32.dll"})


class PeError(ValueError):
    pass


class PeImage:
    def __init__(self, data: bytes):
        self.data = data
        if len(data) < 0x40 or data[:2] != b"MZ":
            raise PeError("not a PE image (missing MZ)")
        self.pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if self.pe_off + 24 > len(data) or data[self.pe_off:self.pe_off + 4] != b"PE\0\0":
            raise PeError("not a PE image (missing PE signature)")

        coff = self.pe_off + 4
        self.machine = struct.unpack_from("<H", data, coff)[0]
        self.num_sections = struct.unpack_from("<H", data, coff + 2)[0]
        self.size_optional = struct.unpack_from("<H", data, coff + 16)[0]

        opt = coff + 20
        if self.size_optional < 2 or opt + self.size_optional > len(data):
            raise PeError("truncated optional header")
        self.magic = struct.unpack_from("<H", data, opt)[0]
        if self.magic == 0x10B:
            self.is_pe32 = True
            self.image_base = struct.unpack_from("<I", data, opt + 28)[0]
            num_dirs_off = opt + 92
            dirs_off = opt + 96
        elif self.magic == 0x20B:
            self.is_pe32 = False
            self.image_base = struct.unpack_from("<Q", data, opt + 24)[0]
            num_dirs_off = opt + 108
            dirs_off = opt + 112
        else:
            raise PeError(f"unknown optional header magic 0x{self.magic:04X}")

        self.num_dirs = struct.unpack_from("<I", data, num_dirs_off)[0]
        self.dirs_off = dirs_off

        sec_off = opt + self.size_optional
        self.sections: list[tuple[str, int, int, int, int]] = []
        for i in range(self.num_sections):
            off = sec_off + i * 40
            if off + 40 > len(data):
                raise PeError("truncated section table")
            name = data[off:off + 8].rstrip(b"\0").decode("latin-1")
            vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, off + 8)
            self.sections.append((name, vaddr, vsize, rawptr, rawsize))

    def rva_to_off(self, rva: int) -> int:
        for _name, vaddr, vsize, rawptr, rawsize in self.sections:
            span = max(vsize, rawsize)
            if vaddr <= rva < vaddr + span:
                off = rva - vaddr + rawptr
                if off < len(self.data):
                    return off
                raise PeError(f"rva 0x{rva:X} maps past end of file")
        if self.sections and rva < self.sections[0][1]:
            return rva
        raise PeError(f"rva 0x{rva:X} is not mapped by any section")

    def cstr(self, rva: int) -> str:
        off = self.rva_to_off(rva)
        end = self.data.find(b"\0", off)
        if end < 0:
            end = len(self.data)
        return self.data[off:end].decode("latin-1")

    def directory(self, index: int) -> tuple[int, int]:
        if index >= self.num_dirs:
            return (0, 0)
        return struct.unpack_from("<II", self.data, self.dirs_off + index * 8)

    def _descriptor_names(self, index: int, stride: int, name_field: int) -> list[str]:
        rva, size = self.directory(index)
        if not rva or not size:
            return []
        names: list[str] = []
        off = self.rva_to_off(rva)
        for i in range(size // stride + 1):
            entry = off + i * stride
            if entry + stride > len(self.data):
                break
            fields = struct.unpack_from("<" + "I" * (stride // 4), self.data, entry)
            if not any(fields):
                break
            name_rva = fields[name_field]
            if name_rva:
                names.append(self.cstr(name_rva))
        return names

    def imports(self) -> list[str]:
        return self._descriptor_names(IMAGE_DIRECTORY_ENTRY_IMPORT, 20, 3)

    def delay_imports(self) -> list[str]:
        return self._descriptor_names(IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT, 32, 1)


def exported_names(img: PeImage) -> list[str]:
    rva, size = img.directory(IMAGE_DIRECTORY_ENTRY_EXPORT)
    if not rva or not size:
        return []
    off = img.rva_to_off(rva)
    if off + 40 > len(img.data):
        raise PeError("export directory header out of bounds")
    fields = struct.unpack_from("<IIHHIIIIIII", img.data, off)
    nfunc, nname = fields[6], fields[7]
    funcs_rva, names_rva, ords_rva = fields[8], fields[9], fields[10]
    if nname > 8192 or nfunc > 8192:
        raise PeError(f"export directory counts out of bounds: nfunc={nfunc}, nname={nname}")
    names: list[str] = []
    if nfunc:
        _ = img.rva_to_off(funcs_rva)
    if not nname:
        return names
    names_off = img.rva_to_off(names_rva)
    ords_off = img.rva_to_off(ords_rva)
    for i in range(nname):
        name_rva = struct.unpack_from("<I", img.data, names_off + i * 4)[0]
        ordinal = struct.unpack_from("<H", img.data, ords_off + i * 2)[0]
        if ordinal >= nfunc:
            raise PeError(f"export ordinal {ordinal} >= nfunc {nfunc}")
        names.append(img.cstr(name_rva))
    return names


def system32_dlls() -> set[str]:
    win_root = os.environ.get("SystemRoot", r"C:\Windows")
    names: set[str] = set()
    for sub in ("System32", "SysWOW64"):
        folder = os.path.join(win_root, sub)
        try:
            names.update(entry.lower() for entry in os.listdir(folder))
        except OSError:
            pass
    return names


def non_system_imports(imports: list[str], sys32: set[str] | frozenset[str]) -> list[str]:
    out: list[str] = []
    for name in imports:
        low = name.lower()
        if low.startswith(_APISET_PREFIXES) or low in sys32:
            continue
        out.append(name)
    return out


def matches_gcc_runtime(names: list[str]) -> list[str]:
    return [name for name in names if any(pat in name.lower() for pat in GCC_RUNTIME_PATTERNS)]


def analyse_pe_bytes(raw: bytes, sys32: set[str] | frozenset[str] | None = None) -> dict[str, Any]:
    img = PeImage(raw)
    if sys32 is None:
        sys32 = system32_dlls()
    imps = sorted(set(img.imports()))
    delays = sorted(set(img.delay_imports()))
    all_imports = sorted(set(imps) | set(delays))
    return {
        "img": img,
        "machine": f"0x{img.machine:04X}",
        "machine_name": MACHINE_NAMES.get(img.machine, "unknown"),
        "is_pe32": img.is_pe32,
        "all_imports": all_imports,
        "gcc_runtime_imports": matches_gcc_runtime(all_imports),
        "non_system_imports": non_system_imports(all_imports, sys32) if sys32 else [],
        "system32_scanned": bool(sys32),
        "exports": exported_names(img),
    }


def check_binary_bytes(
    label: str, raw: bytes, is_dll: bool, sys32: set[str] | frozenset[str] | None = None
) -> dict[str, Any]:
    info = analyse_pe_bytes(raw, sys32=sys32)
    img: PeImage = info["img"]
    if not img.is_pe32 or img.machine != 0x014C:
        raise ValueError(f"{label} is not x86 PE32 (machine=0x{img.machine:04X})")
    if info["gcc_runtime_imports"]:
        raise ValueError(f"{label} links forbidden GCC runtime(s): {info['gcc_runtime_imports']}")
    if not info["system32_scanned"]:
        raise RuntimeError(f"{label}: System32 could not be enumerated")
    if info["non_system_imports"]:
        raise ValueError(f"{label} has non-System32 imports: {info['non_system_imports']}")
    if is_dll and "MuiStartDispatch" in info["exports"]:
        raise ValueError(f"{label} still exports retired MuiStartDispatch")
    return info


def check_binary(label: str, path: Path, is_dll: bool) -> None:
    if not path.is_file() or path.stat().st_size <= 0:
        raise FileNotFoundError(f"{label} missing or empty: {path}")
    raw = path.read_bytes()
    sha = hashlib.sha256(raw).hexdigest().upper()
    info = check_binary_bytes(label, raw, is_dll)
    print(f"  PASS {label:16s} size={len(raw):9d} B sha256={sha[:16]}... imports={','.join(info['all_imports'])}")


def _build_synthetic_pe(
    *,
    is_dll: bool = False,
    machine: int = 0x014C,
    magic: int = 0x010B,
    imports: tuple[str, ...] = ("KERNEL32.dll",),
    exports: tuple[str, ...] = (),
) -> bytes:
    lfanew = 0x40
    rdata_rva = 0x1000
    raw_ptr = 0x400
    rdata = bytearray()

    import_dir = (0, 0)
    if imports:
        imp_off = len(rdata)
        desc_size = (len(imports) + 1) * 20
        rdata.extend(b"\x00" * desc_size)
        for idx, dll_name in enumerate(imports):
            name_off = len(rdata)
            rdata.extend(dll_name.encode("ascii") + b"\x00")
            struct.pack_into("<IIIII", rdata, imp_off + idx * 20, 0, 0, 0, rdata_rva + name_off, 0)
        import_dir = (rdata_rva + imp_off, desc_size)

    export_dir = (0, 0)
    if exports:
        exp_off = len(rdata)
        rdata.extend(b"\x00" * 40)
        funcs_off = len(rdata)
        rdata.extend(struct.pack("<" + "I" * len(exports), *([rdata_rva] * len(exports))))
        names_off = len(rdata)
        rdata.extend(b"\x00" * (4 * len(exports)))
        ords_off = len(rdata)
        rdata.extend(b"\x00" * (2 * len(exports)))
        for idx, exp_name in enumerate(exports):
            str_off = len(rdata)
            rdata.extend(exp_name.encode("ascii") + b"\x00")
            struct.pack_into("<I", rdata, names_off + idx * 4, rdata_rva + str_off)
            struct.pack_into("<H", rdata, ords_off + idx * 2, idx)
        struct.pack_into(
            "<IIHHIIIIIII", rdata, exp_off,
            0, 0, 0, 0, 0, 1, len(exports), len(exports),
            rdata_rva + funcs_off,
            rdata_rva + names_off,
            rdata_rva + ords_off,
        )
        export_dir = (rdata_rva + exp_off, len(rdata) - exp_off)

    dos = bytearray(lfanew)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, lfanew)

    opt_size = 0xE0 if magic == 0x010B else 0xF0
    characteristics = 0x2102 if is_dll else 0x0102
    nt = b"PE\x00\x00" + struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, opt_size, characteristics)

    opt = bytearray(opt_size)
    struct.pack_into("<H", opt, 0, magic)
    if magic == 0x010B:
        struct.pack_into("<I", opt, 28, 0x10000000 if is_dll else 0x00400000)
        struct.pack_into("<I", opt, 92, 16)
        dirs_off = 96
    else:
        struct.pack_into("<Q", opt, 24, 0x180000000 if is_dll else 0x140000000)
        struct.pack_into("<I", opt, 108, 16)
        dirs_off = 112
    struct.pack_into("<II", opt, dirs_off + IMAGE_DIRECTORY_ENTRY_EXPORT * 8, *export_dir)
    struct.pack_into("<II", opt, dirs_off + IMAGE_DIRECTORY_ENTRY_IMPORT * 8, *import_dir)

    raw_size = max(0x100, len(rdata))
    sec = b".rdata\x00\x00" + struct.pack("<IIIIIIHHI", raw_size, rdata_rva, raw_size, raw_ptr, 0, 0, 0, 0, 0x40000040)
    header = (bytes(dos) + nt + bytes(opt) + sec).ljust(raw_ptr, b"\x00")
    return header + bytes(rdata).ljust(raw_size, b"\x00")


def _serializable_pe_summary(info: dict[str, Any]) -> dict[str, Any]:
    return {
        "machine": info["machine"],
        "machine_name": info["machine_name"],
        "is_pe32": info["is_pe32"],
        "all_imports": info["all_imports"],
        "gcc_runtime_imports": info["gcc_runtime_imports"],
        "non_system_imports": info["non_system_imports"],
        "exports": info["exports"],
    }


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("PE32 Binary & Import Validation")
@allure.story("Valid x86 Release Binaries")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "pe32")
@allure.title("Valid x86 PE32 executable and DLL pass import and export checks")
@allure.description(
    "A player launching the installed mod relies on self-contained 32-bit binaries that run on "
    "standard Windows without missing runtime DLLs or retired entrypoints.\n\n"
    "This test verifies that:\n\n"
    "1. an x86 PE32 launcher importing only Windows System32 DLLs passes inspection;\n"
    "2. an x86 PE32 runtime DLL exporting `LssModEntry` passes without retired exports.\n\n"
    "**Technical terms:**\n\n"
    "1. `PE32` — 32-bit Windows Portable Executable format with optional header magic `0x010B` and machine `0x014C`.\n"
    "2. `System32` — standard Windows system DLL directory permitted for runtime imports.\n"
    "3. `MuiStartDispatch` — retired native export forbidden in current release DLLs."
)
def test_valid_x86_pe32_and_dll_exports_pass() -> None:
    with allure.step("Build synthetic x86 PE32 executable and DLL images"):
        exe = _build_synthetic_pe(is_dll=False, imports=("KERNEL32.dll", "USER32.dll"))
        dll = _build_synthetic_pe(is_dll=True, imports=("KERNEL32.dll",), exports=("LssModEntry",))
        attach_json(
            "Synthetic binary fixture sizes",
            {"exe_bytes": len(exe), "dll_bytes": len(dll), "sys32_allowlist": sorted(_SYNTHETIC_SYS32)},
        )

    with allure.step("Inspect executable PE32 metadata and System32 imports"):
        info_exe = check_binary_bytes("Sample.exe", exe, is_dll=False, sys32=_SYNTHETIC_SYS32)
        attach_json("Sample.exe PE inspection summary", _serializable_pe_summary(info_exe))
        with allure.step("Verify executable imports and architecture"):
            check_true("Executable uses 32-bit PE32 format = True", bool(info_exe["is_pe32"]))
            check_eq("Executable machine = 0x014C", info_exe["machine"], "0x014C")
            check_eq("Executable imports = [KERNEL32.dll, USER32.dll]", info_exe["all_imports"], ["KERNEL32.dll", "USER32.dll"])
            check_eq("Non-System32 imports = []", info_exe["non_system_imports"], [])

    with allure.step("Inspect runtime DLL exports and imports"):
        info_dll = check_binary_bytes("Sample.dll", dll, is_dll=True, sys32=_SYNTHETIC_SYS32)
        attach_json("Sample.dll PE inspection summary", _serializable_pe_summary(info_dll))
        with allure.step("Verify DLL export table and absence of GCC runtimes"):
            check_eq("DLL exports = [LssModEntry]", info_dll["exports"], ["LssModEntry"])
            check_false("Retired MuiStartDispatch absent = True", "MuiStartDispatch" in info_dll["exports"])
            check_eq("GCC runtime imports = []", info_dll["gcc_runtime_imports"], [])


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("PE32 Binary & Import Validation")
@allure.story("Architecture Guardrails")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "pe32")
@allure.title("Non-x86 PE32+ (AMD64) binary fails closed")
@allure.description(
    "Dawn of War II: Retribution is a 32-bit game, so a 64-bit launcher or runtime DLL would "
    "fail to load when a player clicks Play.\n\n"
    "This test verifies that:\n\n"
    "1. a 64-bit PE32+ binary (`amd64` / `0x8664`) is rejected before release packaging succeeds.\n\n"
    "**Technical terms:**\n\n"
    "1. `PE32+` — 64-bit Portable Executable format with optional header magic `0x020B`.\n"
    "2. `0x8664` — COFF machine identifier for AMD64 / x86-64 binaries."
)
def test_non_x86_pe32_plus_fails_closed() -> None:
    with allure.step("Build synthetic 64-bit PE32+ executable image"):
        pe64 = _build_synthetic_pe(machine=0x8664, magic=0x020B, imports=("KERNEL32.dll",))
        attach_json("Synthetic PE32+ header specification", {"machine": "0x8664", "magic": "0x020B", "bytes": len(pe64)})

    with allure.step("Verify validator rejects PE32+ architecture"):
        with pytest.raises(ValueError, match="not x86 PE32") as exc_info:
            check_binary_bytes("Bad64.exe", pe64, is_dll=False, sys32=_SYNTHETIC_SYS32)
        attach_json("Rejected binary error", {"error": str(exc_info.value)})
        check_true("Error mentions 'not x86 PE32' = True", "not x86 PE32" in str(exc_info.value))


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("PE32 Binary & Import Validation")
@allure.story("Static Runtime Dependency Guardrails")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "pe32")
@allure.title("Forbidden MinGW GCC runtime import fails closed: {dll_name}")
@allure.description(
    "Players should never need MinGW runtime DLLs installed alongside the game; dynamic GCC "
    "runtime dependencies would crash on clean Windows machines.\n\n"
    "This test verifies that:\n\n"
    "1. any release binary importing a dynamic MinGW/GCC runtime DLL (`libgcc`, `libstdc++`, or "
    "`libwinpthread`) is rejected fail-closed.\n\n"
    "**Technical terms:**\n\n"
    "1. `GCC_RUNTIME_PATTERNS` — forbidden dynamic runtime DLL prefixes checked across import and delay-import tables.\n"
    "2. `PE32` — 32-bit Windows executable and DLL import container parsed from `.rdata`."
)
@pytest.mark.parametrize(
    ("case_id", "dll_name"),
    [
        ("libgcc", "libgcc_s_dw2-1.dll"),
        ("libstdcxx", "libstdc++-6.dll"),
        ("libwinpthread", "libwinpthread-1.dll"),
    ],
)
@hide_params("case_id")
def test_forbidden_gcc_runtime_imports_fail_closed(case_id: str, dll_name: str) -> None:
    with allure.step(f"Build synthetic DLL importing forbidden runtime {dll_name}"):
        pe = _build_synthetic_pe(is_dll=True, imports=("KERNEL32.dll", dll_name))
        attach_json(
            "Synthetic binary import table",
            {"case_id": case_id, "imports": ["KERNEL32.dll", dll_name], "bytes": len(pe)},
        )

    with allure.step(f"Verify validator refuses {dll_name} import"):
        with pytest.raises(ValueError, match="forbidden GCC runtime") as exc_info:
            check_binary_bytes("BadRuntime.dll", pe, is_dll=True, sys32=_SYNTHETIC_SYS32)
        attach_json("Rejected GCC runtime error", {"dll_name": dll_name, "error": str(exc_info.value)})
        check_true("Error mentions 'forbidden GCC runtime' = True", "forbidden GCC runtime" in str(exc_info.value))
        check_true(f"Error names {dll_name} = True", dll_name in str(exc_info.value))


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("PE32 Binary & Import Validation")
@allure.story("System32 Import Allowlist Guardrails")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "pe32")
@allure.title("Non-System32 third-party DLL import fails closed")
@allure.description(
    "The installed launcher and runtime DLL must depend only on built-in Windows system libraries "
    "so they work out of the box on every player's PC.\n\n"
    "This test verifies that:\n\n"
    "1. importing an unapproved third-party DLL (`custom_foreign_dep.dll`) is rejected fail-closed.\n\n"
    "**Technical terms:**\n\n"
    "1. `non_system_imports` — imports outside Windows `System32`/`SysWOW64` and `api-ms-win-`/`ext-ms-win-` API sets.\n"
    "2. `System32` — baseline Windows DLL directory used as the runtime dependency allowlist."
)
def test_non_system32_import_fails_closed() -> None:
    with allure.step("Build synthetic executable importing custom_foreign_dep.dll"):
        pe = _build_synthetic_pe(imports=("KERNEL32.dll", "custom_foreign_dep.dll"))
        attach_json("Synthetic foreign import binary", {"imports": ["KERNEL32.dll", "custom_foreign_dep.dll"]})

    with allure.step("Verify validator rejects non-System32 import"):
        with pytest.raises(ValueError, match="non-System32 imports") as exc_info:
            check_binary_bytes("ForeignImport.exe", pe, is_dll=False, sys32=_SYNTHETIC_SYS32)
        attach_json("Rejected foreign import error", {"error": str(exc_info.value)})
        check_true("Error mentions 'non-System32 imports' = True", "non-System32 imports" in str(exc_info.value))
        check_true("Error names custom_foreign_dep.dll = True", "custom_foreign_dep.dll" in str(exc_info.value))


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("PE32 Binary & Import Validation")
@allure.story("Retired Export Guardrails")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "pe32")
@allure.title("Retired MuiStartDispatch DLL export fails closed")
@allure.description(
    "Current builds use in-game ActionScript callbacks for local match start rather than the "
    "retired native detour export.\n\n"
    "This test verifies that:\n\n"
    "1. a runtime DLL that still exports `MuiStartDispatch` is rejected fail-closed.\n\n"
    "**Technical terms:**\n\n"
    "1. `MuiStartDispatch` — legacy native start detour symbol removed from current LSS/LSSFS DLLs.\n"
    "2. `IMAGE_DIRECTORY_ENTRY_EXPORT` — PE32 export directory inspected for symbol names."
)
def test_retired_mui_start_dispatch_export_fails_closed() -> None:
    with allure.step("Build synthetic DLL exporting retired MuiStartDispatch"):
        dll = _build_synthetic_pe(is_dll=True, imports=("KERNEL32.dll",), exports=("MuiStartDispatch",))
        attach_json("Synthetic DLL export table", {"exports": ["MuiStartDispatch"], "bytes": len(dll)})

    with allure.step("Verify validator rejects retired export"):
        with pytest.raises(ValueError, match="MuiStartDispatch") as exc_info:
            check_binary_bytes("LegacyExport.dll", dll, is_dll=True, sys32=_SYNTHETIC_SYS32)
        attach_json("Rejected export error", {"error": str(exc_info.value)})
        check_true("Error mentions 'MuiStartDispatch' = True", "MuiStartDispatch" in str(exc_info.value))


def _run_standalone_tests() -> int:
    test_valid_x86_pe32_and_dll_exports_pass()
    test_non_x86_pe32_plus_fails_closed()
    for case_id, dll_name in (
        ("libgcc", "libgcc_s_dw2-1.dll"),
        ("libstdcxx", "libstdc++-6.dll"),
        ("libwinpthread", "libwinpthread-1.dll"),
    ):
        test_forbidden_gcc_runtime_imports_fail_closed(case_id, dll_name)
    test_non_system32_import_fails_closed()
    test_retired_mui_start_dispatch_export_fails_closed()
    print("NATIVE_BINARIES_SELFTEST OK: 7 standalone unit checks passed")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, add_help=False)
    ap.add_argument("--build-root", type=Path, default=None, help="Directory holding mingw-x86 / mingw-x86-lssfs outputs")
    ap.add_argument("--allow-missing", action="store_true", help="Skip binaries not yet built")
    args, rest = ap.parse_known_args(argv)

    if args.build_root is None:
        if args.allow_missing:
            print("NATIVE_BINARIES FAIL: --allow-missing requires --build-root", file=sys.stderr)
            return 2
        if _real_pytest is not None:
            pytest_args = [
                "-c",
                str(_TESTS_ROOT / "pytest.ini"),
                "-o",
                f"rootdir={_TESTS_ROOT}",
                str(Path(__file__).resolve()),
                *rest,
            ]
            return int(_real_pytest.main(pytest_args))
        return _run_standalone_tests()

    build_root = args.build_root
    checked = 0
    for label, rel, is_dll in TARGETS:
        path = build_root / rel
        if not path.exists() and args.allow_missing:
            print(f"  SKIP {label:16s} not present at {path}")
            continue
        check_binary(label, path, is_dll)
        checked += 1
    if checked == 0 and not args.allow_missing:
        raise RuntimeError(f"no binaries verified under {build_root}")
    print(f"NATIVE_BINARIES OK: checked={checked} root={build_root}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except (PeError, OSError, RuntimeError, ValueError) as exc:
        print(f"NATIVE_BINARIES FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
