"""Patch the awakened Nightbringer idle sound and package Final Stand summon HUD textures.

Squad icon_name overrides for these four summons are applied in memory at runtime by
LSSFS.dll (final_stand_summon_portraits.cpp) AFTER PropertyBagGroupManager::LoadAll()
finalizes the stock Final Stand 0.81 attribute CRC, keeping zero .rbf overrides in
LSSFS.sga for 100% byte-exact dataCRC and GetSyncToken parity.
"""
from __future__ import annotations

import hashlib
import struct

from tables.sga_index import read_index
from ui.codec import toolchain

FACE = "ui/textures/necron/icon_abilities/attack/necron_nightbringer.dds"
FACE_PIN = (7184, "B379427ACF3E4556D5C605EDE50B4B52A985B6006F44B9E6D94921C17C95B9ED")
AWAKENED_MOTION = "art/race_necron/troops/nightbringer/nightbringer.motiontree"
AWAKENED_MOTION_PIN = (12000, "AEC8AB217D88F05A4C11C39C7BABBAF55C142911ABF8BE65E9F1A4011B675E77")
STOCK_MOTION = "art/race_necron/troops/night_bringer/night_bringer.motiontree"
STOCK_MOTION_PIN = (20361, "C4E9B8310AD8F8D2BF8D4608E29B12DB0459BDEA1AE82031F2A6EFEC02997B7B")
ICON = "fs_nightbringer"

# Squad blueprint, original HUD icon, actual race, native squad art, and donor face pin.
# Blueprint/original_icon mirror LSSFS.dll's runtime SquadUIExt::icon_name override table;
# packaging emits DATA-only textures and zero ATTRIB .rbf overrides.
PROTECTOR_PORTRAITS = (
    ("core/race_tau/kroot_protector", "eld_banshee", "tau", "tau_kroot",
     (9936, "736087BE7F2C34E8A7358B491F92F90E583B3D90577908976F1A5AFD13104434")),
    ("core/race_necron/survive/immortals", "necron_flayedone", "necron", "necron_immortal",
     (7184, "2FCD822A83444B2ACD5EE519698F78C4B3C73EDCD0EA597B4EDAAEFB075E390B")),
    ("core/race_necron/survive/warriors", "necron_flayedone", "necron", "necron_warrior",
     (9936, "43B83574DE34906EDED3C55D119E57CC47C1CE710610A9345B30591C4F2E1CC3")),
)


def _blocks(data: bytes):
    at = 0
    while at < len(data):
        length, namesize = struct.unpack_from("<II", data, at + 12)
        end = at + 28 + namesize + length
        if end > len(data) or data[at:at + 4] not in (b"DATA", b"FOLD"):
            raise ValueError("Invalid Relic chunk boundary")
        yield data[at:end]
        at = end


def _label(block: bytes) -> bytes:
    return block[28:28 + struct.unpack_from("<I", block, 16)[0]].rstrip(b"\0")


def _content(block: bytes) -> bytes:
    return block[28 + struct.unpack_from("<I", block, 16)[0]:]


def _child(block: bytes, tag: bytes, name: bytes | None = None) -> bytes:
    found, = (b for b in _blocks(_content(block)) if b[:8] == tag and (name is None or _label(b) == name))
    return found


def _build(block: bytes, body: bytes) -> bytes:
    rawname = block[28:len(block) - len(_content(block))]
    return block[:12] + struct.pack("<II", len(body), len(rawname)) + block[20:28] + rawname + body


def _replace_once(data: bytes, old: bytes, new: bytes) -> bytes:
    if data.count(old) != 1:
        raise ValueError("Unexpected animation data layout")
    return data.replace(old, new)


def idle_audio(awakened: bytes, stock: bytes) -> bytes:
    """Restore stock's `sfx_idle` action inside Final Stand's awakened motiontree."""
    for data, pin in ((awakened, AWAKENED_MOTION_PIN), (stock, STOCK_MOTION_PIN)):
        if (len(data), hashlib.sha256(data).hexdigest().upper()) != pin:
            raise ValueError("Unexpected Nightbringer motiontree")
    model, = _blocks(awakened[36:])
    stock_model, = _blocks(stock[36:])
    if model[:8] != b"FOLDMODL" or stock_model[:8] != b"FOLDMODL":
        raise ValueError("Expected FOLDMODL root chunk")
    stock_idle = _child(_child(stock_model, b"FOLDACTC"), b"DATAACTN", b"sfx_idle")
    actions = _child(model, b"FOLDACTC")
    old_idle = _child(actions, b"DATAACTN", b"sfx_idle")
    new_actions = _build(actions, _replace_once(_content(actions), old_idle, stock_idle))
    return awakened[:36] + _build(model, _replace_once(_content(model), actions, new_actions))


def _child_tab(face: bytes) -> bytes:
    """Center-crop the native 84×84 DXT5 base level without recompressing it."""
    if face[:4] != b"DDS " or face[84:88] != b"DXT5" or struct.unpack_from("<3I", face, 12) != (84, 84, 7056):
        raise ValueError("Expected an 84×84 DXT5 squad icon")
    tab = bytearray(face[:128])
    # Use the native single-level tab format, including for sources with mipmaps.
    struct.pack_into("<6I", tab, 8, 0x81007, 60, 60, 3600, 0, 0)
    struct.pack_into("<I", tab, 108, 0x1000)
    for row in range(3, 18):
        start = 128 + (row * 21 + 3) * 16
        tab.extend(face[start:start + 15 * 16])
    return bytes(tab)


def minion_images(face: bytes) -> dict[str, bytes]:
    if (len(face), hashlib.sha256(face).hexdigest().upper()) != FACE_PIN:
        raise ValueError("Unexpected Nightbringer ability artwork")
    return {f"ui/textures/necron/{folder}/{ICON}.dds": texture for folder, texture in (
        ("squad_tabs", _child_tab(face)), ("icon_squads", face), ("portraits", face))}


def read_summon_assets(archives, fs_data):
    stock = next((index for index in archives if index.path.name.lower() == "005_data.sga"), None)
    toolchain.require(stock is not None, "NIGHTBRINGER_STOCK_ARCHIVE_MISSING")
    necron_archive = read_index(fs_data.path.parent / "race_necron.sga", "DATA")

    def member(index, path, pin):
        matches = [entry for entry in index.members(directory_prefix=path.rpartition("/")[0]) if entry.path == path]
        toolchain.require(len(matches) == 1, "NIGHTBRINGER_MEMBER_MISSING", path)
        return index.read_member(matches[0], pin)

    assets = minion_images(member(stock, FACE, FACE_PIN))
    assets[AWAKENED_MOTION] = idle_audio(
        member(necron_archive, AWAKENED_MOTION, AWAKENED_MOTION_PIN),
        member(stock, STOCK_MOTION, STOCK_MOTION_PIN),
    )
    for _blueprint, _original_icon, race, icon, face_pin in PROTECTOR_PORTRAITS:
        folder = f"ui/textures/{race}"
        # icon_squads already contains the full-size artwork in the mounted FS archive.
        face = member(fs_data, f"{folder}/icon_squads/{icon}.dds", face_pin)
        assets[f"{folder}/squad_tabs/{icon}.dds"] = _child_tab(face)
        assets[f"{folder}/portraits/{icon}.dds"] = face
    specs = {path: {"path": path, "bytes": len(data), "sha256": toolchain.sha(data),
                    "toc": "DATA"} for path, data in assets.items()}
    return assets, specs, (necron_archive,)
