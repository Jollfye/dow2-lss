#!/usr/bin/env python3
"""Focused PARTY CLI regression using an explicitly supplied owned original."""
from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
PACKAGING = common.PACKAGING
OUT = common.OUT
CLI = PACKAGING / "movies" / "party_movie.py"

from movies import party_movie as producer  # noqa: E402
from ui.codec import gfx_codec, toolchain  # noqa: E402
from ui.lobby import party_panel_interactions, party_panel_transform as transform  # noqa: E402


def invoke(donor: Path, output: Path) -> subprocess.CompletedProcess:
    return common.run_subprocess(
        [sys.executable, "-B", str(CLI), "--donor", str(donor), "--output-dir", str(output)],
        timeout=120,
    )


def open_classifier(code: bytes, mode: int, kind: int) -> bool:
    """Interpret the actual classifier statement, not a restatement of its condition."""
    stack, scope = [], {"mode": mode, "kind": kind}
    for action in gfx_codec.iter_actions(code):
        op = action["op"]
        if op == 0x96:
            pos = action["payload"]
            while pos < action["nxt"]:
                push_kind = code[pos]
                pos += 1
                if push_kind == 0:
                    end = code.index(b"\0", pos, action["nxt"])
                    stack.append(code[pos:end].decode("ascii"))
                    pos = end + 1
                elif push_kind == 7:
                    stack.append(struct.unpack_from("<i", code, pos)[0])
                    pos += 4
                else:
                    raise AssertionError("classifier push kind")
        elif op == 0x1C:
            stack.append(scope[stack.pop()])
        elif op == 0x49:
            right, left = stack.pop(), stack.pop()
            stack.append(left == right)
        elif op == 0x12:
            stack.append(not bool(stack.pop()))
        elif op == 0x10:
            right, left = stack.pop(), stack.pop()
            stack.append(bool(left) and bool(right))
        elif op == 0x3C:
            value, name = stack.pop(), stack.pop()
            common.require(name == "isAi", "classifier local")
            scope[name] = value
        else:
            raise AssertionError("unexpected classifier opcode " + hex(op))
    common.require(not stack and "isAi" in scope, "classifier stack")
    return scope["isAi"]


def open_party_controls(baseline: bytes) -> bytes:
    candidate, facts = transform.derive_open_slots(baseline)
    _, old_tag, old_stream, _ = transform._view(baseline)
    _, tag, stream, _ = transform._view(candidate)
    old_hit = transform._function(old_stream, party_panel_interactions.HELPER)
    hit = transform._function(stream, party_panel_interactions.HELPER)
    old_body = old_stream[old_hit["code_off"]:old_hit["nxt"]]
    body = stream[hit["code_off"]:hit["nxt"]]
    common.require(old_body.count(transform.OPEN_IS_AI) == 1, "classifier anchor")
    at = old_body.index(transform.OPEN_IS_AI) + len(transform.OPEN_IS_AI) - 1
    size = len(transform.OPEN_KIND_EXCLUSION)
    common.require(body[at:at + size] == transform.OPEN_KIND_EXCLUSION, "classifier insertion")
    fragment_start = at - len(transform.OPEN_IS_AI) + 1
    fragment = body[fragment_start:at + size + 1]
    for mode in (0, 1, 2):
        for kind in (0, 1, 2, 3, 4, 5):
            common.require(open_classifier(fragment, mode, kind) == (mode == 2 and kind != 4),
                           "OPEN classifier truth table")
    old_actions = {a["off"]: a for a in gfx_codec.iter_actions(old_body)}
    normalized = bytearray(body[:at] + body[at + size:])
    for action in gfx_codec.iter_actions(body):
        if at <= action["off"] < at + size:
            common.require(action["op"] not in (0x99, 0x9D), "inserted branch")
            continue
        old_off = action["off"] - (size if action["off"] >= at + size else 0)
        old = old_actions.get(old_off)
        common.require(old is not None and old["op"] == action["op"], "classifier action mapping")
        if action["op"] in (0x99, 0x9D):
            target = action["nxt"] + struct.unpack_from("<h", body, action["payload"])[0]
            common.require(not at <= target <= at + size, "branch enters inserted classifier")
            old_target = target - (size if target > at + size else 0)
            expected = old["nxt"] + struct.unpack_from("<h", old_body, old["payload"])[0]
            common.require(old_target == expected, "classifier branch destination changed")
            struct.pack_into("<h", normalized, old["payload"], old_target - old["nxt"])
    common.require(bytes(normalized) == old_body, "classifier helper inverse")
    restored_stream = bytearray(stream[:hit["code_off"]] + normalized + stream[hit["nxt"]:])
    struct.pack_into("<H", restored_stream, hit["code_len_off"], len(old_body))
    common.require(bytes(restored_stream) == old_stream, "classifier stream inverse")
    restored = bytearray(
        candidate[:tag.off] + gfx_codec.emit_long_tag(12, bytes(restored_stream)) + candidate[tag.body + tag.len:]
    )
    struct.pack_into("<I", restored, 4, len(restored))
    common.require(
        bytes(restored) == baseline and old_tag.code == tag.code == 12 and facts["movie_inverse"],
        "classifier whole-movie inverse",
    )
    return candidate


