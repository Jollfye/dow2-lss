#!/usr/bin/env python3
"""Verify shipped native hook windows, byte pins, and ABI contracts.

Runs in two modes:
  1. Static mode (CI-safe, pure stdlib, zero game files): verifies all shipped
     hook windows in `public/src/` and `game_state_profile.h.in` are declared,
     pairwise disjoint, and clear of Final Stand `LastStandPatch.dll` sites;
     checks C++ `k*Va`/`k*Bytes` byte-pin discovery, retired Start detour
     guards, the 116-byte GameStop stub geometry, and in-memory negative
     controls (`python -B tests/packaging/test_native_hooks.py` or pytest).
  2. Game-image mode (local `--game-exe <path-to-DOW2.exe>`): additionally checks
     DOW2.exe SHA-256 and PE32 headers, verifies every C++ byte pin against the
     pinned game executable, verifies Start/Debrief/GameStop ABI bytes, and —
     when Capstone is installed locally or via `--capstone-path` — verifies
     whole-instruction hook boundaries and decoded control-flow targets.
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
from dataclasses import dataclass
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
    check_true = _allure_helpers.check_true
    hide_params = _allure_helpers.hide_params

_TESTS_ROOT = Path(__file__).resolve().parents[1]

if _real_pytest is not None:
    pytest = _real_pytest
else:  # pragma: no cover - pure-stdlib fallback for bare --game-exe invocations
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


PUBLIC = Path(__file__).resolve().parents[2]
EXPECTED_SHA256 = "4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E"
EXPECTED_MACHINE = 0x014C
EXPECTED_TIMEDATESTAMP = 0x57080767
EXPECTED_SIZE_OF_IMAGE = 0x01375000
IMAGE_BASE = 0x00400000
EXPECTED_TEXT_RVA = 0x1000
EXPECTED_TEXT_RAW = 0x1000
MIN_EXPECTED_BYTE_PINS = 100

FS_PATCH_WINDOWS = (
    ("LastStandPatch_site1", 0x0053D277, 16),
    ("LastStandPatch_site2", 0x00446167, 16),
)

# Shipped code-patch windows in public sources (public_relative_path, label, static_va, stolen_bytes).
SHIPPED_HOOK_WINDOWS = (
    ("scripts/game_inputs/templates/game_state_profile.h.in", "validate_entry", 0x0041A271, 17),
    ("src/adapters/dow2/match/match_mission_bridge.cpp", "match_mission_bridge", 0x00427ABE, 6),
    ("src/adapters/dow2/match/match_participant_identity.cpp", "participant_identity", 0x0041B39A, 5),
    ("src/adapters/dow2/match/match_participant_identity.cpp", "descriptor_build_site", 0x00423286, 5),
    ("src/adapters/dow2/match/match_participant_identity.cpp", "get_rand_site", 0x008D1CB4, 8),
    ("src/adapters/dow2/match/match_participant_identity.cpp", "player_record_site", 0x007E73D0, 6),
    ("src/adapters/dow2/match/match_participant_identity.cpp", "member_getter_site", 0x005F6EA6, 5),
    ("src/adapters/dow2/match_admission/lobby_host_registration.cpp", "host_registration", 0x004486EE, 5),
    ("src/adapters/dow2/match_admission/lobby_host_registration.cpp", "host_reg_latch", 0x004798A1, 5),
    ("src/adapters/dow2/match_admission/lobby_player_validation.cpp", "player_validation", 0x00449544, 5),
    ("src/adapters/dow2/match_admission/lobby_player_validation.cpp", "player_creation", 0x00478E69, 6),
    ("src/adapters/dow2/match_admission/lobby_start_eligibility.cpp", "start_eligibility", 0x0044874D, 6),
    ("src/adapters/dow2/match_admission/lobby_start_slots.cpp", "start_slots_builder", 0x004461FF, 5),
    ("src/adapters/dow2/match_admission/lobby_start_slots.cpp", "start_slots_maty", 0x0045BA6F, 5),
    ("src/adapters/dow2/match_admission/lobby_start_slots.cpp", "start_slots_solo_validate", 0x0041A73B, 11),
    ("src/adapters/dow2/match_admission/lobby_start_slots.cpp", "start_slots_host_race_reader", 0x00446B0E, 5),
    ("src/adapters/dow2/match_admission/lobby_start_slots.cpp", "start_slots_race_before", 0x0044680C, 7),
    ("src/adapters/dow2/match_admission/lobby_start_slots.cpp", "start_slots_race_restore", 0x00446879, 7),
    ("src/adapters/dow2/network/lobby_invite_ipc_server.cpp", "stale_invite_error", 0x0045CCFB, 6),
    ("src/adapters/dow2/network/online_compatibility_identity.cpp", "online_compat_identity", 0x0040FB26, 7),
    ("src/adapters/dow2/network/online_compatibility_identity.cpp", "online_compat_probe", 0x005779F0, 8),
    ("src/adapters/dow2/ui/controls/native_stub_page_allocator.h", "lobby_ui_mode_site", 0x004798A6, 6),
    ("src/adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.cpp", "preview_hero_twin_linked", 0x004641BC, 5),
    ("src/adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.cpp", "preview_inventory_twin_linked", 0x004A5112, 5),
    ("src/adapters/dow2/ui/loading/loading_companion_progress.cpp", "loading_progress", 0x004A1997, 5),
    ("src/adapters/dow2/ui/loading/loading_companion_rows.cpp", "loading_rows", 0x004A18DB, 5),
    ("src/adapters/dow2/ui/loading/loading_companion_rows.cpp", "loading_host_card", 0x004A06A2, 6),
    ("src/adapters/dow2/ui/loading/loading_companion_rows.cpp", "loading_name", 0x004A080D, 8),
    ("src/adapters/dow2/ui/loading/loading_prompt_acknowledger.cpp", "loading_prompt", 0x004228C2, 6),
    ("src/adapters/dow2/ui/lobby/party/companion_loadout_display.cpp", "companion_loadout", 0x00490091, 5),
    ("src/adapters/dow2/ui/lobby/party/lobby_hero_race_lookup.cpp", "hero_race_lookup", 0x0048F9B0, 5),
    ("src/adapters/dow2/ui/lobby/party/lobby_party_presentation.cpp", "lobby_party_tail", 0x004900DC, 7),
    ("src/variants/lss/lobby/party/native_lobby_loadout.cpp", "lobby_wargear_hover", 0x0049049A, 6),
    ("src/variants/lss/lobby/start/native_lobby_countdown_chat.cpp", "countdown_chat", 0x00475FD4, 5),
    ("src/variants/lss/lobby/start/native_lobby_countdown_chat.cpp", "countdown_skip", 0x004491C9, 7),
    ("src/variants/lss/match/native_game_stop.h", "game_stop_call", 0x00407A5B, 5),
    ("src/variants/lss/match/native_match_hud.cpp", "match_hud_level", 0x00B5D16A, 5),
    ("src/adapters/dow2/runtime/services/hud_scale_guard.cpp", "hud_scale_clamp", 0x00B7C1F0, 2),
)

_COMMENT_RE = re.compile(r"//[^\n]*|/\*[\s\S]*?\*/")
_VA_DECL_RE = re.compile(
    r"\bconst\s+(?:unsigned(?:\s+long)?|uint32_t|uintptr_t)\s+(k[A-Za-z0-9_]+)Va\s*=\s*(0x[0-9A-Fa-f]+)u?l?\s*;"
)
_BYTES_DECL_RE = re.compile(
    r"\bconst\s+(?:unsigned\s+char|uint8_t|BYTE)\s+(k[A-Za-z0-9_]+)Bytes\s*\[\s*\d*\s*\]\s*=\s*\{([^}]+)\}\s*;"
)


@dataclass(frozen=True)
class DecodedInsn:
    address: int
    size: int
    mnemonic: str
    op_str: str
    raw: bytes
    target: int | None


def strip_c_comments(text: str) -> str:
    return _COMMENT_RE.sub("", text)


def parse_pe_sections(data: bytes) -> tuple[int, list[tuple[str, int, int, int, int]]]:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("missing MZ header")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew + 24 > len(data) or data[e_lfanew:e_lfanew + 4] != b"PE\x00\x00":
        raise ValueError("missing PE signature")
    coff = e_lfanew + 4
    _machine, nsec, _ts, _symptr, _nsym, optsize, _char = struct.unpack_from("<HHIIIHH", data, coff)
    opt = coff + 20
    if opt + optsize > len(data) or optsize < 96:
        raise ValueError("truncated optional header")
    magic = struct.unpack_from("<H", data, opt)[0]
    if magic != 0x010B:
        raise ValueError(f"expected PE32 optional magic 0x010B, got 0x{magic:04X}")
    image_base = struct.unpack_from("<I", data, opt + 28)[0]
    secoff = opt + optsize
    if secoff + nsec * 40 > len(data):
        raise ValueError("truncated section table")
    rows: list[tuple[str, int, int, int, int]] = []
    for i in range(nsec):
        off = secoff + i * 40
        name = data[off:off + 8].rstrip(b"\0").decode("latin-1")
        vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, off + 8)
        rows.append((name, vaddr, vsize, rawptr, rawsize))
    return image_base, rows


def va_to_offset(sec_rows: list[tuple[str, int, int, int, int]], image_base: int, va: int, size: int) -> int | None:
    rva = va - image_base
    if rva < 0:
        return None
    for _name, sec_rva, _vsize, raw_off, raw_size in sec_rows:
        if sec_rva <= rva and rva + size <= sec_rva + raw_size:
            return raw_off + (rva - sec_rva)
    return None


def _va_raw_slice(
    data: bytes, sec_rows: list[tuple[str, int, int, int, int]], image_base: int, va: int, max_bytes: int
) -> bytes:
    rva = va - image_base
    if rva < 0:
        raise ValueError(f"VA below ImageBase: 0x{va:08X}")
    for _name, sec_rva, _vsize, raw_off, raw_size in sec_rows:
        if sec_rva <= rva < sec_rva + raw_size:
            delta = rva - sec_rva
            avail = min(max_bytes, raw_size - delta)
            start = raw_off + delta
            return data[start:start + avail]
    raise ValueError(f"unmapped code VA 0x{va:08X}")


def verify_image_header(data: bytes) -> tuple[int, list[tuple[str, int, int, int, int]]]:
    sha = hashlib.sha256(data).hexdigest().upper()
    if sha != EXPECTED_SHA256:
        raise ValueError(f"DOW2.exe SHA-256 mismatch: {sha} != {EXPECTED_SHA256}")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError("missing PE signature")
    machine, _, timedatestamp = struct.unpack_from("<HHI", data, pe_off + 4)
    size_of_image = struct.unpack_from("<I", data, pe_off + 24 + 56)[0]
    if machine != EXPECTED_MACHINE:
        raise ValueError(f"unexpected PE machine 0x{machine:04X}")
    if timedatestamp != EXPECTED_TIMEDATESTAMP:
        raise ValueError(f"unexpected TimeDateStamp 0x{timedatestamp:08X}")
    if size_of_image != EXPECTED_SIZE_OF_IMAGE:
        raise ValueError(f"unexpected SizeOfImage 0x{size_of_image:08X}")
    image_base, sec_rows = parse_pe_sections(data)
    if image_base != IMAGE_BASE:
        raise ValueError(f"unexpected ImageBase 0x{image_base:08X}")
    text_secs = [row for row in sec_rows if row[0] == ".text"]
    if len(text_secs) != 1 or text_secs[0][1] != EXPECTED_TEXT_RVA or text_secs[0][3] != EXPECTED_TEXT_RAW:
        raise ValueError(f"unexpected .text mapping: {text_secs}")
    return image_base, sec_rows


def collect_cpp_byte_pins(src_roots: tuple[Path, ...]) -> list[tuple[str, str, int, bytes]]:
    pins: list[tuple[str, str, int, bytes]] = []
    for root in src_roots:
        for path in sorted(root.rglob("*")):
            if path.suffix not in (".h", ".cpp"):
                continue
            code = strip_c_comments(path.read_text(encoding="utf-8", errors="replace"))
            vas = {m.group(1): int(m.group(2), 16) for m in _VA_DECL_RE.finditer(code)}
            for m in _BYTES_DECL_RE.finditer(code):
                stem = m.group(1)
                if stem not in vas:
                    continue
                raw = bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{1,2})\b", m.group(2)))
                if raw:
                    pins.append((path.relative_to(PUBLIC).as_posix(), stem, vas[stem], raw))
    return pins


def verify_byte_pins(
    data: bytes, image_base: int, sec_rows: list[tuple[str, int, int, int, int]], pins: list[tuple[str, str, int, bytes]]
) -> int:
    if len(pins) < MIN_EXPECTED_BYTE_PINS:
        raise ValueError(f"only {len(pins)} byte pins discovered (< {MIN_EXPECTED_BYTE_PINS})")
    for rel, stem, va, expected in pins:
        off = va_to_offset(sec_rows, image_base, va, len(expected))
        if off is None:
            raise ValueError(f"unmapped byte pin {rel}:{stem} at 0x{va:08X}")
        actual = data[off:off + len(expected)]
        if actual != expected:
            raise ValueError(
                f"byte pin mismatch {rel}:{stem} at 0x{va:08X}: image={actual.hex()} != source={expected.hex()}"
            )
    return len(pins)


def verify_hook_windows_static(
    windows: tuple[tuple[str, str, int, int], ...], check_sources: bool = True, root: Path = PUBLIC
) -> None:
    source_cache: dict[str, str] = {}
    for rel, label, va, steal in windows:
        if steal <= 0:
            raise ValueError(f"non-positive steal length for {label}")
        if check_sources:
            src_path = root / rel
            if not src_path.is_file():
                raise ValueError(f"hook source file missing: {rel}")
            code = source_cache.get(rel)
            if code is None:
                code = strip_c_comments(src_path.read_text(encoding="utf-8", errors="replace"))
                source_cache[rel] = code
            if not re.search(rf"0x0*{va:X}[uUlL]*\b", code, re.IGNORECASE):
                raise ValueError(f"hook VA 0x{va:08X} ({label}) absent from {rel}")

    ordered = sorted(windows, key=lambda item: item[2])
    for i in range(len(ordered) - 1):
        _, l1, va1, s1 = ordered[i]
        _, l2, va2, _s2 = ordered[i + 1]
        if va1 + s1 > va2:
            raise ValueError(f"hook overlap: {l1} [0x{va1:08X}..0x{va1+s1:08X}) overlaps {l2} at 0x{va2:08X}")

    for _rel, label, va, steal in ordered:
        for fs_name, fs_va, margin in FS_PATCH_WINDOWS:
            if not (va + steal + margin <= fs_va or fs_va + margin <= va):
                raise ValueError(f"hook {label} [0x{va:08X}..0x{va+steal:08X}) too close to {fs_name} 0x{fs_va:08X}")


def _load_capstone(capstone_path: Path | None = None):
    candidate = capstone_path
    if candidate is None:
        env_dir = os.environ.get("LSS_CAPSTONE_PATH", "").strip()
        if env_dir:
            candidate = Path(env_dir)
    if candidate is not None:
        resolved = candidate.resolve()
        if not resolved.is_dir():
            raise ValueError(f"Capstone directory does not exist: {resolved}")
        if str(resolved) not in sys.path:
            sys.path.insert(0, str(resolved))
    try:
        import capstone
    except ImportError:
        if candidate is not None:
            raise
        return None
    return capstone


def _decode_x86(
    cs_mod,
    data: bytes,
    va: int,
    *,
    count: int = 0,
    max_bytes: int = 256,
    sec_rows: list[tuple[str, int, int, int, int]] | None = None,
    image_base: int = IMAGE_BASE,
    base: int | None = None,
) -> list[DecodedInsn]:
    if base is not None:
        off = va - base
        if off < 0 or off >= len(data):
            return []
        chunk = data[off:off + max_bytes]
    else:
        assert sec_rows is not None
        chunk = _va_raw_slice(data, sec_rows, image_base, va, max_bytes)
    md = cs_mod.Cs(cs_mod.CS_ARCH_X86, cs_mod.CS_MODE_32)
    md.detail = True
    loop_mnemonics = {"loop", "loope", "loopne", "jecxz", "jrcxz"}
    out: list[DecodedInsn] = []
    for ins in md.disasm(chunk, va, count=count):
        target: int | None = None
        if ins.group(cs_mod.CS_GRP_CALL) or ins.group(cs_mod.CS_GRP_JUMP) or ins.mnemonic in loop_mnemonics:
            ops = ins.operands
            if len(ops) == 1 and ops[0].type == cs_mod.x86.X86_OP_IMM:
                target = int(ops[0].imm)
        out.append(DecodedInsn(int(ins.address), int(ins.size), ins.mnemonic, ins.op_str, bytes(ins.bytes), target))
    return out


def verify_hook_windows_image(
    data: bytes,
    image_base: int,
    sec_rows: list[tuple[str, int, int, int, int]],
    windows: tuple[tuple[str, str, int, int], ...],
    cs_mod=None,
) -> None:
    if cs_mod is None:
        return
    for _rel, label, va, steal in windows:
        insns = _decode_x86(
            cs_mod,
            data,
            va,
            count=16,
            max_bytes=max(32, steal + 16),
            sec_rows=sec_rows,
            image_base=image_base,
        )
        acc = 0
        for ins in insns:
            acc += ins.size
            if acc >= steal:
                break
        if acc != steal:
            raise ValueError(f"hook boundary mismatch for {label} at 0x{va:08X}: decoded {acc} != expected {steal}")
        cont = _decode_x86(
            cs_mod,
            data,
            va + steal,
            count=1,
            max_bytes=16,
            sec_rows=sec_rows,
            image_base=image_base,
        )
        if not cont or cont[0].address != va + steal:
            raise ValueError(f"continuation decode failed at 0x{va + steal:08X} for {label}")


def _parse_gamestop_stub_bytes(root: Path = PUBLIC) -> bytearray:
    game_stop = (root / "src/variants/lss/match/native_game_stop.cpp").read_text(encoding="utf-8")
    stub_blk = game_stop.split("unsigned BuildNativeGameStopStub(", 1)[1].split("static const unsigned char code[", 1)[1]
    stub = bytearray(int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]{2})\b", stub_blk.split("{", 1)[1].split("};", 1)[0]))
    if len(stub) != 116:
        raise ValueError(f"GameStop stub length {len(stub)} != 116")
    return stub


def verify_start_and_lifecycle_static(cs_mod=None, root: Path = PUBLIC) -> int:
    inst_dir = root / "src/variants/lss/runtime/hooks"
    for suffix in (".h", ".cpp"):
        src = (inst_dir / f"native_last_stand_installation{suffix}").read_text(encoding="utf-8")
        if "kStartCallVa" in src or "MuiStartDispatch" in src:
            raise ValueError(f"retired Start detour symbol present in native_last_stand_installation{suffix}")
    pack = (root / "packaging/ui/lobby/lobby_mode_and_start_rules.py").read_text(encoding="utf-8")
    for tok in ("Receive_SetLssStartRouting", "g_lssStartCallbackOwned", "g_lssVanillaStartAllowed", "'OnLssStartLocalMatch'"):
        if tok not in pack:
            raise ValueError(f"AS2 Start routing contract token missing: {tok}")
    callbacks = (root / "src/variants/lss/lobby/controls/lss_lobby_callbacks.cpp").read_text(encoding="utf-8")
    for tok in (
        '"OnLssStartLocalMatch"',
        "&HandleLocalStartClicked",
        "StartDispatch(",
        '"Receive_SetLssStartRouting"',
        "VanillaStartSynchronized(",
    ):
        if tok not in callbacks:
            raise ValueError(f"C++ Start callback contract token missing: {tok}")

    stub = _parse_gamestop_stub_bytes(root)
    if stub[25] != 0xE8 or stub[60] != 0xE8 or stub[90] != 0xE8 or stub[115] != 0xC3:
        raise ValueError("GameStop stub opcode geometry mismatch")
    stub_base = 0x00100000
    stub[26:30] = struct.pack("<i", 0x00110000 - (stub_base + 30))
    stub[61:65] = struct.pack("<i", 0x00407FE1 - (stub_base + 65))
    stub[91:95] = struct.pack("<i", 0x00120000 - (stub_base + 95))
    if cs_mod is not None:
        by_off = {
            ins.address - stub_base: ins
            for ins in _decode_x86(cs_mod, bytes(stub), stub_base, max_bytes=len(stub), base=stub_base)
        }
        if (
            by_off[25].target != 0x00110000
            or by_off[60].target != 0x00407FE1
            or by_off[90].target != 0x00120000
            or by_off[115].raw != b"\xC3"
        ):
            raise ValueError("GameStop stub decoded call/ret geometry mismatch")
    return len(stub)


def verify_start_and_lifecycle_image(
    data: bytes, image_base: int, sec_rows: list[tuple[str, int, int, int, int]], cs_mod=None
) -> None:
    verify_start_and_lifecycle_static(cs_mod=cs_mod)

    checks = (
        ("OnClickStart push ecx", 0x0047928A, b"\x51"),
        ("OnClickStart call", 0x0047929D, b"\xE8\xA8\x00\x00\x00"),
        ("OnClickStart ret 4", 0x004792A2, b"\xC2\x04\x00"),
        ("dispatch [ebp+8]", 0x004794E5, b"\x8B\x75\x08"),
        ("dispatch exit1", 0x004796F6, b"\xC2\x04\x00"),
        ("dispatch exit2", 0x00479706, b"\xC2\x04\x00"),
        ("debrief prologue", 0x00ADA640, b"\x55"),
        ("debrief save ecx", 0x00ADA65B, b"\x51"),
        ("debrief token push", 0x00ADAEA9, b"\x68\xC8\xD4\x10\x01"),
        ("debrief ret", 0x00ADAF18, b"\xC3"),
        ("GameStop dispatch string", 0x0108744C, b"APP -- Game Stop\x00"),
        ("GameStop QuitCommon ret", 0x0040801E, b"\xC3"),
    )
    for label, va, expected in checks:
        off = va_to_offset(sec_rows, image_base, va, len(expected))
        if off is None or data[off:off + len(expected)] != expected:
            raise ValueError(f"ABI byte check failed for {label} at 0x{va:08X}")

    slot_off = va_to_offset(sec_rows, image_base, 0x0110D524 + 0x10, 4)
    if slot_off is None:
        raise ValueError("debrief vtable slot unmapped")
    slot_target = int.from_bytes(data[slot_off:slot_off + 4], "little")
    if slot_target != 0x00ADA640:
        raise ValueError(f"debrief vtable+0x10 target 0x{slot_target:08X} != 0x00ADA640")

    if cs_mod is None:
        return

    cb = _decode_x86(cs_mod, data, 0x00479288, count=7, max_bytes=48, sec_rows=sec_rows, image_base=image_base)
    if len(cb) != 7 or cb[1].address != 0x0047928A or cb[1].raw != b"\x51":
        raise ValueError("OnClickStart does not push ECX at 0x0047928A")
    call = next((i for i in cb if i.address == 0x0047929D), None)
    if call is None or call.target != 0x0047934A:
        raise ValueError("OnClickStart call target 0x0047934A mismatch")

    dispatch = _decode_x86(cs_mod, data, 0x0047934A, count=320, max_bytes=1200, sec_rows=sec_rows, image_base=image_base)
    arg = next((i for i in dispatch if i.address == 0x004794E5), None)
    if arg is None or "[ebp + 8]" not in arg.op_str:
        raise ValueError("dispatch callee [ebp+8] operand mismatch at 0x004794E5")

    debrief_body = [
        ins
        for ins in _decode_x86(cs_mod, data, 0x00ADA640, max_bytes=0x8E0, sec_rows=sec_rows, image_base=image_base)
        if 0x00ADA640 <= ins.address < 0x00ADAF20
    ]
    rets = [ins for ins in debrief_body if ins.mnemonic.startswith("ret")]
    if len(rets) != 1 or rets[0].address != 0x00ADAF18 or rets[0].raw != b"\xC3":
        raise ValueError("debrief OnActivate single plain ret at 0x00ADAF18 mismatch")

    gdispatch = _decode_x86(cs_mod, data, 0x0040E182, count=5, max_bytes=32, sec_rows=sec_rows, image_base=image_base)
    if len(gdispatch) != 5 or gdispatch[0].op_str != "0x108744c" or gdispatch[4].target != 0x00407A2A:
        raise ValueError("APP -- Game Stop dispatch contract mismatch")
    stop_ctx = _decode_x86(cs_mod, data, 0x00407A4A, count=6, max_bytes=48, sec_rows=sec_rows, image_base=image_base)
    if (
        len(stop_ctx) != 6
        or stop_ctx[0].op_str != "eax, dword ptr [esi + 4]"
        or stop_ctx[1].op_str != "dword ptr [eax + 0x114], 1"
        or stop_ctx[4].target != 0x00407FE1
    ):
        raise ValueError("GameStop QuitCommon call contract mismatch")


def _synthetic_pe32(sample_va: int, sample_bytes: bytes) -> bytes:
    lfanew = 0x40
    rva = sample_va - IMAGE_BASE
    raw_off = 0x400
    dos = bytearray(lfanew)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, lfanew)
    nt = b"PE\x00\x00" + struct.pack("<HHIIIHH", EXPECTED_MACHINE, 1, 0, 0, 0, 0xE0, 0x0102)
    opt = bytearray(0xE0)
    struct.pack_into("<H", opt, 0, 0x010B)
    struct.pack_into("<I", opt, 28, IMAGE_BASE)
    struct.pack_into("<I", opt, 56, 0x2000)
    sec = b".text\x00\x00\x00" + struct.pack("<IIIIIIHHI", 0x100, rva, 0x100, raw_off, 0, 0, 0, 0, 0x60000020)
    header = (bytes(dos) + nt + bytes(opt) + sec).ljust(raw_off, b"\x00")
    body = sample_bytes.ljust(0x100, b"\x90")
    return header + body


def run_image_selftest(data: bytes, image_base: int, sec_rows: list[tuple[str, int, int, int, int]], cs_mod=None) -> None:
    def must_fail(label: str, fn) -> None:
        try:
            fn()
        except ValueError:
            print(f"SELFTEST_REFUSED {label}")
            return
        raise AssertionError(f"selftest mutant NOT caught: {label}")

    sample = ("src/adapters/dow2/ui/loading/loading_companion_rows.cpp", "kSite", 0x004A18DB, b"\x8B\x06\x83\xF8\x07")
    bad_image = bytearray(data)
    off = va_to_offset(sec_rows, image_base, 0x004A18DB, 5)
    assert off is not None
    bad_image[off] ^= 0xFF
    must_fail("mutated_byte_pin", lambda: verify_byte_pins(bytes(bad_image), image_base, sec_rows, [sample] * MIN_EXPECTED_BYTE_PINS))
    must_fail(
        "overlapping_hooks",
        lambda: verify_hook_windows_static((("", "w1", 0x004486EE, 5), ("", "w2", 0x004486F0, 5)), check_sources=False),
    )
    must_fail("fs_patch_proximity", lambda: verify_hook_windows_static((("", "fs_near", 0x0044616F, 4),), check_sources=False))
    if cs_mod is not None:
        must_fail(
            "mid_instruction_steal",
            lambda: verify_hook_windows_image(data, image_base, sec_rows, (("", "bad_steal", 0x004A18DB, 4),), cs_mod),
        )
    print("NATIVE_HOOKS_SELFTEST OK: image negative controls refused")


def _read_supported_sha256(macro_name: str, root: Path = PUBLIC) -> str:
    supported_header = (root / "src/bootstrap/verification/supported_game.h").read_text(encoding="utf-8")
    sha_match = re.search(
        rf'#define\s+{re.escape(macro_name)}\s+(?:\\\s*)?"([0-9A-Fa-f]{{64}})"',
        supported_header,
    )
    if sha_match is None:
        raise ValueError(f"missing {macro_name} in supported_game.h")
    return sha_match.group(1).upper()


def _extract_guard_constants(
    guard_src: str,
    *,
    rva_pattern: str,
    array_pattern: str,
    required_rvas: tuple[str, ...],
    required_arrays: tuple[str, ...],
    source_name: str,
) -> tuple[dict[str, int], dict[str, bytes]]:
    rvas = {m.group(1): int(m.group(2), 16) for m in re.finditer(rva_pattern, guard_src)}
    arrays = {
        m.group(1): bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{1,2})u?\b", m.group(2)))
        for m in re.finditer(array_pattern, guard_src)
    }
    for key in required_rvas:
        if key not in rvas:
            raise ValueError(f"missing {key} in {source_name}")
    for key in required_arrays:
        if key not in arrays:
            raise ValueError(f"missing {key} in {source_name}")
    return rvas, arrays


def _parse_aligned_patch_slots(
    guard_src: str, table_name: str, expected_count: int, label: str
) -> list[tuple[int, bytes, bytes]]:
    slots_match = re.search(rf"AlignedPatchSlot\s+{re.escape(table_name)}\[\]\s*=\s*\{{([\s\S]*?)\}};", guard_src)
    if slots_match is None:
        raise ValueError(f"missing {table_name}[] in background_focus_guard.cpp")
    slot_re = re.compile(r"\{\s*(0x[0-9A-Fa-f]+)u?\s*,\s*\{([^}]+)\}\s*,\s*\{([^}]+)\}\s*\}")
    parsed = [
        (
            int(m.group(1), 16),
            bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{1,2})u?\b", m.group(2))),
            bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{1,2})u?\b", m.group(3))),
        )
        for m in slot_re.finditer(slots_match.group(1))
    ]
    if len(parsed) != expected_count:
        raise ValueError(f"expected {expected_count} {label} static patch slots, found {len(parsed)}")
    return parsed


def _parse_spooge_guard_constants(root: Path = PUBLIC) -> tuple[str, dict[str, int], dict[str, bytes]]:
    expected_sha256 = _read_supported_sha256("LSS_SUPPORTED_SPOOGE_SHA256", root)
    guard_src = strip_c_comments(
        (root / "src/variants/lssfs/runtime/final_stand_texture_mip_guard.cpp").read_text(encoding="utf-8")
    )
    rvas, arrays = _extract_guard_constants(
        guard_src,
        rva_pattern=r"\bconstexpr\s+unsigned\s+(kSpooge\w+Rva)\s*=\s*(0x[0-9A-Fa-f]+)u?\s*;",
        array_pattern=r"\bconstexpr\s+unsigned\s+char\s+(k(?:Spooge\w+|MipClampStub))\s*\[\s*\d*\s*\]\s*=\s*\{([^}]+)\}\s*;",
        required_rvas=("kSpoogeCallBeforeRva", "kSpoogePatchRva", "kSpoogeResumeRva"),
        required_arrays=("kSpoogeCallBefore", "kSpoogePatchBytes", "kSpoogeResumeBytes", "kMipClampStub"),
        source_name="final_stand_texture_mip_guard.cpp",
    )
    return expected_sha256, rvas, arrays


_PLATFORM_REQUIRED_RVAS = (
    "kPlatformIsActiveRva",
    "kPlatformActivateAppRva",
    "kPlatformFocusBranchRva",
    "kPlatformShowCmdRva",
    "kPlatformShowActivateRva",
    "kPlatformSetCursorPosRva",
    "kPlatformSetCursorPos1Rva",
    "kPlatformClipCursor1Rva",
    "kPlatformClipCursor3Rva",
    "kPlatformClipCursor4Rva",
    "kPlatformHwndGlobalRva",
    "kPlatformCursorFrozenGlobalRva",
    "kPlatformCursorPos2GlobalRva",
    "kPlatformSetCursorPosIatRva",
    "kPlatformUnClipGlobalRva",
    "kPlatformSetWindowedFocusRva",
    "kPlatformTakeWindowFocusRva",
    "kPlatformRestoreRva",
    "kPlatformSetCursorPos1CheckRva",
    "kPlatformSetCursorPos2Rva",
    "kPlatformSetCursorPos3Rva",
    "kPlatformUnClipRva",
    "kSpoogeSwp1Rva",
    "kSpoogeSwp2Rva",
    "kSpoogeSizeGuardRva",
)

_PLATFORM_REQUIRED_ARRAYS = (
    "kPlatformIsActiveBytes",
    "kPlatformActivateAppBytes",
    "kPlatformFocusBranchBytes",
    "kPlatformShowCmdBytes",
    "kPlatformShowActivateBytes",
    "kPlatformSetCursorPosBytes",
    "kPlatformSetCursorPos1Bytes",
    "kPlatformClipCursor1Bytes",
    "kPlatformClipCursor3Bytes",
    "kPlatformClipCursor4Bytes",
    "kSpoogeSwp1Bytes",
    "kSpoogeSwp2Bytes",
    "kSpoogeSizeGuardBytes",
)


def _parse_focus_guard_constants(
    target: str, root: Path = PUBLIC
) -> tuple[str, dict[str, int], dict[str, bytes], list[tuple[int, bytes, bytes]]]:
    macro_name = "LSS_SUPPORTED_PLATFORM_SHA256" if target == "platform" else "LSS_SUPPORTED_SPOOGE_SHA256"
    expected_sha256 = _read_supported_sha256(macro_name, root)
    guard_src = strip_c_comments(
        (root / "src/adapters/dow2/runtime/services/background_focus_guard.cpp").read_text(encoding="utf-8")
    )
    rvas, arrays = _extract_guard_constants(
        guard_src,
        rva_pattern=r"\bconstexpr\s+unsigned\s+(k(?:Platform|Spooge)\w+Rva)\s*=\s*(0x[0-9A-Fa-f]+)u?\s*;",
        array_pattern=r"\bconstexpr\s+unsigned\s+char\s+(k(?:Platform|Spooge)\w+Bytes)\s*\[\s*\d*\s*\]\s*=\s*\{([^}]+)\}\s*;",
        required_rvas=_PLATFORM_REQUIRED_RVAS,
        required_arrays=_PLATFORM_REQUIRED_ARRAYS,
        source_name="background_focus_guard.cpp",
    )
    if target == "platform":
        slots = _parse_aligned_patch_slots(guard_src, "kPatchSlots", 12, "Platform.dll")
    else:
        slots = _parse_aligned_patch_slots(guard_src, "kSpoogePatchSlots", 8, "Spooge.dll")
    return expected_sha256, rvas, arrays, slots


def _parse_platform_focus_guard_constants(
    root: Path = PUBLIC,
) -> tuple[str, dict[str, int], dict[str, bytes], list[tuple[int, bytes, bytes]]]:
    return _parse_focus_guard_constants("platform", root)


def _parse_spooge_focus_guard_constants(
    root: Path = PUBLIC,
) -> tuple[str, dict[str, int], dict[str, bytes], list[tuple[int, bytes, bytes]]]:
    return _parse_focus_guard_constants("spooge", root)


def verify_spooge_static(cs_mod=None, root: Path = PUBLIC) -> tuple[str, dict[str, int], dict[str, bytes]]:
    expected_sha256, rvas, arrays = _parse_spooge_guard_constants(root)
    call_before_rva = rvas["kSpoogeCallBeforeRva"]
    patch_rva = rvas["kSpoogePatchRva"]
    resume_rva = rvas["kSpoogeResumeRva"]
    call_before = arrays["kSpoogeCallBefore"]
    patch_bytes = arrays["kSpoogePatchBytes"]
    resume_bytes = arrays["kSpoogeResumeBytes"]
    stub = arrays["kMipClampStub"]

    if call_before_rva + len(call_before) != patch_rva:
        raise ValueError(f"Spooge CallBefore+len != PatchRva: 0x{call_before_rva:X}+{len(call_before)} != 0x{patch_rva:X}")
    if patch_rva + 6 != resume_rva:
        raise ValueError(f"Spooge PatchRva+6 != ResumeRva: 0x{patch_rva:X}+6 != 0x{resume_rva:X}")
    if patch_bytes[6:8] != resume_bytes[0:2]:
        raise ValueError(f"Spooge patch tail mismatch: {patch_bytes[6:8].hex()} != {resume_bytes[0:2].hex()}")
    if len(stub) != 34:
        raise ValueError(f"Spooge kMipClampStub length {len(stub)} != 34")
    if stub[23:29] != patch_bytes[:6]:
        raise ValueError(f"Spooge stub stolen bytes mismatch: {stub[23:29].hex()} != {patch_bytes[:6].hex()}")
    if stub[29:] != b"\xE9\x00\x00\x00\x00":
        raise ValueError(f"Spooge stub jump placeholder mismatch: {stub[29:].hex()}")

    branch_checks = (
        ("jz skip-clamp", 2, 0x74, 23),
        ("jz zero-mips", 11, 0x74, 14),
        ("jbe in-range", 17, 0x76, 22),
    )
    for label, off, opcode, expected_target in branch_checks:
        if stub[off] != opcode:
            raise ValueError(f"Spooge stub {label} opcode at +{off}: 0x{stub[off]:02X} != 0x{opcode:02X}")
        target = off + 2 + struct.unpack_from("<b", stub, off + 1)[0]
        if target != expected_target:
            raise ValueError(f"Spooge stub {label} target {target} != {expected_target}")

    if cs_mod is not None:
        stub_base = 0x00100000
        insns = _decode_x86(cs_mod, stub[:29], stub_base, max_bytes=29, base=stub_base)
        total = sum(ins.size for ins in insns)
        if total != 29:
            raise ValueError(f"Spooge stub prefix decoded {total} bytes != 29")

    return expected_sha256, rvas, arrays


def _parse_base_relocations(
    data: bytes, image_base: int, sec_rows: list[tuple[str, int, int, int, int]]
) -> list[tuple[int, int]]:
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    opt = e_lfanew + 24
    optsize = struct.unpack_from("<H", data, e_lfanew + 20)[0]
    num_dirs = struct.unpack_from("<I", data, opt + 92)[0]
    if num_dirs <= 5 or optsize < 96 + 6 * 8:
        return []
    reloc_rva, reloc_size = struct.unpack_from("<II", data, opt + 136)
    if reloc_rva == 0 or reloc_size == 0:
        return []
    reloc_off = va_to_offset(sec_rows, image_base, image_base + reloc_rva, reloc_size)
    if reloc_off is None:
        raise ValueError(f"unmapped .reloc directory RVA 0x{reloc_rva:08X} size 0x{reloc_size:X}")
    reloc_blob = data[reloc_off:reloc_off + reloc_size]
    ranges: list[tuple[int, int]] = []
    pos = 0
    while pos + 8 <= len(reloc_blob):
        page_rva, block_size = struct.unpack_from("<II", reloc_blob, pos)
        if page_rva == 0 and block_size == 0:
            break
        if block_size < 8 or pos + block_size > len(reloc_blob):
            raise ValueError(f"malformed .reloc block at +0x{pos:X}: size={block_size}")
        for entry_off in range(pos + 8, pos + block_size, 2):
            entry = struct.unpack_from("<H", reloc_blob, entry_off)[0]
            rtype = entry >> 12
            rva = page_rva + (entry & 0x0FFF)
            if rtype == 0:
                continue
            if rtype == 3:
                ranges.append((rva, rva + 4))
            elif rtype == 10:
                ranges.append((rva, rva + 8))
            elif rtype in (1, 2):
                ranges.append((rva, rva + 2))
            else:
                raise ValueError(f"unsupported PE relocation type {rtype} at RVA 0x{rva:08X}")
        pos += block_size
    return ranges


def verify_spooge_image(spooge_path: Path, cs_mod=None, root: Path = PUBLIC) -> None:
    if not spooge_path.is_file():
        raise ValueError(f"missing Spooge.dll: {spooge_path}")
    expected_sha256, rvas, arrays = verify_spooge_static(cs_mod=cs_mod, root=root)
    data = spooge_path.read_bytes()
    sha = hashlib.sha256(data).hexdigest().upper()
    if sha != expected_sha256:
        raise ValueError(f"Spooge.dll SHA-256 mismatch: {sha} != {expected_sha256}")

    image_base, sec_rows = parse_pe_sections(data)
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    machine = struct.unpack_from("<H", data, pe_off + 4)[0]
    if machine != EXPECTED_MACHINE:
        raise ValueError(f"unexpected Spooge.dll PE machine 0x{machine:04X}")

    text_secs = [row for row in sec_rows if row[0] == ".text"]
    if len(text_secs) != 1:
        raise ValueError(f"unexpected Spooge.dll .text sections: {text_secs}")
    _, text_rva, text_vsize, _raw_off, text_raw_size = text_secs[0]
    if not (text_rva <= 0x15E87 and 0x15E98 <= text_rva + min(text_vsize, text_raw_size)):
        raise ValueError(f"Spooge.dll hook range 0x15E87..0x15E97 outside .text [0x{text_rva:X}..0x{text_rva + text_raw_size:X})")

    for rel_start, rel_end in _parse_base_relocations(data, image_base, sec_rows):
        if rel_start < 0x15E98 and 0x15E87 < rel_end:
            raise ValueError(f"Spooge.dll .reloc entry [0x{rel_start:X}..0x{rel_end:X}) overlaps [0x15E87..0x15E98)")

    for rva_key, bytes_key in (
        ("kSpoogeCallBeforeRva", "kSpoogeCallBefore"),
        ("kSpoogePatchRva", "kSpoogePatchBytes"),
        ("kSpoogeResumeRva", "kSpoogeResumeBytes"),
    ):
        rva = rvas[rva_key]
        expected = arrays[bytes_key]
        off = va_to_offset(sec_rows, image_base, image_base + rva, len(expected))
        if off is None:
            raise ValueError(f"unmapped Spooge.dll pin {bytes_key} at RVA 0x{rva:08X}")
        actual = data[off:off + len(expected)]
        if actual != expected:
            raise ValueError(f"Spooge.dll byte pin mismatch {bytes_key} at RVA 0x{rva:08X}: {actual.hex()} != {expected.hex()}")

    if cs_mod is not None:
        insns = _decode_x86(cs_mod, data, image_base + 0x15E87, max_bytes=17, sec_rows=sec_rows, image_base=image_base)
        sizes = [ins.size for ins in insns]
        if sizes != [5, 3, 3, 4, 2]:
            raise ValueError(f"Spooge.dll instruction boundaries at RVA 0x15E87 mismatch: {sizes} != [5, 3, 3, 4, 2]")


def _apply_aligned_slots(rva: int, expected: bytes, slots: list[tuple[int, bytes, bytes]], label: str) -> bytearray:
    buf = bytearray(expected)
    covered = 0
    for slot_rva, slot_orig, slot_new in slots:
        if len(slot_orig) != 4 or len(slot_new) != 4:
            raise ValueError(f"{label} patch slot 0x{slot_rva:X} must be 4 bytes")
        if slot_rva % 4 != 0:
            raise ValueError(f"{label} patch slot 0x{slot_rva:X} is not 4-byte aligned")
        if rva <= slot_rva and slot_rva + 4 <= rva + len(expected):
            off = slot_rva - rva
            if expected[off:off + 4] != slot_orig:
                raise ValueError(f"{label} slot 0x{slot_rva:X} orig mismatch")
            buf[off:off + 4] = slot_new
            covered += 1
    if covered == 0:
        raise ValueError(f"{label} has no aligned patch slots")
    return buf


def verify_platform_focus_guard_static(
    cs_mod=None, root: Path = PUBLIC
) -> tuple[str, dict[str, int], dict[str, bytes], list[tuple[int, bytes, bytes]]]:
    expected_sha256, rvas, arrays, slots = _parse_platform_focus_guard_constants(root)
    reloc_checks = {
        "kPlatformHwndGlobalRva": 0x015810,
        "kPlatformCursorFrozenGlobalRva": 0x0154F4,
        "kPlatformCursorPos2GlobalRva": 0x0145E8,
        "kPlatformSetCursorPosIatRva": 0x00E328,
        "kPlatformUnClipGlobalRva": 0x0155FC,
    }
    for key, expected_val in reloc_checks.items():
        if rvas[key] != expected_val:
            raise ValueError(f"Platform.dll {key} mismatch: 0x{rvas[key]:X}")
    for key, expected_val in (
        ("kPlatformSetWindowedFocusRva", 0x00B9A4),
        ("kPlatformTakeWindowFocusRva", 0x00BC00),
        ("kPlatformRestoreRva", 0x00BD50),
        ("kPlatformSetCursorPos3Rva", 0x003F94),
        ("kPlatformUnClipRva", 0x0040F0),
    ):
        if rvas[key] != expected_val or rvas[key] % 4 != 0:
            raise ValueError(f"Platform.dll {key} invalid: 0x{rvas[key]:X}")
    if rvas["kPlatformSetCursorPos1CheckRva"] != 0x003D36 or rvas["kPlatformSetCursorPos2Rva"] != 0x003F5F:
        raise ValueError("Platform.dll SetCursorPos relocated RVA mismatch")

    windows = (
        ("kPlatformIsActiveBytes", rvas["kPlatformIsActiveRva"], arrays["kPlatformIsActiveBytes"], 0x0BBBA, 16),
        ("kPlatformActivateAppBytes", rvas["kPlatformActivateAppRva"], arrays["kPlatformActivateAppBytes"], 0x0B330, 12),
        ("kPlatformFocusBranchBytes", rvas["kPlatformFocusBranchRva"], arrays["kPlatformFocusBranchBytes"], 0x0B2FC, 10),
        ("kPlatformShowCmdBytes", rvas["kPlatformShowCmdRva"], arrays["kPlatformShowCmdBytes"], 0x0BA86, 16),
        ("kPlatformShowActivateBytes", rvas["kPlatformShowActivateRva"], arrays["kPlatformShowActivateBytes"], 0x0BA9C, 4),
        ("kPlatformSetCursorPosBytes", rvas["kPlatformSetCursorPosRva"], arrays["kPlatformSetCursorPosBytes"], 0x0451A, 10),
        ("kPlatformSetCursorPos1Bytes", rvas["kPlatformSetCursorPos1Rva"], arrays["kPlatformSetCursorPos1Bytes"], 0x03D3C, 4),
        ("kPlatformClipCursor1Bytes", rvas["kPlatformClipCursor1Rva"], arrays["kPlatformClipCursor1Bytes"], 0x03FF5, 9),
        ("kPlatformClipCursor3Bytes", rvas["kPlatformClipCursor3Rva"], arrays["kPlatformClipCursor3Bytes"], 0x04110, 13),
        ("kPlatformClipCursor4Bytes", rvas["kPlatformClipCursor4Rva"], arrays["kPlatformClipCursor4Bytes"], 0x041B0, 8),
    )
    patched: dict[str, bytearray] = {}
    for label, rva, expected, pin_rva, pin_len in windows:
        if rva != pin_rva or len(expected) != pin_len:
            raise ValueError(f"Platform.dll {label} pin mismatch: (0x{rva:X}, {len(expected)})")
        patched[label] = _apply_aligned_slots(rva, expected, slots, f"Platform.dll {label}")

    if patched["kPlatformIsActiveBytes"] != b"\x84\xC0\x75\x15" + b"\x90" * 8 + b"\x84\xDB\x75\x09":
        raise ValueError("Platform.dll patched IsActive bytes mismatch")
    app_buf = bytes(patched["kPlatformActivateAppBytes"])
    if app_buf[5] != 0xEB or 0x0B335 + 2 + struct.unpack_from("<b", app_buf, 6)[0] != 0x0B375:
        raise ValueError("Platform.dll patched WM_ACTIVATEAPP jump target != 0xB375")
    focus_buf = bytes(patched["kPlatformFocusBranchBytes"])
    if focus_buf[:3] != b"\xEB\x1F\x90" or 0x0B2FC + 2 + struct.unpack_from("<b", focus_buf, 1)[0] != 0x0B31D:
        raise ValueError("Platform.dll patched focus jump target != 0xB31D")
    show_cmd_buf = bytes(patched["kPlatformShowCmdBytes"])
    if show_cmd_buf[11:14] != b"\x83\xE0\x04":
        raise ValueError("Platform.dll patched ShowWindow cmd != SW_SHOWNOACTIVATE (4)")
    show_act_buf = bytes(patched["kPlatformShowActivateBytes"])
    if show_act_buf[2] != 0xEB or 0x0BA9E + 2 + struct.unpack_from("<b", show_act_buf, 3)[0] != 0x0BB06:
        raise ValueError("Platform.dll patched ShowActivate jump target != 0xBB06")
    cursor_buf = bytes(patched["kPlatformSetCursorPosBytes"])
    if cursor_buf[7:9] != b"\xEB\x06" or 0x04521 + 2 + struct.unpack_from("<b", cursor_buf, 8)[0] != 0x04529:
        raise ValueError("Platform.dll patched SetCursorPos jump target != 0x4529")
    sc1_buf = bytes(patched["kPlatformSetCursorPos1Bytes"])
    if sc1_buf[1] != 0xEB or 0x03D3D + 2 + struct.unpack_from("<b", sc1_buf, 2)[0] != 0x03D52:
        raise ValueError("Platform.dll patched SetCursorPos1 jump target != 0x3D52")
    if bytes(patched["kPlatformClipCursor1Bytes"])[3:6] != b"\xC2\x10\x00":
        raise ValueError("Platform.dll patched ClipCursor1 != ret 0x10")
    if bytes(patched["kPlatformClipCursor3Bytes"])[:3] != b"\xC3\x90\x90":
        raise ValueError("Platform.dll patched ClipCursor3 != ret")
    cc4_buf = bytes(patched["kPlatformClipCursor4Bytes"])
    if cc4_buf[4] != 0xEB or 0x041B4 + 2 + struct.unpack_from("<b", cc4_buf, 5)[0] != 0x041BE:
        raise ValueError("Platform.dll patched ClipCursor4 jump target != 0x41BE")

    if cs_mod is not None:
        base = 0x10000000
        start_offsets = {"kPlatformSetCursorPos1Bytes": 1}
        orig_limits = {"kPlatformSetCursorPosBytes": 9, "kPlatformSetCursorPos1Bytes": 2}
        pat_limits = {
            "kPlatformFocusBranchBytes": 3,
            "kPlatformSetCursorPosBytes": 9,
            "kPlatformSetCursorPos1Bytes": 2,
            "kPlatformClipCursor1Bytes": 6,
            "kPlatformClipCursor3Bytes": 3,
        }
        for label, rva, orig, _pin_rva, pin_len in windows:
            off = start_offsets.get(label, 0)
            orig_max = orig_limits.get(label, pin_len - off)
            orig_insns = _decode_x86(
                cs_mod, orig[off:off + orig_max], base + rva + off, max_bytes=orig_max, base=base + rva + off
            )
            if sum(ins.size for ins in orig_insns) != orig_max:
                raise ValueError(f"Platform.dll {label} original instruction decode length != {orig_max}")
            pat = bytes(patched[label])
            pat_max = pat_limits.get(label, pin_len - off)
            pat_insns = _decode_x86(
                cs_mod, pat[off:off + pat_max], base + rva + off, max_bytes=pat_max, base=base + rva + off
            )
            if sum(ins.size for ins in pat_insns) != pat_max:
                raise ValueError(f"Platform.dll {label} patched instruction decode length != {pat_max}")

    return expected_sha256, rvas, arrays, slots


def verify_spooge_focus_guard_static(
    cs_mod=None, root: Path = PUBLIC
) -> tuple[str, dict[str, int], dict[str, bytes], list[tuple[int, bytes, bytes]]]:
    expected_sha256, rvas, arrays, slots = _parse_spooge_focus_guard_constants(root)
    windows = (
        ("kSpoogeSwp1Bytes", rvas["kSpoogeSwp1Rva"], arrays["kSpoogeSwp1Bytes"], 0x1B87D, 20),
        ("kSpoogeSwp2Bytes", rvas["kSpoogeSwp2Rva"], arrays["kSpoogeSwp2Bytes"], 0x1BA6A, 17),
        ("kSpoogeSizeGuardBytes", rvas["kSpoogeSizeGuardRva"], arrays["kSpoogeSizeGuardBytes"], 0x1B9CC, 20),
    )
    patched: dict[str, bytearray] = {}
    for label, rva, expected, pin_rva, pin_len in windows:
        if rva != pin_rva or len(expected) != pin_len:
            raise ValueError(f"Spooge.dll {label} pin mismatch: (0x{rva:X}, {len(expected)})")
        patched[label] = _apply_aligned_slots(rva, expected, slots, f"Spooge.dll {label}")

    swp1_pat = bytes(patched["kSpoogeSwp1Bytes"])
    if swp1_pat[8:13] != b"\xB8\x16\x00\x00\x00" or swp1_pat[15:20] != b"\xB8\x16\x00\x00\x00":
        raise ValueError("Spooge.dll patched SWP1 uFlags != 0x16")
    swp2_pat = bytes(patched["kSpoogeSwp2Bytes"])
    if swp2_pat[6:8] != b"\x6A\x16":
        raise ValueError("Spooge.dll patched SWP2 uFlags != 0x16")
    sg_pat = bytes(patched["kSpoogeSizeGuardBytes"])
    if sg_pat != bytes.fromhex("837E4000740783BE301C0000000F84B800000090"):
        raise ValueError("Spooge.dll patched SizeGuard bytes mismatch")
    if 0x1B9D9 + 6 + struct.unpack_from("<i", sg_pat, 15)[0] != 0x1BA97:
        raise ValueError("Spooge.dll patched SizeGuard jump target != 0x1BA97")

    if cs_mod is not None:
        base = 0x10000000
        for label, rva, orig, _pin_rva, pin_len in windows:
            orig_insns = _decode_x86(cs_mod, orig, base + rva, max_bytes=pin_len, base=base + rva)
            if sum(ins.size for ins in orig_insns) != pin_len:
                raise ValueError(f"Spooge.dll {label} original instruction decode length != {pin_len}")
            pat = bytes(patched[label])
            pat_insns = _decode_x86(cs_mod, pat, base + rva, max_bytes=pin_len, base=base + rva)
            if sum(ins.size for ins in pat_insns) != pin_len:
                raise ValueError(f"Spooge.dll {label} patched instruction decode length != {pin_len}")

    return expected_sha256, rvas, arrays, slots


def verify_spooge_focus_guard_image(spooge_path: Path, cs_mod=None, root: Path = PUBLIC) -> None:
    if not spooge_path.is_file():
        raise ValueError(f"missing Spooge.dll: {spooge_path}")
    expected_sha256, rvas, arrays, _slots = verify_spooge_focus_guard_static(cs_mod=cs_mod, root=root)
    data = spooge_path.read_bytes()
    sha = hashlib.sha256(data).hexdigest().upper()
    if sha != expected_sha256:
        raise ValueError(f"Spooge.dll SHA-256 mismatch: {sha} != {expected_sha256}")

    image_base, sec_rows = parse_pe_sections(data)
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    machine = struct.unpack_from("<H", data, pe_off + 4)[0]
    if machine != EXPECTED_MACHINE:
        raise ValueError(f"unexpected Spooge.dll PE machine 0x{machine:04X}")

    text_secs = [row for row in sec_rows if row[0] == ".text"]
    if len(text_secs) != 1:
        raise ValueError(f"unexpected Spooge.dll .text sections: {text_secs}")
    _, text_rva, text_vsize, _raw_off, text_raw_size = text_secs[0]
    text_end = text_rva + min(text_vsize, text_raw_size)

    relocs = _parse_base_relocations(data, image_base, sec_rows)
    for rva_key, bytes_key in (
        ("kSpoogeSwp1Rva", "kSpoogeSwp1Bytes"),
        ("kSpoogeSwp2Rva", "kSpoogeSwp2Bytes"),
        ("kSpoogeSizeGuardRva", "kSpoogeSizeGuardBytes"),
    ):
        rva = rvas[rva_key]
        expected = arrays[bytes_key]
        if not (text_rva <= rva and rva + len(expected) <= text_end):
            raise ValueError(f"Spooge.dll {bytes_key} outside .text [0x{text_rva:X}..0x{text_end:X})")
        for rel_start, rel_end in relocs:
            if rel_start < rva + len(expected) and rva < rel_end:
                raise ValueError(f"Spooge.dll .reloc entry [0x{rel_start:X}..0x{rel_end:X}) overlaps {bytes_key}")
        off = va_to_offset(sec_rows, image_base, image_base + rva, len(expected))
        if off is None:
            raise ValueError(f"unmapped Spooge.dll pin {bytes_key} at RVA 0x{rva:08X}")
        actual = data[off:off + len(expected)]
        if actual != expected:
            raise ValueError(f"Spooge.dll byte pin mismatch {bytes_key} at RVA 0x{rva:08X}: {actual.hex()} != {expected.hex()}")


def verify_platform_focus_guard_image(platform_path: Path, cs_mod=None, root: Path = PUBLIC) -> None:
    if not platform_path.is_file():
        raise ValueError(f"missing Platform.dll: {platform_path}")
    expected_sha256, rvas, arrays, _slots = verify_platform_focus_guard_static(cs_mod=cs_mod, root=root)
    data = platform_path.read_bytes()
    sha = hashlib.sha256(data).hexdigest().upper()
    if sha != expected_sha256:
        raise ValueError(f"Platform.dll SHA-256 mismatch: {sha} != {expected_sha256}")

    image_base, sec_rows = parse_pe_sections(data)
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    machine = struct.unpack_from("<H", data, pe_off + 4)[0]
    if machine != EXPECTED_MACHINE:
        raise ValueError(f"unexpected Platform.dll PE machine 0x{machine:04X}")

    text_secs = [row for row in sec_rows if row[0] == ".text"]
    if len(text_secs) != 1:
        raise ValueError(f"unexpected Platform.dll .text sections: {text_secs}")
    _, text_rva, text_vsize, _raw_off, text_raw_size = text_secs[0]
    text_end = text_rva + min(text_vsize, text_raw_size)

    relocs = _parse_base_relocations(data, image_base, sec_rows)
    for rva_key, bytes_key in (
        ("kPlatformIsActiveRva", "kPlatformIsActiveBytes"),
        ("kPlatformActivateAppRva", "kPlatformActivateAppBytes"),
        ("kPlatformFocusBranchRva", "kPlatformFocusBranchBytes"),
        ("kPlatformShowCmdRva", "kPlatformShowCmdBytes"),
        ("kPlatformShowActivateRva", "kPlatformShowActivateBytes"),
        ("kPlatformSetCursorPosRva", "kPlatformSetCursorPosBytes"),
        ("kPlatformSetCursorPos1Rva", "kPlatformSetCursorPos1Bytes"),
        ("kPlatformClipCursor1Rva", "kPlatformClipCursor1Bytes"),
        ("kPlatformClipCursor3Rva", "kPlatformClipCursor3Bytes"),
        ("kPlatformClipCursor4Rva", "kPlatformClipCursor4Bytes"),
    ):
        rva = rvas[rva_key]
        expected = arrays[bytes_key]
        if not (text_rva <= rva and rva + len(expected) <= text_end):
            raise ValueError(f"Platform.dll {bytes_key} outside .text [0x{text_rva:X}..0x{text_end:X})")
        for rel_start, rel_end in relocs:
            if rel_start < rva + len(expected) and rva < rel_end:
                raise ValueError(f"Platform.dll .reloc entry [0x{rel_start:X}..0x{rel_end:X}) overlaps {bytes_key}")
        off = va_to_offset(sec_rows, image_base, image_base + rva, len(expected))
        if off is None:
            raise ValueError(f"unmapped Platform.dll pin {bytes_key} at RVA 0x{rva:08X}")
        actual = data[off:off + len(expected)]
        if actual != expected:
            raise ValueError(f"Platform.dll byte pin mismatch {bytes_key} at RVA 0x{rva:08X}: {actual.hex()} != {expected.hex()}")

    hwnd_va = struct.pack("<I", image_base + rvas["kPlatformHwndGlobalRva"])
    frozen_va = struct.pack("<I", image_base + rvas["kPlatformCursorFrozenGlobalRva"])
    pos2_va = struct.pack("<I", image_base + rvas["kPlatformCursorPos2GlobalRva"])
    iat_va = struct.pack("<I", image_base + rvas["kPlatformSetCursorPosIatRva"])
    unclip_va = struct.pack("<I", image_base + rvas["kPlatformUnClipGlobalRva"])

    reloc_expectations = (
        ("kPlatformSetWindowedFocusRva", 1, b"\xA1" + hwnd_va + b"\x50\xFF\x15", 0x26, b"\xC7\x05"),
        ("kPlatformTakeWindowFocusRva", 1, b"\xA1" + hwnd_va + b"\x50\xFF\x15", 0x0C, b"\xC3"),
        ("kPlatformRestoreRva", 1, b"\xA1" + hwnd_va + b"\x6A\x09\x50\xFF\x15", 0x0E, b"\xC3"),
        ("kPlatformSetCursorPos1CheckRva", 2, b"\x80\x3D" + frozen_va + b"\x00\x74\x13\xA1", None, b""),
        ("kPlatformSetCursorPos2Rva", 2, b"\x8B\x0D" + pos2_va + b"\x50\x51\xFF\x15", None, b""),
        ("kPlatformSetCursorPos3Rva", 2, b"\xFF\x15" + iat_va + b"\x80\x3D", None, b""),
        ("kPlatformUnClipRva", 1, b"\xA1" + unclip_va + b"\x83\xE8\x01", 0x1C, b"\xC3"),
    )
    for rva_key, reloc_off, head_bytes, tail_off, tail_bytes in reloc_expectations:
        rva = rvas[rva_key]
        span = max(len(head_bytes), (tail_off + len(tail_bytes)) if tail_off is not None else 0)
        off = va_to_offset(sec_rows, image_base, image_base + rva, span)
        if off is None:
            raise ValueError(f"unmapped Platform.dll {rva_key} at RVA 0x{rva:08X}")
        if data[off:off + len(head_bytes)] != head_bytes:
            raise ValueError(f"Platform.dll {rva_key} head bytes mismatch: {data[off:off + len(head_bytes)].hex()}")
        if tail_off is not None and data[off + tail_off:off + tail_off + len(tail_bytes)] != tail_bytes:
            raise ValueError(f"Platform.dll {rva_key} target tail mismatch")
        if not any(rel_start == rva + reloc_off for rel_start, _rel_end in relocs):
            raise ValueError(f"Platform.dll {rva_key} missing expected relocation at RVA 0x{rva + reloc_off:X}")

    if cs_mod is not None:
        is_active = _decode_x86(
            cs_mod, data, image_base + rvas["kPlatformIsActiveRva"], max_bytes=16, sec_rows=sec_rows, image_base=image_base
        )
        if [ins.size for ins in is_active] != [2, 2, 2, 2, 2, 2, 2, 2]:
            raise ValueError(f"Platform.dll IsActive instruction boundaries mismatch: {[ins.size for ins in is_active]}")

    verify_spooge_focus_guard_image(platform_path.with_name("Spooge.dll"), cs_mod=cs_mod, root=root)


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("Native Hook Windows & Byte Pins")
@allure.story("Shipped Hook Registry & Collision Safety")
@allure.label("layer", "integration")
@allure.label("owner", "lss-core")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "hooks")
@allure.title("Shipped hook windows are declared in source, pairwise disjoint, and clear of Final Stand patches")
@allure.description(
    "When a player runs SOLO, AI, or Final Stand modes, multiple native runtime hooks patch "
    "game code simultaneously; overlapping hook ranges would crash the game.\n\n"
    "This test verifies that:\n\n"
    "1. all 38 shipped hook windows appear verbatim in their owning C++ source or template files;\n"
    "2. no two hook windows overlap in virtual address space;\n"
    "3. every hook maintains a safe clearance margin around Final Stand's `LastStandPatch.dll` sites.\n\n"
    "**Technical terms:**\n\n"
    "1. `SHIPPED_HOOK_WINDOWS` — registry of `(relative_path, label, static_va, stolen_bytes)` for every native patch.\n"
    "2. `FS_PATCH_WINDOWS` — Final Stand `LastStandPatch.dll` address windows requiring 16-byte clearance."
)
def test_shipped_hook_windows_present_disjoint_and_clear_of_final_stand() -> None:
    with allure.step("Validate all 38 shipped hook windows against public C++ sources"):
        verify_hook_windows_static(SHIPPED_HOOK_WINDOWS, check_sources=True, root=PUBLIC)
        attach_json(
            "Shipped hook windows summary",
            {
                "window_count": len(SHIPPED_HOOK_WINDOWS),
                "final_stand_clearance_windows": [
                    {"name": name, "va": f"0x{va:08X}", "margin": margin} for name, va, margin in FS_PATCH_WINDOWS
                ],
                "hooks": [
                    {"label": label, "va": f"0x{va:08X}", "stolen_bytes": steal, "source": rel}
                    for rel, label, va, steal in SHIPPED_HOOK_WINDOWS
                ],
            },
        )
        check_eq("Shipped hook window count = 38", len(SHIPPED_HOOK_WINDOWS), 38)


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("Native Hook Windows & Byte Pins")
@allure.story("C++ Byte-Pin Discovery")
@allure.label("layer", "integration")
@allure.label("owner", "lss-core")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "hooks")
@allure.title("C++ source tree exposes at least 100 paired k*Va / k*Bytes pins")
@allure.description(
    "Before installing any runtime patch, the mod compares pinned original machine-code bytes "
    "against `DOW2.exe` so players never run patched code on an incompatible executable.\n\n"
    "This test verifies that:\n\n"
    "1. scanning `src/adapters/dow2`, `src/variants/lss`, and `src/variants/lssfs` discovers at least `MIN_EXPECTED_BYTE_PINS` (`100`) paired pins.\n\n"
    "**Technical terms:**\n\n"
    "1. `k*Va` / `k*Bytes` — paired C++ constants pinning an expected virtual address and original instruction bytes.\n"
    "2. `MIN_EXPECTED_BYTE_PINS` — lower bound (`100`) guarding against accidental silent loss of pin coverage."
)
def test_cpp_byte_pins_discoverable() -> None:
    with allure.step("Collect paired k*Va and k*Bytes declarations from native adapters, LSS, and LSSFS hooks"):
        pins = collect_cpp_byte_pins((PUBLIC / "src/adapters/dow2", PUBLIC / "src/variants/lss", PUBLIC / "src/variants/lssfs"))
        attach_json(
            "Discovered C++ byte pins summary",
            {
                "discovered_count": len(pins),
                "minimum_required": MIN_EXPECTED_BYTE_PINS,
                "sample_pins": [
                    {"source": rel, "stem": stem, "va": f"0x{va:08X}", "length": len(raw)}
                    for rel, stem, va, raw in pins[:10]
                ],
            },
        )

    with allure.step("Verify discovered byte-pin count meets threshold and includes RelicLink pause/unpause pins"):
        check_true(
            f"Discovered byte pins ({len(pins)}) >= {MIN_EXPECTED_BYTE_PINS}",
            len(pins) >= MIN_EXPECTED_BYTE_PINS,
        )
        by_stem = {stem: (rel, va, len(raw)) for rel, stem, va, raw in pins}
        check_eq(
            "kUpdatePlatformLobbyIdAsyncPinned discovered at 0x005E7C20 (24 bytes)",
            by_stem.get("kUpdatePlatformLobbyIdAsyncPinned"),
            ("src/adapters/dow2/network/open_party_sync.cpp", 0x005E7C20, 24),
        )
        check_eq(
            "kAsyncJobDriverStartDynamicPinned discovered at 0x00558E00 (20 bytes)",
            by_stem.get("kAsyncJobDriverStartDynamicPinned"),
            ("src/adapters/dow2/network/open_party_sync.cpp", 0x00558E00, 20),
        )


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("Native Hook Windows & Byte Pins")
@allure.story("Start Routing & GameStop Stub Contract")
@allure.label("layer", "integration")
@allure.label("owner", "lss-core")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "hooks")
@allure.title("AS2/C++ Start routing omits retired detour and GameStop stub preserves 116-byte geometry")
@allure.description(
    "When a player clicks Start Match or exits a match cleanly, the lobby must route local starts "
    "through ActionScript callbacks and execute the GameStop cleanup stub without stray detours.\n\n"
    "This test verifies that:\n\n"
    "1. `native_last_stand_installation` no longer contains retired `kStartCallVa` or `MuiStartDispatch` symbols;\n"
    "2. ActionScript and C++ callback files agree on `OnLssStartLocalMatch` and `Receive_SetLssStartRouting`;\n"
    "3. `BuildNativeGameStopStub` produces an exact 116-byte stub with valid `CALL`/`RET` offsets.\n\n"
    "**Technical terms:**\n\n"
    "1. `BuildNativeGameStopStub` — 116-byte x86 machine-code trampoline in `native_game_stop.cpp`.\n"
    "2. `OnLssStartLocalMatch` — ActionScript/C++ external interface callback replacing legacy native Start detours."
)
def test_start_routing_retired_detour_and_gamestop_stub() -> None:
    with allure.step("Load optional Capstone disassembler and verify Start routing and GameStop stub"):
        cs_mod = _load_capstone()
        stub_len = verify_start_and_lifecycle_static(cs_mod=cs_mod, root=PUBLIC)
        attach_json(
            "Start routing and GameStop stub summary",
            {"gamestop_stub_bytes": stub_len, "capstone_enabled": cs_mod is not None},
        )

    with allure.step("Verify GameStop stub length"):
        check_eq("GameStop stub length = 116 bytes", stub_len, 116)


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("Native Hook Windows & Byte Pins")
@allure.story("Fail-Closed Negative Controls")
@allure.label("layer", "integration")
@allure.label("owner", "lss-core")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "hooks")
@allure.title("Negative control fails closed: {control_label}")
@allure.description(
    "Safety checks are only trustworthy if mutated pins, overlapping hooks, Final Stand collisions, "
    "or missing source addresses fail loudly instead of passing silently.\n\n"
    "This test verifies that:\n\n"
    "1. a mutated instruction byte in a synthetic PE32 image is rejected after baseline verification passes;\n"
    "2. overlapping native hook windows are rejected;\n"
    "3. a hook window encroaching on a `LastStandPatch.dll` range is rejected;\n"
    "4. a hook VA absent from its declared C++ source file is rejected.\n\n"
    "**Technical terms:**\n\n"
    "1. `verify_byte_pins` — PE32 byte comparator verifying pinned source bytes match image bytes.\n"
    "2. `verify_hook_windows_static` — static analyzer checking source presence, pairwise disjointness, and FS margin."
)
@pytest.mark.parametrize(
    ("control_id", "control_label", "expected_fragment"),
    [
        ("mutated_byte_pin", "Mutated byte pin in synthetic PE32", "byte pin mismatch"),
        ("overlapping_hooks", "Overlapping native hook windows", "hook overlap"),
        ("fs_patch_proximity", "Hook window encroaching on Final Stand LastStandPatch", "too close to LastStandPatch"),
        ("absent_source_va", "Declared hook VA absent from C++ source file", "absent from"),
    ],
)
@hide_params("control_id", "expected_fragment")
def test_negative_controls_fail_closed(control_id: str, control_label: str, expected_fragment: str) -> None:
    sample_va = 0x00401000
    sample_bytes = b"\x8B\x06\x83\xF8\x07"
    sample = ("synthetic.cpp", "kSample", sample_va, sample_bytes)

    if control_id == "mutated_byte_pin":
        with allure.step("Build synthetic PE32 image and verify unmutated baseline passes"):
            raw = bytearray(_synthetic_pe32(sample_va, sample_bytes))
            ib, rows = parse_pe_sections(bytes(raw))
            baseline_count = verify_byte_pins(bytes(raw), ib, rows, [sample] * MIN_EXPECTED_BYTE_PINS)
            attach_json(
                "Synthetic PE32 byte-pin baseline",
                {"image_base": f"0x{ib:08X}", "baseline_pins": baseline_count, "mutated_offset": "0x400"},
            )
            check_eq(f"Unmutated baseline pins = {MIN_EXPECTED_BYTE_PINS}", baseline_count, MIN_EXPECTED_BYTE_PINS)

        with allure.step("Mutate pinned instruction byte and verify validator fails closed"):
            raw[0x400] ^= 0xFF
            with pytest.raises(ValueError) as exc_info:
                verify_byte_pins(bytes(raw), ib, rows, [sample] * MIN_EXPECTED_BYTE_PINS)
    elif control_id == "overlapping_hooks":
        windows = (("", "w1", 0x004486EE, 5), ("", "w2", 0x004486F0, 5))
        with allure.step("Submit overlapping hook windows and verify static check fails closed"):
            attach_json("Overlapping hook input", {"windows": [(lbl, f"0x{va:08X}", s) for _, lbl, va, s in windows]})
            with pytest.raises(ValueError) as exc_info:
                verify_hook_windows_static(windows, check_sources=False)
    elif control_id == "fs_patch_proximity":
        windows = (("", "fs_near", 0x0044616F, 4),)
        with allure.step("Submit hook inside Final Stand clearance window and verify static check fails closed"):
            attach_json("Final Stand proximity input", {"window": ["fs_near", "0x0044616F", 4]})
            with pytest.raises(ValueError) as exc_info:
                verify_hook_windows_static(windows, check_sources=False)
    else:
        windows = (("src/adapters/dow2/match/match_mission_bridge.cpp", "bad_va", 0x00DEAD01, 5),)
        with allure.step("Submit undeclared hook VA and verify source check fails closed"):
            attach_json("Absent VA input", {"source": windows[0][0], "va": "0x00DEAD01"})
            with pytest.raises(ValueError) as exc_info:
                verify_hook_windows_static(windows, check_sources=True, root=PUBLIC)

    with allure.step("Verify error message explains rejection"):
        attach_json("Rejected negative control error", {"control_id": control_id, "error": str(exc_info.value)})
        check_true(f"Error contains {expected_fragment!r}", expected_fragment in str(exc_info.value))


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("Graphics & Focus Guard Contracts")
@allure.story("Spooge.dll Texture Mip-Clamp Guard")
@allure.label("layer", "integration")
@allure.label("owner", "lss-core")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "hooks")
@allure.title("Spooge.dll static pins, 34-byte mip-clamp stub, and Capstone boundaries hold")
@allure.description(
    "Final Stand textures can trigger rendering crashes unless the `Spooge.dll` mip-clamp guard "
    "installs cleanly on an exact instruction boundary.\n\n"
    "This test verifies that:\n\n"
    "1. `LSS_SUPPORTED_SPOOGE_SHA256` and `final_stand_texture_mip_guard.cpp` RVA/byte constants stay aligned;\n"
    "2. `kMipClampStub` is exactly 34 bytes with valid conditional branches and stolen-byte prologue.\n\n"
    "**Technical terms:**\n\n"
    "1. `Spooge.dll` — Dawn of War II rendering library hosting the texture mip-clamp patch.\n"
    "2. `kMipClampStub` — 34-byte x86 stub clamping invalid mipmap counts before returning to `kSpoogeResumeRva`."
)
def test_spooge_static_pins_stub_and_capstone_boundaries() -> None:
    with allure.step("Parse Spooge mip-clamp guard constants and validate stub geometry"):
        cs_mod = _load_capstone()
        expected_sha256, rvas, arrays = verify_spooge_static(cs_mod=cs_mod, root=PUBLIC)
        attach_json(
            "Spooge mip-clamp guard summary",
            {
                "expected_sha256": expected_sha256,
                "rvas": {key: f"0x{val:05X}" for key, val in sorted(rvas.items())},
                "stub_length": len(arrays["kMipClampStub"]),
                "capstone_enabled": cs_mod is not None,
            },
        )

    with allure.step("Verify Spooge SHA-256, RVAs, and stub size"):
        check_eq("Spooge SHA-256 hex length = 64", len(expected_sha256), 64)
        check_eq("kSpoogeCallBeforeRva = 0x15E87", rvas["kSpoogeCallBeforeRva"], 0x15E87)
        check_eq("kSpoogePatchRva = 0x15E8C", rvas["kSpoogePatchRva"], 0x15E8C)
        check_eq("kSpoogeResumeRva = 0x15E92", rvas["kSpoogeResumeRva"], 0x15E92)
        check_eq("kMipClampStub length = 34", len(arrays["kMipClampStub"]), 34)


@allure.epic("Multiplayer & Native Runtime")
@allure.feature("Graphics & Focus Guard Contracts")
@allure.story("Platform.dll & Spooge.dll Background Focus Guards")
@allure.label("layer", "integration")
@allure.label("owner", "lss-core")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "hooks")
@allure.title("Platform.dll and Spooge.dll focus-guard pins and aligned patch slots validate cleanly")
@allure.description(
    "When a player alt-tabs or runs the game in the background during automated testing or co-op "
    "waiting, the focus guard prevents cursor clipping and forced foreground grabs.\n\n"
    "This test verifies that:\n\n"
    "1. all 10 `Platform.dll` focus-guard windows and 12 aligned patch slots produce valid patched code;\n"
    "2. all 3 `Spooge.dll` window-placement/size guards and 8 aligned patch slots produce valid patched code.\n\n"
    "**Technical terms:**\n\n"
    "1. `AlignedPatchSlot` — 4-byte aligned `(rva, orig_bytes, new_bytes)` slot entry in `background_focus_guard.cpp`.\n"
    "2. `kSpoogeSwp1Rva` / `kSpoogeSwp2Rva` — `SetWindowPos` flag-guard locations in `Spooge.dll`."
)
def test_platform_static_pins_and_aligned_slots() -> None:
    with allure.step("Validate Platform.dll static focus-guard pins and 12 aligned patch slots"):
        cs_mod = _load_capstone()
        expected_sha256, rvas, arrays, slots = verify_platform_focus_guard_static(cs_mod=cs_mod, root=PUBLIC)
        attach_json(
            "Platform.dll focus guard summary",
            {
                "expected_sha256": expected_sha256,
                "slot_count": len(slots),
                "is_active_bytes": len(arrays["kPlatformIsActiveBytes"]),
                "capstone_enabled": cs_mod is not None,
            },
        )
        with allure.step("Verify Platform.dll RVAs and patch-slot count"):
            check_eq("Platform SHA-256 hex length = 64", len(expected_sha256), 64)
            for key, expected_rva in (
                ("kPlatformIsActiveRva", 0x0BBBA),
                ("kPlatformActivateAppRva", 0x0B330),
                ("kPlatformFocusBranchRva", 0x0B2FC),
                ("kPlatformShowCmdRva", 0x0BA86),
                ("kPlatformShowActivateRva", 0x0BA9C),
                ("kPlatformSetCursorPosRva", 0x0451A),
                ("kPlatformSetCursorPos1Rva", 0x03D3C),
                ("kPlatformClipCursor1Rva", 0x03FF5),
                ("kPlatformClipCursor3Rva", 0x04110),
                ("kPlatformClipCursor4Rva", 0x041B0),
                ("kPlatformSetWindowedFocusRva", 0x0B9A4),
                ("kPlatformTakeWindowFocusRva", 0x0BC00),
                ("kPlatformRestoreRva", 0x0BD50),
                ("kPlatformUnClipRva", 0x040F0),
            ):
                check_eq(f"{key} = 0x{expected_rva:05X}", rvas[key], expected_rva)
            check_eq("kPlatformIsActiveBytes length = 16", len(arrays["kPlatformIsActiveBytes"]), 16)
            check_eq("Platform patch slot count = 12", len(slots), 12)

    with allure.step("Validate Spooge.dll focus-guard pins and 8 aligned patch slots"):
        sp_sha256, sp_rvas, sp_arrays, sp_slots = verify_spooge_focus_guard_static(cs_mod=cs_mod, root=PUBLIC)
        attach_json(
            "Spooge.dll focus guard summary",
            {
                "expected_sha256": sp_sha256,
                "slot_count": len(sp_slots),
                "rvas": {k: f"0x{sp_rvas[k]:05X}" for k in ("kSpoogeSwp1Rva", "kSpoogeSwp2Rva", "kSpoogeSizeGuardRva")},
            },
        )
        with allure.step("Verify Spooge.dll focus-guard RVAs, lengths, and slot count"):
            check_eq("Spooge SHA-256 hex length = 64", len(sp_sha256), 64)
            check_eq("kSpoogeSwp1Rva = 0x1B87D", sp_rvas["kSpoogeSwp1Rva"], 0x1B87D)
            check_eq("kSpoogeSwp2Rva = 0x1BA6A", sp_rvas["kSpoogeSwp2Rva"], 0x1BA6A)
            check_eq("kSpoogeSizeGuardRva = 0x1B9CC", sp_rvas["kSpoogeSizeGuardRva"], 0x1B9CC)
            check_eq("kSpoogeSwp1Bytes length = 20", len(sp_arrays["kSpoogeSwp1Bytes"]), 20)
            check_eq("kSpoogeSwp2Bytes length = 17", len(sp_arrays["kSpoogeSwp2Bytes"]), 17)
            check_eq("kSpoogeSizeGuardBytes length = 20", len(sp_arrays["kSpoogeSizeGuardBytes"]), 20)
            check_eq("Spooge focus patch slot count = 8", len(sp_slots), 8)


def _run_standalone_tests() -> int:
    test_shipped_hook_windows_present_disjoint_and_clear_of_final_stand()
    test_cpp_byte_pins_discoverable()
    test_start_routing_retired_detour_and_gamestop_stub()
    for control_id, control_label, expected_fragment in (
        ("mutated_byte_pin", "Mutated byte pin in synthetic PE32", "byte pin mismatch"),
        ("overlapping_hooks", "Overlapping native hook windows", "hook overlap"),
        ("fs_patch_proximity", "Hook window encroaching on Final Stand LastStandPatch", "too close to LastStandPatch"),
        ("absent_source_va", "Declared hook VA absent from C++ source file", "absent from"),
    ):
        test_negative_controls_fail_closed(control_id, control_label, expected_fragment)
    test_spooge_static_pins_stub_and_capstone_boundaries()
    test_platform_static_pins_and_aligned_slots()
    print("NATIVE_HOOKS_STATIC OK: 9 standalone static checks passed")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, add_help=False)
    ap.add_argument("--game-exe", type=Path, default=None, help="Verify pinned DOW2.exe image bytes and ABI")
    ap.add_argument("--capstone-path", type=Path, default=None, help="Optional Capstone package directory")
    ap.add_argument("--selftest", action="store_true", help="Run negative controls against --game-exe")
    args, rest = ap.parse_known_args(argv)

    if args.game_exe is None and not args.selftest and args.capstone_path is None:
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

    if args.selftest and args.game_exe is None:
        print("NATIVE_HOOKS FAIL: --selftest requires --game-exe", file=sys.stderr)
        return 2
    if args.game_exe is None:
        ap.print_help()
        return 2
    if not args.game_exe.is_file():
        print(f"NATIVE_HOOKS FAIL: missing game executable: {args.game_exe}", file=sys.stderr)
        return 1

    prev_game_exe = os.environ.get("LSS_GAME_EXE")
    prev_capstone = os.environ.get("LSS_CAPSTONE_PATH")
    os.environ["LSS_GAME_EXE"] = str(args.game_exe)
    if args.capstone_path is not None:
        os.environ["LSS_CAPSTONE_PATH"] = str(args.capstone_path)
    try:
        data = args.game_exe.read_bytes()
        image_base, sec_rows = verify_image_header(data)
        cs_mod = _load_capstone(args.capstone_path)
        if args.selftest:
            run_image_selftest(data, image_base, sec_rows, cs_mod=cs_mod)
            return 0

        pins = collect_cpp_byte_pins((PUBLIC / "src/adapters/dow2", PUBLIC / "src/variants/lss", PUBLIC / "src/variants/lssfs"))
        verified_pins = verify_byte_pins(data, image_base, sec_rows, pins)
        verify_hook_windows_static(SHIPPED_HOOK_WINDOWS, check_sources=True, root=PUBLIC)
        verify_hook_windows_image(data, image_base, sec_rows, SHIPPED_HOOK_WINDOWS, cs_mod=cs_mod)
        verify_start_and_lifecycle_image(data, image_base, sec_rows, cs_mod=cs_mod)
        verify_spooge_image(args.game_exe.with_name("Spooge.dll"), cs_mod=cs_mod, root=PUBLIC)
        verify_platform_focus_guard_image(args.game_exe.with_name("Platform.dll"), cs_mod=cs_mod, root=PUBLIC)
        mode = "capstone+stdlib" if cs_mod is not None else "stdlib"
        print(f"NATIVE_HOOKS OK: sha256={EXPECTED_SHA256[:12]}... pins={verified_pins} hooks={len(SHIPPED_HOOK_WINDOWS)} mode={mode}")
        return 0
    finally:
        if prev_game_exe is None:
            os.environ.pop("LSS_GAME_EXE", None)
        else:
            os.environ["LSS_GAME_EXE"] = prev_game_exe
        if prev_capstone is None:
            os.environ.pop("LSS_CAPSTONE_PATH", None)
        else:
            os.environ["LSS_CAPSTONE_PATH"] = prev_capstone


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SystemExit:
        raise
    except (AssertionError, OSError, RuntimeError, ValueError, struct.error) as exc:
        print(f"NATIVE_HOOKS FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
