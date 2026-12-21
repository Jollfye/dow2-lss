#!/usr/bin/env python3
"""Exercise the pinned companion-art generator without compiling a game DLL.

Requires caller-supplied wargear art and cell JSONL tables produced by
`packaging/tables/companion_art_from_game.py` and `packaging/tables/cell_table.py`.
Temporary build fixtures stay inside an auto-cleaned directory under `public/out/`.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import _common as common  # noqa: E402

PUBLIC = common.PUBLIC
GENERATOR = PUBLIC / "cmake" / "GenerateUnifiedResources.cmake"
INCLUDE = "companion_expected_art_by_ordinal.inc"


def invoke(cmake: str, root: Path, output: Path, art: Path, cell: Path) -> subprocess.CompletedProcess:
    root.mkdir(parents=True, exist_ok=True)
    args = [
        cmake,
        f"-DLSS_RESOURCE_ART_INPUT={art}",
        f"-DLSS_RESOURCE_CELL_INPUT={cell}",
        f"-DLSS_RESOURCE_BUILD_ROOT={root}",
        f"-DLSS_RESOURCE_OUTPUT_DIR={output}",
        "-P",
        str(GENERATOR),
    ]
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0) if os.name == "nt" else 0
    return subprocess.run(args, capture_output=True, text=True, creationflags=flags, check=False)


def run(art: Path, cell: Path) -> None:
    cmake = shutil.which("cmake")
    common.require(bool(cmake), "cmake is required")
    assert cmake is not None
    art, cell = art.resolve(strict=True), cell.resolve(strict=True)
    art_bytes, cell_bytes = art.read_bytes(), cell.read_bytes()
    lines = art_bytes.decode("utf-8").splitlines()
    rows = [json.loads(line) for line in lines[1:]]
    common.require(len(rows) == 272 and all(row["ordinal"] == i for i, row in enumerate(rows)), "fixture ordinal range")

    out_root = common.ensure_out()
    with tempfile.TemporaryDirectory(prefix="companion-art-gen-", dir=out_root) as run_dir:
        scratch = Path(run_dir)
        root = scratch / "good-build"
        out = root / "generated" / "unified-resources"
        good = invoke(cmake, root, out, art, cell)
        common.require(good.returncode == 0, "valid generation: " + good.stdout + good.stderr)
        common.require((out / "companion_art.bin").read_bytes() == art_bytes, "art snapshot bytes")
        common.require((out / "companion_cell.bin").read_bytes() == cell_bytes, "cell snapshot bytes")
        header = (out / INCLUDE).read_text(encoding="ascii").splitlines()
        common.require(
            len(header) == 275
            and header[1] == "const char* const kNativeAiGearExpectedArtByOrdinal[272] = {"
            and header[-1] == "};",
            "generated view shape",
        )
        parsed = [re.fullmatch(r'    "(DATA:UI/[A-Za-z0-9_./ -]+)",', line) for line in header[2:-1]]
        common.require(all(parsed), "generated literal shape")
        values = [match.group(1) for match in parsed if match is not None]
        common.require(values == [row["art"] for row in rows], "all ordinal/art bytes")
        common.require(
            values[0] == "DATA:UI/textures/eldar/icon_wargear/farseer_armor"
            and values[91] == "DATA:UI/textures/space_marines/icon_wargear/sm_arm_power_armour_r_rare"
            and values[246] == "DATA:UI/textures/necron/icon_wargear/Nightmare Shroud_02"
            and values[271] == "DATA:UI/textures/space_marines/icon_wargear/eliteoken",
            "independent measured examples",
        )
        rc = (out / "companion_tables.rc").read_text(encoding="utf-8")
        common.require(
            "LSS_COMPANION_ART_TABLE_V1 RCDATA " in rc
            and "LSS_COMPANION_CELL_TABLE_V1 RCDATA " in rc
            and "companion_art.bin" in rc
            and "companion_cell.bin" in rc,
            "resource bindings",
        )

        bad_art = scratch / "bad-art.jsonl"
        changed_art = art_bytes.replace(b"farseer_armor", b"farseer_armox", 1)
        common.require(changed_art != art_bytes and len(changed_art) == len(art_bytes), "art mutation")
        bad_art.write_bytes(changed_art)
        bad_out = scratch / "bad-art-build" / "generated"
        refused = invoke(cmake, scratch / "bad-art-build", bad_out, bad_art, cell)
        common.require(
            refused.returncode != 0
            and "LSS_RESOURCE_HASH_MISMATCH: art" in (refused.stdout + refused.stderr)
            and not (bad_out / INCLUDE).exists(),
            "changed art must fail its full-file pin before header output",
        )

        bad_cell = scratch / "bad-cell.jsonl"
        bad_cell.write_bytes(bytes([cell_bytes[0] ^ 1]) + cell_bytes[1:])
        bad_out = scratch / "bad-cell-build" / "generated"
        refused = invoke(cmake, scratch / "bad-cell-build", bad_out, art, bad_cell)
        common.require(
            refused.returncode != 0
            and "LSS_RESOURCE_HASH_MISMATCH: cell" in (refused.stdout + refused.stderr)
            and not (bad_out / INCLUDE).exists(),
            "changed cell must fail its full-file pin before header output",
        )

        outside = scratch / "outside-build"
        refused = invoke(cmake, scratch / "bounded-build", outside, art, cell)
        common.require(
            refused.returncode != 0
            and "LSS_RESOURCE_OUTPUT_OUTSIDE_BUILD_TREE" in (refused.stdout + refused.stderr)
            and not outside.exists(),
            "output outside selected build tree must be refused",
        )
    print("companion art generation: valid 272-row view, independent examples and 3 refusals PASS")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--art", type=Path, required=True)
    parser.add_argument("--cell", type=Path, required=True)
    args = parser.parse_args(argv)
    run(args.art, args.cell)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
