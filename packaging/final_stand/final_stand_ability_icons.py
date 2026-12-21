"""Supply missing Final Stand ability button artwork from the game archives."""
from __future__ import annotations

from collections.abc import Iterable

from tables.sga_index import ArchiveIndex
from ui.codec import toolchain


NECRON_WARGEAR = "ui/textures/necron/icon_wargear"
# These are the Final Stand ability icon directories missing all three states.
STATE_FOLDERS = (
    NECRON_WARGEAR,
    "ui/textures/necron/icon_squads",
    "ui/textures/orks/icon_squads",
    "ui/textures/orks/icon_wargear",
    "ui/textures/tyranids/icon_squads",
)
BUTTON_STATES = {
    "state_over.dds": "CAEC0C9E71F54C88D97D100B5F81297A55DF6EB3AEB8C85B2D31EE05A77ED6F3",
    "state_down.dds": "45FBEC62D3C1B0E8CDFCF39B648E58520A80FF27855690769219FCC13BB67D4B",
    "state_toggled_on.dds": "BAD02EF716B6C603A2A7CD93F784C7D79384CCDC9A629F5381E40AE757B318B6",
}


def read_ability_icons(archives: Iterable[ArchiveIndex]) -> tuple[dict, dict]:
    by_name = {index.path.name.lower(): index for index in archives}
    sources = (
        ("000_data.sga", "ui/textures/space_marines/icon_squads",
         {name: (name, digest) for name, digest in BUTTON_STATES.items()}, STATE_FOLDERS),
        ("005_data.sga", NECRON_WARGEAR,
         {"necron_nanoscarabs_03.dds": ("necron_scarabs_03.dds",
                                       "DB0C9B5AA3C1CAA13AF1CF9525BC16AAE3D0E6D4024DFA6C9D18700D6B4D002D")},
         (NECRON_WARGEAR,)),
    )
    icons, facts = {}, {}
    for archive_name, folder, files, destinations in sources:
        archive = by_name.get(archive_name)
        toolchain.require(archive is not None, "ABILITY_ICON_ARCHIVE_MISSING", archive_name)
        expected = {f"{folder}/{name}": spec for name, spec in files.items()}
        for member in archive.members(directory_prefix=folder):
            if member.path not in expected:
                continue
            name, digest = expected[member.path]
            payload = archive.read_member(member, (7184, digest))
            for destination in destinations:
                target = f"{destination}/{name}"
                toolchain.require(target not in icons, "ABILITY_ICON_DUPLICATE", target)
                icons[target] = payload
                facts[target] = {"path": target, "bytes": len(payload), "sha256": digest,
                                 "archive": str(archive.path), "member": member.path}
        for name, _ in files.values():
            for destination in destinations:
                target = f"{destination}/{name}"
                toolchain.require(target in icons, "ABILITY_ICON_MISSING", target)
    return icons, facts
