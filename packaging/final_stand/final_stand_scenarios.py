"""Read Final Stand arenas from the installed launcher's map cache."""
from __future__ import annotations

from io import BytesIO
import json
from pathlib import Path, PurePosixPath
from zipfile import BadZipFile, ZipFile

from game_input_profile import FINAL_STAND_LOCAL_ROUTES
from ui.codec import toolchain


MAP_FOLDER = "maps/laststand"
LOADING_FOLDER = "ui/textures/generic/fe/loading"
CINEMATICS_FOLDER = f"{MAP_FOLDER}/nis"
ATMOSPHERE_FOLDER = "maps/atmospheres"
PAK_SCENARIO = "survive02"
SCENARIO_FILES = (".info", ".layers", ".scar", ".scenario", ".scenariomarker", "_fe.dds", "_id.scar", "_map.dds")
SCENARIO_SAFE_LOOKUPS = (
    b"local function LssFsInstallScenarioSafeLookups()\r\n"
    b"    if _G.LssFsScenarioSafeLookupsInstalled then return end\r\n"
    b"    _G.LssFsScenarioSafeLookupsInstalled = true\r\n"
    b'    if type(Marker_FromName) == "function" then\r\n'
    b"        local stockMarker = Marker_FromName\r\n"
    b"        Marker_FromName = function(name, mtype)\r\n"
    b'            if type(Marker_Exists) ~= "function" or Marker_Exists(name, mtype) then\r\n'
    b"                return stockMarker(name, mtype)\r\n"
    b"            end\r\n"
    b'            for _, fallback in ipairs({"spawn_lord", "entry4", "playerStart"}) do\r\n'
    b'                local fbType = fallback == "playerStart" and "quest" or ""\r\n'
    b"                if Marker_Exists(fallback, fbType) then\r\n"
    b"                    return stockMarker(fallback, fbType)\r\n"
    b"                end\r\n"
    b"            end\r\n"
    b"            return stockMarker(name, mtype)\r\n"
    b"        end\r\n"
    b"    end\r\n"
    b'    if type(EGroup_FromName) == "function" and type(EGroup_CreateIfNotFound) == "function" then\r\n'
    b"        local stockEGroup = EGroup_FromName\r\n"
    b"        EGroup_FromName = function(name)\r\n"
    b'            if type(EGroup_Exists) ~= "function" or EGroup_Exists(name) then\r\n'
    b"                return stockEGroup(name)\r\n"
    b"            end\r\n"
    b"            return EGroup_CreateIfNotFound(name)\r\n"
    b"        end\r\n"
    b"    end\r\n"
    b"end\r\n"
    b"LssFsInstallScenarioSafeLookups()\r\n"
    b'if type(Scar_AddInit) == "function" then Scar_AddInit(LssFsInstallScenarioSafeLookups) end\r\n\r\n'
)


def read_scenario_assets(archive: ZipFile, scenario: str) -> dict[str, bytes]:
    files = [(MAP_FOLDER, suffix) for suffix in SCENARIO_FILES] + [(LOADING_FOLDER, ".dds")]
    if f"Data/{MAP_FOLDER}/{PAK_SCENARIO}_mm.dds" in archive.namelist():
        files.append((MAP_FOLDER, "_mm.dds"))
    assets = {f"{folder}/{scenario}{suffix}": archive.read(f"Data/{folder}/{PAK_SCENARIO}{suffix}")
              for folder, suffix in files}
    script_path = f"{MAP_FOLDER}/{scenario}.scar"
    script = assets[script_path]
    cinematics = {}
    for member in archive.infolist():
        path = PurePosixPath(member.filename)
        folder = path.parent.as_posix()
        if folder == f"Data/{CINEMATICS_FOLDER}" and path.suffix == ".nis":
            alias = f"{scenario}_{path.stem}"
            assets[f"{CINEMATICS_FOLDER}/{alias}.nis"] = archive.read(member)
            cinematics[f"laststand/nis/{path.stem.lower()}"] = f"LastStand/NIS/{alias}"
        elif folder == f"Data/{ATMOSPHERE_FOLDER}" and path.suffix == ".atmospherepreset":
            source = f"{ATMOSPHERE_FOLDER}/{path.name}".replace("/", "\\\\").encode("ascii")
            if source in script:
                target = f"{ATMOSPHERE_FOLDER}/lssfs_{path.name}"
                assets[target] = archive.read(member)
                script = script.replace(source, target.replace("/", "\\\\").encode("ascii"))
    if cinematics:
        entries = "".join(f"    [{json.dumps(source)}] = {json.dumps(alias)},\r\n"
                          for source, alias in cinematics.items())
        script = ("LssFsScenarioCinematics = {\r\n" + entries + "}\r\n\r\n").encode("ascii") + script
    script = SCENARIO_SAFE_LOOKUPS + script
    assets[script_path] = script
    return assets


def read_local_scenario_paks(pak_dir: Path) -> tuple[dict, dict, dict]:
    directory = toolchain.checked_existing(pak_dir, "dir", "FINAL_STAND_MAP_CACHE")
    assets = {}
    sources = {}
    for name, route in FINAL_STAND_LOCAL_ROUTES.items():
        pak = route.get("pak")
        if pak is None:
            continue
        payload, fact, identity = toolchain.read_pinned(
            directory / pak["file"], pak["bytes"], pak["sha256"], "FINAL_STAND_MAP_PAK", pak["bytes"]
        )
        try:
            with ZipFile(BytesIO(payload)) as archive:
                for path, data in read_scenario_assets(archive, route["scenario"]).items():
                    toolchain.require(path not in assets or assets[path] == data,
                                      "FINAL_STAND_SCENARIO_COLLISION", path)
                    assets[path] = data
        except (BadZipFile, KeyError) as exc:
            raise toolchain.Refusal("FINAL_STAND_MAP_PAK_CONTENT", name) from exc
        sources[name] = (fact, identity)
    specs = {path: {"path": path, "bytes": len(data), "sha256": toolchain.sha(data)} for path, data in assets.items()}
    return assets, specs, sources
