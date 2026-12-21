#!/usr/bin/env python3
"""Focused archive regression: one real vendor invocation when explicitly run.

Uses caller-supplied movies and a caller-supplied pinned Archive.exe.
All temporary directories stay under `public/out/` and are removed unless `--keep-output` is given.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import uuid
import zlib

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
PACKAGING = common.PACKAGING
OUT = common.OUT
CLI = PACKAGING / "movies" / "ui_archive.py"

from movies import ui_archive as producer  # noqa: E402
from ui.codec import toolchain  # noqa: E402


def invoke(inputs: dict, archiver: Path, output: Path) -> subprocess.CompletedProcess:
    command = [sys.executable, "-B", str(CLI)]
    for name in producer.MEMBERS:
        command.extend(("--" + name, str(inputs[name])))
    command.extend(("--archiver", str(archiver), "--output-dir", str(output)))
    return common.run_subprocess(command, timeout=240)


def independent_physical_check(data: bytes, inputs: dict) -> None:
    """Use measured fixed bytes and layout, independently of the producer's pins and index walk."""
    common.require(len(data) == 138718 and data[:12] == b"_ARCHIVE" + struct.pack("<I", 5), "header")
    common.require(struct.unpack_from("<5I", data, 0xAC) == (476, 196, 138242, 1, 0), "root index bounds")
    common.require(data[192:196] == bytes.fromhex("F791E26A"), "clock")
    rows = (
        ("hero", b"last_stand_hero_selection_panel.gfx", 196, 39820, 152440,
         "4B96674640A8282BB8F6C119C4D6711BFE409DA979398A3AD24030825007A488", 0x24530AD5),
        ("matchmaking", b"last_stand_matchmaking.gfx", 40276, 32952, 182330,
         "42DE0B45568BADF6128C0453A529C3B0F4115E5FB758D87669F87D042443C3F1", 0x315C2B22),
        ("party", b"last_stand_party_panel.gfx", 73488, 21414, 83683,
         "8A772186B6D336700D9996B0162D440F78672C19619F5B9E179B2D11123B2EEB", 0xE9FAC9C1),
        ("inventory", b"last_stand_inventory.gfx", 95162, 42820, 159525,
         "89BD9BE94EB304EA4CC52960D8F7DACEDD132453EF1EBAEFAC8F0CC5A65C8D26", 0xFE6DC903),
    )
    end = 196
    for label, basename, physical, compressed, expected_bytes, expected_sha, expected_crc in rows:
        common.require(physical == end, "physical block gap")
        common.require(data[physical:physical + 256] == basename + bytes(256 - len(basename)), "physical name")
        crc = struct.unpack_from("<I", data, physical + 256)[0]
        payload = physical + 260
        decoder = zlib.decompressobj()
        raw = decoder.decompress(data[payload:payload + compressed], expected_bytes + 1)
        common.require(decoder.eof and not decoder.unused_data and not decoder.unconsumed_tail, "zlib EOF")
        raw += decoder.flush()
        common.require(
            raw == inputs[label].read_bytes()
            and len(raw) == expected_bytes
            and hashlib.sha256(raw).hexdigest().upper() == expected_sha
            and zlib.crc32(raw) & 0xFFFFFFFF == crc == expected_crc,
            "member bytes or CRC",
        )
        end = payload + compressed
    common.require(end == 138242 and end + 476 == len(data), "data/index EOF")
    common.require(
        hashlib.sha256(data).hexdigest().upper() == "10D3DE626FC9B82F2EE9DD91F489A8C75B1AE2D7EA93A049F66D0A7684C7FEA2",
        "archive hash",
    )


