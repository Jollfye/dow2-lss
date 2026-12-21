"""Resolve squad debrief art and prepare the two distinct Final Stand portraits."""

import json
import struct

from tables import retribution_attributes as attrib
from tables.sga_index import read_index
from ui.codec import toolchain


# These FS squads share the Marine squad icon. Their own art is in the FS hero roster.
CUSTOM_PORTRAITS = {
    "sbps/core/race_marine/survive/finalstand_sister_hero":
        ("sister", "E4C586F594B196E74C868C3E90E23B3C8075256F56C10C0176E5B78A792F7FD0"),
    "sbps/core/race_imperial_guard/survive/finalstand_magos_hero":
        ("magos", "2DDF90D5C355C1F7F14FD07D60697A0F756403A9333BD3D025E3B8E944146459"),
}


def custom_portrait(name):
    return f"lssfs/portraits/{name}"


def debrief_portrait_header(heroes, read_record):
    def text(document, table, field):
        return document.text(document.field(table, field, attrib.STRING).value)

    portraits = []
    for hero in heroes:
        squad = read_record(hero["blueprint"])
        ui = squad.field(0, "squad_ui_ext", attrib.TABLE).value
        icon = text(squad, ui, "icon_name")
        special = CUSTOM_PORTRAITS.get(hero["blueprint"])
        if special:
            name, _ = special
            toolchain.require(icon == "sm_tactical_marine" and
                              hero["portrait_image"] == f"generic/fe/game_setup/heroes/hero_s_{name}",
                              "FS_DEBRIEF_HERO_DONOR", hero["blueprint"])
            portrait = custom_portrait(name)
        else:
            loadout = squad.field(0, "squad_loadout_ext", attrib.TABLE).value
            units = squad.field(loadout, "unit_list", attrib.TABLE).value
            unit = squad.field(units, "squad_loadout_unit_entry", attrib.TABLE).value
            entity = read_record(text(squad, unit, "type"))
            race_type = entity.field(0, "type_ext", attrib.TABLE).value
            race = text(entity, race_type, "race").replace("\\", "/").split("/")
            toolchain.require(len(race) == 2 and race[0] == "racebps" and race[1] and icon,
                              "FS_DEBRIEF_SQUAD_PORTRAIT", hero["blueprint"])
            portrait = f"{race[1]}/portraits/{icon}"
        portraits.append(portrait)
    return ("constexpr const char* kDebriefPortraits[] = {\n" +
            "".join(f"    {json.dumps(path)},\n" for path in portraits) + "};\n").encode("ascii")


def read_custom_portraits(archive_path):
    archive = read_index(archive_path, "DATA")
    folder = "ui/textures/generic/fe/game_setup/heroes"
    members = {entry.path: entry for entry in archive.members(directory_prefix=folder)}
    images, facts = {}, {}
    for name, source_hash in CUSTOM_PORTRAITS.values():
        donor = f"{folder}/hero_s_{name}.dds"
        toolchain.require(donor in members, "FS_DEBRIEF_PORTRAIT_MISSING", donor)
        data = archive.read_member(members[donor], (53936, source_hash))
        # A DXT5 block contains sixteen original texels. Center the crop on a
        # block boundary to preserve every retained colour and alpha value.
        block_bytes = 16
        source_width, target_width, target_height = 228, 184, 208
        left_blocks, top_blocks = 5, 3
        source_stride = source_width // 4 * block_bytes
        target_stride = target_width // 4 * block_bytes
        toolchain.require(data[:4] == b"DDS " and data[84:88] == b"DXT5" and
                          struct.unpack_from("<5I", data, 12) == (236, source_width, 53808, 0, 1),
                          "FS_DEBRIEF_DDS_FORMAT", donor)
        cropped = bytearray(data[:128])
        struct.pack_into("<3I", cropped, 12, target_height, target_width, target_height // 4 * target_stride)
        for row in range(target_height // 4):
            start = 128 + (top_blocks + row) * source_stride + left_blocks * block_bytes
            cropped.extend(data[start:start + target_stride])
        target = f"ui/textures/{custom_portrait(name)}.dds"
        images[target] = bytes(cropped)
        facts[target] = {"path": target, "bytes": len(cropped), "sha256": toolchain.sha(cropped),
                         "archive": str(archive.path), "member": donor, "source_sha256": source_hash}
    archive.current()
    return images, facts, archive
