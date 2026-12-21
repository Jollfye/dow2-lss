"""Supply the native ranged decorator art requested by Final Stand's starter bolter."""
from __future__ import annotations

from collections import defaultdict
from pathlib import Path

from tables.sga_index import ArchiveIndex, read_index
from ui.codec import toolchain


ARCHIVE_PINS = {
    "000_data.sga": "3ACC01021DA695DDF95ECE1F4E0C2F945724FFBF76E667BE3267B191519C6332",
    "003_data.sga": "A2788C71679A45DB3959C0D3B900DC57747151CCCC8D067F59524B1DB0138893",
    "005_data.sga": "335B9C59D681466A336BD1BBB4BB83653B0EE935409FE2EEE37F6EAF49ABFCF0",
}
RANGED_DECORATOR = "hero_anti_infantry_ranged"
RELATIONS = {"ally", "self", "enemy"}


def read_ranged_decorators(archive_dir: Path) -> tuple[dict, dict, list[tuple[ArchiveIndex, dict]]]:
    directory = toolchain.checked_existing(archive_dir, "dir", "DECORATOR_ARCHIVE_DIR")
    basenames = {f"{RANGED_DECORATOR}_{relation}.dds": relation for relation in RELATIONS}
    folders = defaultdict(set)
    aliases = {}
    facts = {}
    archives = []
    for name, digest in ARCHIVE_PINS.items():
        fact = toolchain.hash_pinned(directory / name, digest, "DECORATOR_ARCHIVE")
        index = read_index(Path(fact["path"]), "DATA")
        toolchain.require(index.identity == fact.pop("identity"), "DECORATOR_ARCHIVE_CHANGED", name)
        archives.append((index, {**index.fact(), **fact}))
        for member in index.members(directory_prefix="ui/textures/", directory_suffix="/decorators"):
            folder, basename = member.path.rsplit("/", 1)
            relation = basenames.get(basename)
            if relation is None or folder.count("/") != 3:
                continue
            target = f"{folder}/{RANGED_DECORATOR}_1_{relation}.dds"
            toolchain.require(target not in aliases, "DECORATOR_ALIAS_DUPLICATE", target)
            payload = index.read_payload(member, 1024 * 1024)
            toolchain.require(payload.startswith(b"DDS "), "DECORATOR_DDS_FORMAT", member.path)
            aliases[target] = payload
            facts[target] = {"path": target, "bytes": len(payload), "sha256": toolchain.sha(payload),
                             "archive": str(index.path), "member": member.path}
            folders[folder].add(relation)
    toolchain.require(len(folders) == 8 and all(relations == RELATIONS for relations in folders.values()),
                      "DECORATOR_RELATIONS_INCOMPLETE", str(sorted(folders)))
    return aliases, dict(sorted(facts.items())), archives