def mutation_refusals(archive: bytes, members: dict) -> None:
    """Mutate the single run's archive in memory; do not invoke the archiver again."""
    index_offset = struct.unpack_from("<I", archive, 0xB4)[0]
    changed = bytearray(archive)
    changed[index_offset] ^= 1
    common.expect_toolchain_refusal(lambda: producer.validate_archive(bytes(changed), members), "SGA_INDEX_LAYOUT")

    changed = bytearray(archive)
    changed[196 + 256] ^= 1
    common.expect_toolchain_refusal(lambda: producer.validate_archive(bytes(changed), members), "SGA_CRC_MISMATCH")

    changed = bytearray(archive)
    changed[196 + 260] ^= 0xFF
    common.expect_toolchain_refusal(lambda: producer.validate_archive(bytes(changed), members), "SGA_ZLIB_STREAM_MISMATCH")

    changed = bytearray(archive)
    compressed_field = index_offset + 222 + 22 + 8
    compressed = struct.unpack_from("<I", changed, compressed_field)[0]
    struct.pack_into("<I", changed, compressed_field, compressed - 1)
    common.expect_toolchain_refusal(lambda: producer.validate_archive(bytes(changed), members), "SGA_ZLIB_STREAM_MISMATCH")

    changed = bytearray(archive)
    needle = b"last_stand_party_panel.gfx\0"
    at = archive.find(needle, index_offset)
    common.require(at >= index_offset, "party index string missing")
    changed[at] ^= 1
    common.expect_toolchain_refusal(lambda: producer.validate_archive(bytes(changed), members), "SGA_MEMBER_PATH_MISMATCH")

    changed = bytearray(archive)
    changed[12] ^= 1
    common.expect_toolchain_refusal(lambda: producer.normalize_archive(bytes(changed), members),
                                    "ARCHIVE_IDENTITY_MISMATCH")

    changed = bytearray(archive)
    changed[192] ^= 0xFF
    normalized, facts = producer.normalize_archive(bytes(changed), members)
    common.require(
        normalized == archive and facts["before"]["clock_hex"] != facts["after"]["clock_hex"],
        "clock normalization did not preserve the candidate outside its four-byte clock",
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in producer.MEMBERS:
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--archiver", required=True, type=Path)
    parser.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    parser.add_argument("--keep-output", action="store_true")
    args = parser.parse_args(argv)
    common.require(os.name == "nt", "Windows is required")
    common.validate_run_id(args.run_id)
    inputs = {name: toolchain.checked_existing(getattr(args, name), "file", "TEST_" + name.upper())
              for name in producer.MEMBERS}
    for name, path in inputs.items():
        spec = producer.MEMBERS[name]
        common.require(common.identity(path) == (spec["bytes"], spec["sha256"]), "input pin: " + name)
    archiver = toolchain.checked_existing(args.archiver, "file", "TEST_ARCHIVER")
    common.require(common.identity(archiver) == (producer.ARCHIVER_BYTES, producer.ARCHIVER_SHA256), "archiver pin")
    dependencies = [
        CLI, PACKAGING / "movies" / "last_stand_ui_identity.py", PACKAGING / "ui" / "__init__.py",
        PACKAGING / "ui" / "codec" / "toolchain.py",
        *inputs.values(), archiver,
    ]
    before = {str(path): common.identity(path) for path in dependencies}
    stem = f"ui-archive-{args.run_id}-"
    fixture = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "fixtures")))
    wrong = fixture / "wrong.gfx"
    toolchain.write_new(wrong, b"unsupported movie\n")
    bad_tool = fixture / "bad-archive.exe"
    toolchain.write_new(bad_tool, b"unsupported archive tool\n")
    existing = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "existing")))
    sentinel = existing / "sentinel.txt"
    toolchain.write_new(sentinel, b"preserve\n")

    good = OUT / (stem + "good")
    result = invoke(inputs, archiver, good)
    common.require(result.returncode == 0, f"fresh archive did not reproduce the pin: {result.stderr}")
    common.require(producer.ARCHIVE_NAME == "LSS.sga", "release archive filename")
    output = good / producer.ARCHIVE_NAME
    common.require(common.identity(output) == (producer.ARCHIVE_BYTES, producer.ARCHIVE_SHA256), "output identity")
    archive = output.read_bytes()
    independent_physical_check(archive, inputs)
    receipt = json.loads((good / "ui_archive_receipt.json").read_text(encoding="utf-8"))
    common.require(
        receipt["status"] == "PASS_SCOPED" and receipt["archiver_run"]["invocations"] == 1
        and receipt["archiver_run"]["exit_code"] == 0 and receipt["inputs_unchanged"]
        and receipt["scope"]["reference_archive_used"] is False
        and receipt["scope"]["member_derivation_proved"] is False
        and len(receipt["normalization"]["after"]["members"]) == 4,
        "receipt scope",
    )
    member_bytes = {producer.MEMBERS[name]["path"]: path.read_bytes() for name, path in inputs.items()}
    mutation_refusals(archive, member_bytes)

    bad_inputs = dict(inputs)
    bad_inputs["hero"] = wrong
    bad = OUT / (stem + "bad-member")
    common.assert_refusal(invoke(bad_inputs, archiver, bad), "MEMBER_HERO_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "bad member created output")
    bad_inputs["hero"] = fixture / "absent.gfx"
    bad = OUT / (stem + "missing-member")
    common.assert_refusal(invoke(bad_inputs, archiver, bad), "MEMBER_HERO_UNREADABLE")
    common.require(not os.path.lexists(bad), "missing member created output")
    bad = OUT / (stem + "bad-tool")
    common.assert_refusal(invoke(inputs, bad_tool, bad), "ARCHIVER_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "bad archiver created output")
    common.assert_refusal(invoke(inputs, archiver, existing), "OUTPUT_ALREADY_EXISTS")
    common.require(sentinel.read_bytes() == b"preserve\n", "existing output changed")
    nested = fixture / "nested"
    common.assert_refusal(invoke(inputs, archiver, nested), "OUTPUT_MUST_BE_DIRECT_CHILD_OF_PUBLIC_OUT")
    common.require(not os.path.lexists(nested), "nested output created")

    malformed = bytearray(archive)
    malformed[12] ^= 1
    bad = OUT / (stem + "bad-output")
    saved = producer.build_raw
    try:
        producer.build_raw = lambda *_: (bytes(malformed), {"test_control": True})
        errors = io.StringIO()
        argv_retry = []
        for name, path in inputs.items():
            argv_retry.extend(("--" + name, str(path)))
        argv_retry.extend(("--archiver", str(archiver), "--output-dir", str(bad)))
        with contextlib.redirect_stderr(errors), contextlib.redirect_stdout(io.StringIO()):
            code = producer.main(argv_retry)
    finally:
        producer.build_raw = saved
    failure = json.loads(errors.getvalue())
    common.require(code == 2 and failure.get("reason") == "ARCHIVE_IDENTITY_MISMATCH",
                   f"non-clock divergence refusal: {failure}")
    common.require(
        not os.path.lexists(bad / producer.ARCHIVE_NAME)
        and not os.path.lexists(bad / "ui_archive_receipt.json")
        and (bad / "ui_archive_failure.json").is_file(),
        "bad candidate was published",
    )
    common.require(before == {str(path): common.identity(path) for path in dependencies}, "dependency changed")
    if not args.keep_output:
        common.cleanup_out_prefix(stem)
    print(json.dumps({
        "status": "PASS",
        "run_id": args.run_id,
        "cases": [
            "one_real_archiver", "independent_four_member_inflate_crc_eof", "clock_only",
            "bad_index", "bad_crc", "bad_zlib", "truncated_zlib", "extra_path",
            "nonclock_divergence", "bad_member", "missing_member", "bad_tool",
            "existing_output", "nested_output", "no_output_on_bad_candidate",
        ],
        "positive_output": str(good),
    }))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
