"""Prepare LSSFS launcher mount resources for a local Final Stand installation."""
from __future__ import annotations

import sys
from pathlib import Path

sys.dont_write_bytecode = True
_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))
import stage_helpers as native  # noqa: E402
from game_input_profile import (  # noqa: E402
    FINAL_STAND_ADDON_ARCHIVE,
    FINAL_STAND_DESCRIPTOR,
    FINAL_STAND_DIRECT_CONFIG,
    FINAL_STAND_INSTALL_FILES,
    FINAL_STAND_LOCAL_ADDON_ARCHIVE,
)
from generate_descriptor import transform_lssfs_direct  # noqa: E402
from ui.codec import toolchain  # noqa: E402

RUNTIME_PATH = "LSSFS/fsmods/LSSFS.dll"
ARCHIVE_PATH = "LSSFS/Archives/LSSFS.sga"
ADDON_ARCHIVE_PINS = (FINAL_STAND_LOCAL_ADDON_ARCHIVE, FINAL_STAND_ADDON_ARCHIVE)
CONFIG = "finalstand.config"
CONFIG_PATH = "LSSFS.config"
DESCRIPTOR_PATH = "LSSFS.module"


def localized_catalogs() -> dict[str, bytes]:
    return {path: data for _, path, data in native.locale_rows("lssfs")}


def pinned_file(path, pin, label):
    return toolchain.read_pinned(path, *pin, label, pin[0])[0]


def read_addon_archive(path: Path) -> bytes:
    limit = max(size for size, _ in ADDON_ARCHIVE_PINS)
    for size, digest in ADDON_ARCHIVE_PINS:
        try:
            return toolchain.read_pinned(path, size, digest, "LSSFS_ARCHIVE", limit)[0]
        except toolchain.Refusal as exc:
            if exc.reason != "LSSFS_ARCHIVE_IDENTITY_MISMATCH":
                raise
    raise toolchain.Refusal("LSSFS_ARCHIVE_IDENTITY_MISMATCH", str(path))


def read_mount_resources(game_root: Path, archive_path: Path) -> dict[str, bytes]:
    game = toolchain.checked_existing(game_root, "dir", "FS_GAME_ROOT")
    original = pinned_file(game / "finalstand.module", FINAL_STAND_DESCRIPTOR, "FS_DESCRIPTOR")
    config = pinned_file(game / CONFIG, FINAL_STAND_INSTALL_FILES[CONFIG], "FS_CONFIG")
    for relative, (size, digest) in FINAL_STAND_INSTALL_FILES.items():
        if relative == CONFIG:
            continue
        observed = toolchain.hash_pinned(game / relative, digest, "FS_INSTALL_INPUT")
        toolchain.require(observed["bytes"] == size, "FS_INSTALL_INPUT_SIZE", relative)

    archive = read_addon_archive(archive_path)
    descriptor = transform_lssfs_direct(original)
    config = config.replace(b"mod-folder: fsmods", b"mod-folder: LSSFS\\fsmods", 1)
    toolchain.require((len(config), toolchain.sha(config)) == FINAL_STAND_DIRECT_CONFIG,
                      "LSSFS_CONFIG_OUTPUT_PIN_MISMATCH")
    return {
        ARCHIVE_PATH: archive,
        CONFIG_PATH: config,
        **localized_catalogs(),
        DESCRIPTOR_PATH: descriptor,
    }
