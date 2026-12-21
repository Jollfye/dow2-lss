#!/usr/bin/env python3
"""Exercise the public inventory CLI with explicit owned input and local tools.

The positive case performs one actual FFDec generation. The bad-tag case injects
one altered compiler output into the same CLI entrypoint; it does not run a
second compiler or use an accepted finished movie as an input.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
PACKAGING = common.PACKAGING
OUT = common.OUT
PRODUCER = PACKAGING / "movies" / "inventory_movie.py"

from movies import inventory_movie as producer  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402


def invoke(donor: Path, ffdec: Path, jdk: Path, output: Path, variant: str) -> subprocess.CompletedProcess:
    command = [
        sys.executable, "-B", str(PRODUCER), "--donor", str(donor),
        "--ffdec-dir", str(ffdec), "--jdk-dir", str(jdk), "--output-dir", str(output),
    ]
    if variant != "lss":
        command.extend(("--variant", variant))
    return common.run_subprocess(command, timeout=420)


def check_preservation(donor: bytes, output: bytes, expected_action_sha256: str) -> None:
    original = gfx_codec.Movie(donor)
    final = gfx_codec.Movie(output)
    added = [
        n for n, tag in enumerate(final.tags)
        if tag.code == 12 and hashlib.sha256(tag.raw).hexdigest().upper() == expected_action_sha256
    ]
    common.require(len(original.tags) == 705 and len(final.tags) == 706 and len(added) == 1,
                   "unexpected tag census or added action")
    common.require(final.tags[added[0] + 1].code == 1, "added action not before ShowFrame")
    retained = [tag.raw for n, tag in enumerate(final.tags) if n != added[0]]
    common.require(retained == [tag.raw for tag in original.tags], "original tag bytes or order changed")
    common.require(
        original.first_tag == final.first_tag and donor[:4] == output[:4]
        and donor[8:original.first_tag] == output[8:final.first_tag],
        "non-length header changed",
    )


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--donor", type=Path, required=True)
    ap.add_argument("--ffdec-dir", type=Path, required=True)
    ap.add_argument("--jdk-dir", type=Path, required=True)
    ap.add_argument("--variant", choices=producer.PROFILES, default="lss")
    ap.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    ap.add_argument("--keep-output", action="store_true")
    args = ap.parse_args(argv)
    common.require(os.name == "nt", "Windows is required")
    common.validate_run_id(args.run_id)
    donor = toolchain.checked_existing(args.donor, "file", "TEST_DONOR")
    ffdec = toolchain.checked_existing(args.ffdec_dir, "dir", "TEST_FFDEC")
    jdk = toolchain.checked_existing(args.jdk_dir, "dir", "TEST_JDK")
    profile = producer.PROFILES[args.variant]
    common.require(common.identity(donor) == profile.donor, "donor pin")

    dependencies = [
        PRODUCER, PACKAGING / "ui" / "__init__.py", PACKAGING / "ui" / "codec" / "toolchain.py",
        PACKAGING / "ui" / "codec" / "gfx_codec.py",
        producer.SOURCE, toolchain.TOOLPINS, toolchain.PREFS_SOURCE,
        toolchain.PROBE_SOURCE, donor,
    ]
    before = {str(path): common.identity(path) for path in dependencies}
    stem = f"inventory-cli-{args.run_id}-"
    fixture = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "fixtures")))
    wrong_donor = fixture / "wrong.gfx"
    toolchain.write_new(wrong_donor, b"not a supported inventory movie\n")
    wrong_ffdec = fixture / "wrong-ffdec"
    toolchain.make_directory(wrong_ffdec)
    existing = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "existing")))
    sentinel = existing / "sentinel.txt"
    toolchain.write_new(sentinel, b"preserve this file\n")

    good = OUT / (stem + "good")
    generated = invoke(donor, ffdec, jdk, good, args.variant)
    common.require(generated.returncode == 0, f"positive exit {generated.returncode}: {generated.stderr}")
    result_path = good / "last_stand_inventory.gfx"
    common.require(common.identity(result_path) == profile.movie, "movie pin")
    result = result_path.read_bytes()
    check_preservation(donor.read_bytes(), result, profile.action_tag[1])
    receipt = json.loads((good / "inventory_receipt.json").read_text(encoding="utf-8"))
    common.require(
        receipt["status"] == "PASS_SCOPED"
        and receipt["variant"] == args.variant
        and receipt["donor"]["sha256"] == profile.donor[1]
        and receipt["action"]["sha256"] == profile.action_tag[1]
        and receipt["inverse_matches_donor"] is True
        and receipt["scope"]["game_launched"] is False
        and receipt["scope"]["ui_archive_built"] is False,
        "positive receipt",
    )

    bad_donor_out = OUT / (stem + "bad-donor")
    common.assert_refusal(invoke(wrong_donor, ffdec, jdk, bad_donor_out, args.variant), "DONOR_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad_donor_out), "bad donor created output")
    bad_tool_out = OUT / (stem + "bad-tool")
    wrong_variant = "lssfs" if args.variant == "lss" else "lss"
    wrong_variant_out = OUT / (stem + "wrong-variant")
    common.assert_refusal(invoke(donor, ffdec, jdk, wrong_variant_out, wrong_variant), "DONOR_")
    common.require(not os.path.lexists(wrong_variant_out), "wrong variant created output")
    common.assert_refusal(invoke(donor, wrong_ffdec, jdk, bad_tool_out, args.variant), "FFDEC_")
    common.require(not os.path.lexists(bad_tool_out), "bad tool created output")
    common.assert_refusal(invoke(donor, ffdec, jdk, existing, args.variant), "OUTPUT_ALREADY_EXISTS")
    common.require(sentinel.read_bytes() == b"preserve this file\n", "existing output was changed")
    nested = fixture / "nested-output"
    common.assert_refusal(invoke(donor, ffdec, jdk, nested, args.variant), "OUTPUT_MUST_BE_DIRECT_CHILD_OF_PUBLIC_OUT")
    common.require(not os.path.lexists(nested), "nested output was created")

    compiled = bytearray((good / "scratch" / "compiled_additive.gfx").read_bytes())
    movie = gfx_codec.Movie(bytes(compiled))
    actions = [tag for tag in movie.tags if tag.code == 12]
    common.require(len(actions) == 1 and actions[0].len > 0, "positive compiler action shape")
    compiled[actions[0].body + actions[0].len - 1] ^= 1
    invalid_tag = OUT / (stem + "bad-tag")
    saved = producer.compile_actions
    try:
        producer.compile_actions = lambda *_: (bytes(compiled), {"test_control": "corrupted compiled tag"})
        capture = io.StringIO()
        with contextlib.redirect_stderr(capture), contextlib.redirect_stdout(io.StringIO()):
            code = producer.main([
                "--donor", str(donor), "--ffdec-dir", str(ffdec),
                "--jdk-dir", str(jdk), "--output-dir", str(invalid_tag),
                "--variant", args.variant,
            ])
    finally:
        producer.compile_actions = saved
    response = json.loads(capture.getvalue())
    common.require(code == 2 and response.get("reason") == "COMPILED_ACTION_IDENTITY_MISMATCH",
                   f"bad-tag refusal: {response}")
    common.require(
        not os.path.lexists(invalid_tag / "last_stand_inventory.gfx")
        and not os.path.lexists(invalid_tag / "inventory_receipt.json"),
        "bad tag produced an accepted output",
    )
    common.require((invalid_tag / "inventory_failure.json").is_file(), "bad tag failure receipt missing")
    common.require(before == {str(path): common.identity(path) for path in dependencies},
                   "a producer runtime dependency changed")
    if not args.keep_output:
        common.cleanup_out_prefix(stem)
    print(json.dumps({
        "status": "PASS",
        "variant": args.variant,
        "cases": [
            "real_generation", "wrong_donor", "wrong_variant", "wrong_tool",
            "existing_output", "nested_output", "wrong_compiled_tag",
        ],
        "run_id": args.run_id,
        "positive_output": str(good),
    }))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