def controls(donor: bytes, expected: bytes) -> None:
    rank, rank_fact = transform.rank_edge(donor)
    result, result_fact = transform.interaction_edge(rank)
    common.require(
        (len(rank), toolchain.sha(rank)) == transform.PINS["rank"]
        and (len(result), toolchain.sha(result)) == transform.PINS["party"],
        "stage pins",
    )
    common.require(
        rank_fact["tail_bytes"] == 157
        and rank_fact["tail_sha256"] == transform.RANK_TAIL_SHA256
        and rank_fact["helper_sha256"] == transform.RANK_HELPER_SHA256,
        "rank emitter pins",
    )
    common.require(
        all(
            fact["pool_independent"]
            and fact["other_tags_identical"] == 272
            and fact["inverse_matches_input"]
            and fact["branch_bounds_checked"]
            and fact["native_getter_unchanged"]
            for fact in (rank_fact, result_fact)
        ),
        "stage proof",
    )
    _, _, old_stream, _ = transform._view(donor)
    _, _, new_stream, _ = transform._view(result)
    common.require(
        transform._definition(old_stream, party_panel_interactions.GETTER)
        == transform._definition(new_stream, party_panel_interactions.GETTER)
        and transform._definition(old_stream, "OnWargearRollOver")
        == transform._definition(new_stream, "OnWargearRollOver"),
        "native getter or rollover changed",
    )

    opened = open_party_controls(result)
    common.require((len(opened), toolchain.sha(opened)) == transform.PINS["open"], "same-run OPEN pin")
    rebuilt, cb_fact = transform.derive_lobby_click_callbacks(opened)
    common.require(rebuilt == expected and cb_fact["stream_inverse"] and cb_fact["movie_inverse"],
                   "same-run callbacks replay")

    bad_open = bytearray(opened)
    bad_open[-1] ^= 1
    common.expect_toolchain_refusal(lambda: transform.derive_lobby_click_callbacks(bytes(bad_open)),
                                    "PARTY_OPEN_IDENTITY_MISMATCH")
    changed = bytearray(result)
    changed[-1] ^= 1
    common.expect_toolchain_refusal(lambda: transform.derive_open_slots(bytes(changed)), "PARTY_PARTY_IDENTITY_MISMATCH")

    changed = bytearray(donor)
    changed[-1] ^= 1
    common.expect_toolchain_refusal(lambda: transform.rank_edge(bytes(changed)), "PARTY_DONOR_IDENTITY_MISMATCH")
    changed = bytearray(rank)
    changed[-1] ^= 1
    common.expect_toolchain_refusal(lambda: transform.interaction_edge(bytes(changed)), "PARTY_RANK_IDENTITY_MISMATCH")
    common.expect_toolchain_refusal(lambda: transform._no_pool_references(b"\x96\x02\x00\x08\x00"),
                                    "PARTY_GENERATED_POOL_REFERENCE")
    common.expect_toolchain_refusal(lambda: transform._no_pool_references(b"\x96\x01\x00\x0a"),
                                    "PARTY_GENERATED_PUSH_KIND")
    common.expect_toolchain_refusal(lambda: transform._no_pool_references(b"\x9d\x02\x00\x01\x00"),
                                    "TAIL_BRANCH_TARGET")

    _, tag, stream, _ = transform._view(donor)
    init = transform._function(stream, transform.INIT)
    changed_tag = bytearray(donor)
    changed_tag[tag.off] ^= 0x40
    common.expect_toolchain_refusal(lambda: transform._view(bytes(changed_tag)), "PARTY_ROOT_ACTION_TAG")

    saved = transform.PINS["donor"]
    try:
        changed_pool = bytearray(donor)
        pool = gfx_codec.iter_actions(stream)[0]
        candidates = [i for i in range(pool["payload"] + 2, pool["nxt"]) if 32 < stream[i] < 127]
        common.require(bool(candidates), "no printable pool byte for mutation")
        changed_pool[tag.body + candidates[0]] ^= 1
        mutated = bytes(changed_pool)
        transform.PINS["donor"] = (len(mutated), toolchain.sha(mutated))
        common.expect_toolchain_refusal(lambda: transform.rank_edge(mutated), "PARTY_POOL_IDENTITY_MISMATCH")

        changed_function = bytearray(donor)
        changed_function[tag.body + init["payload"]] ^= 1
        mutated = bytes(changed_function)
        transform.PINS["donor"] = (len(mutated), toolchain.sha(mutated))
        common.expect_toolchain_refusal(lambda: transform.rank_edge(mutated), "PARTY_FUNCTION_NOT_UNIQUE_InitPlayer")
    finally:
        transform.PINS["donor"] = saved

    saved = transform.PINS["rank"]
    try:
        transform.PINS["rank"] = (saved[0], "0" * 64)
        common.expect_toolchain_refusal(lambda: transform.rank_edge(donor), "PARTY_RANK_IDENTITY_MISMATCH")
    finally:
        transform.PINS["rank"] = saved


