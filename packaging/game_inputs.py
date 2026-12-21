"""Prepare checked build inputs from an owned Retribution installation."""
from __future__ import annotations

import argparse
from collections import defaultdict
import json
from pathlib import Path, PurePosixPath
import sys
import zlib

sys.dont_write_bytecode = True
import game_input_profile as profile  # noqa: E402
from tables.sga_index import read_index  # noqa: E402
from ui.codec import toolchain  # noqa: E402


def prepare(game_root: Path, output_dir: Path, variant: str = "lss") -> dict:
    output = toolchain.preflight_output(output_dir)
    game = toolchain.checked_existing(game_root, "dir", "GAME_INPUT_ROOT")
    inputs = profile.PROFILES[variant]
    exe = toolchain.hash_pinned(game / "DOW2.exe", profile.EXECUTABLE[1], "GAME_INPUT_EXECUTABLE")
    toolchain.require(exe["bytes"] == profile.EXECUTABLE[0], "GAME_INPUT_EXECUTABLE_SIZE")
    descriptor, module, module_id = toolchain.read_pinned(
        game / inputs.descriptor, *inputs.descriptor_pin, "GAME_INPUT_DESCRIPTOR", inputs.descriptor_pin[0])

    by_archive = defaultdict(list)
    for source in inputs.members:
        by_archive[(source.archive, source.alias)].append(source)

    archives = []
    payload = {inputs.descriptor: descriptor}
    members = {inputs.descriptor: {"source": module["path"]}}
    for (archive, alias), sources in by_archive.items():
        index = read_index(game / inputs.archive_directory / archive, alias)
        archives.append(index)
        wanted = {item.member: item for item in sources}
        found = {}
        for entry in index.members():
            if entry.path in wanted:
                toolchain.require(entry.path not in found, "GAME_INPUT_DUPLICATE_MEMBER", entry.path)
                found[entry.path] = entry
        missing = wanted.keys() - found.keys()
        toolchain.require(not missing, "GAME_INPUT_MEMBER_MISSING", f"{archive}: {sorted(missing)}")
        for name, source in wanted.items():
            basename = PurePosixPath(name).name
            toolchain.require(basename not in payload, "GAME_INPUT_DUPLICATE_OUTPUT", basename)
            payload[basename] = index.read_member(found[name], source.pin)
            members[basename] = {"archive": str(index.path), "member": name}

    for archive in archives:
        archive.current()
    for fact, identity in ((exe, exe["identity"]), (module, module_id)):
        path = toolchain.checked_existing(fact["path"], "file", "GAME_INPUT_SOURCE")
        toolchain.require(toolchain.file_identity(path.lstat()) == identity, "GAME_INPUT_SOURCE_CHANGED", str(path))

    output = toolchain.create_output(output)
    for name, data in payload.items():
        path = output / name
        toolchain.write_new(path, data)
        observed = toolchain.hash_pinned(path, toolchain.sha(data), "GAME_INPUT_READBACK")
        members[name].update({"path": observed["path"], "bytes": observed["bytes"], "sha256": observed["sha256"]})
    receipt = {"status": "OK", "variant": variant, "game_root": str(game),
               "executable": {key: value for key, value in exe.items() if key != "identity"},
               "archives": [index.fact() for index in archives], "inputs": members}
    toolchain.write_new(output / "game_input_receipt.json", (json.dumps(receipt, indent=2) + "\n").encode("utf-8"))
    return {"status": "OK", "variant": variant, "output_dir": str(output), "files": len(payload)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-root", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--variant", choices=profile.PROFILES, default="lss")
    args = parser.parse_args()
    try:
        print(json.dumps(prepare(args.game_root, args.output_dir, args.variant)))
        return 0
    except (toolchain.Refusal, OSError, ValueError, zlib.error) as exc:
        reason = getattr(exc, "reason", "GAME_INPUT_PREPARATION_FAILED")
        print(json.dumps({"status": "REFUSED", "reason": reason, "detail": getattr(exc, "detail", str(exc))}),
              file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