def source_change_refusal(donor: Path, output: Path, movie: bytes, stages: list[dict], name: str) -> None:
    saved_derive = producer.party_panel_transform.derive
    saved_fact = producer.base_cli.file_fact

    def changed_fact(path, label):
        fact, file_id = saved_fact(path, label)
        if label == "SOURCE_AFTER_" + name:
            fact = {**fact, "sha256": "0" * 64}
        return fact, file_id

    try:
        producer.party_panel_transform.derive = lambda *_: (movie, stages)
        producer.base_cli.file_fact = changed_fact
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors), contextlib.redirect_stdout(io.StringIO()):
            code = producer.main(["--donor", str(donor), "--output-dir", str(output)])
    finally:
        producer.party_panel_transform.derive = saved_derive
        producer.base_cli.file_fact = saved_fact
    response = json.loads(errors.getvalue())
    common.require(
        code == 2 and response.get("reason") == "SOURCE_CHANGED_DURING_BUILD"
        and response.get("detail") == name and not os.path.lexists(output),
        f"{name} change refusal: {response}",
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", required=True, type=Path)
    parser.add_argument("--run-id", default=uuid.uuid4().hex[:10])
    parser.add_argument("--keep-output", action="store_true")
    args = parser.parse_args(argv)
    common.require(os.name == "nt", "Windows is required")
    common.validate_run_id(args.run_id)
    donor = toolchain.checked_existing(args.donor, "file", "TEST_DONOR")
    common.require(common.identity(donor) == transform.PINS["donor"], "donor pin")
    dependencies = [
        CLI, PACKAGING / "movies" / "lobby_base_stage.py", PACKAGING / "ui" / "__init__.py",
        PACKAGING / "ui" / "lobby" / "lobby_base_layout.py", PACKAGING / "ui" / "codec" / "gfx_codec.py",
        PACKAGING / "ui" / "lobby" / "lobby_action_tails.py", PACKAGING / "ui" / "lobby" / "party_panel_transform.py",
        PACKAGING / "ui" / "lobby" / "party_panel_interactions.py", PACKAGING / "ui" / "codec" / "toolchain.py", donor,
    ]
    before = {str(path): common.identity(path) for path in dependencies}
    stem = f"party-movie-{args.run_id}-"
    fixture = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "fixtures")))
    wrong_donor = fixture / "wrong.gfx"
    toolchain.write_new(wrong_donor, b"unsupported party donor\n")
    existing = toolchain.create_output(toolchain.preflight_output(OUT / (stem + "existing")))
    sentinel = existing / "sentinel.txt"
    toolchain.write_new(sentinel, b"preserve\n")

    good = OUT / (stem + "good")
    result = invoke(donor, good)
    common.require(result.returncode == 0, f"positive exit {result.returncode}: {result.stderr}")
    movie_path = good / "last_stand_party_panel.gfx"
    common.require(common.identity(movie_path) == transform.PINS["callbacks"], "final movie pin")
    movie = movie_path.read_bytes()
    receipt = json.loads((good / "party_movie_receipt.json").read_text(encoding="utf-8"))
    stages = receipt["stages"]
    common.require(
        receipt["status"] == "PASS_SCOPED"
        and [(row["name"], row["bytes"], row["sha256"]) for row in stages]
        == [(name, *transform.PINS[name]) for name in ("rank", "party", "open", "callbacks")]
        and receipt["scope"]["ffdec_used"] is False and receipt["scope"]["ui_archive_built"] is False,
        "receipt scope",
    )
    controls(donor.read_bytes(), movie)

    bad = OUT / (stem + "bad-donor")
    common.assert_refusal(invoke(wrong_donor, bad), "DONOR_IDENTITY_MISMATCH")
    common.require(not os.path.lexists(bad), "wrong donor created output")
    common.assert_refusal(invoke(donor, existing), "OUTPUT_ALREADY_EXISTS")
    common.require(sentinel.read_bytes() == b"preserve\n", "existing output changed")
    nested = fixture / "nested"
    common.assert_refusal(invoke(donor, nested), "OUTPUT_MUST_BE_DIRECT_CHILD_OF_PUBLIC_OUT")
    common.require(not os.path.lexists(nested), "nested output was created")
    source_change_refusal(donor, OUT / (stem + "changed-source"), movie, stages, "party")
    source_change_refusal(donor, OUT / (stem + "changed-python"), movie, stages, "python")
    common.require(before == {str(path): common.identity(path) for path in dependencies}, "dependency changed")
    if not args.keep_output:
        common.cleanup_out_prefix(stem)
    print(json.dumps({
        "status": "PASS",
        "run_id": args.run_id,
        "positive_output": str(good),
        "cases": [
            "real_generation", "three_stage_pins", "tail_and_helper_generation",
            "two_inverses", "preserve_tags_and_getters", "two_input_mutations",
            "pool_reference", "push_kind", "branch_target", "tag_anchor",
            "pool_anchor", "function_anchor", "wrong_result_pin", "wrong_donor",
            "open_actual_classifier_18_cases", "open_whole_inverse_and_refusal",
            "existing_output", "nested_output", "source_changed", "python_changed",
        ],
    }))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
