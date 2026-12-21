"""Prepare embedded resources and build the one-executable launcher archive."""

import argparse
import io
import json
import tempfile
import zipfile
from pathlib import Path

import stage_helpers as native
from final_stand.final_stand_package import RUNTIME_PATH, read_mount_resources
from generate_descriptor import transform_lss


def retribution_resources(game: Path, archive: Path) -> dict[str, bytes]:
    ui_archive = native.read_file(native.checked_path(archive, "file"))
    native.match_ref(ui_archive, native.current_ui_archive_ref(), "LSS/Archives/LSS.sga")
    descriptor = native.read_file(native.checked_path(game / "DOW2.module", "file"))
    return {
        **{path: data for _, path, data in native.locale_rows()},
        "LSS/Archives/LSS.sga": ui_archive,
        "LSS.module": transform_lss(descriptor),
    }


def write_resources(args) -> dict:
    output = native.output_path(args.output)
    game = native.checked_path(args.game_root, "dir")
    runtime = native.read_file(native.checked_path(args.runtime, "file"))
    identity = native.read_file(native.checked_path(args.identity, "file"))
    native.pe32(runtime, args.runtime.name)
    native.runtime_identity(identity, runtime)
    if args.variant == "lss":
        files = retribution_resources(game, args.archive)
        files["LSS/LSS.dll"] = runtime
    else:
        files = read_mount_resources(game, args.archive)
        files[RUNTIME_PATH] = runtime

    with tempfile.TemporaryDirectory(prefix=".last-stand-launcher-", dir=output.parent) as directory:
        staged = Path(directory) / "resources"
        payload = staged / "payload"
        payload.mkdir(parents=True)
        rc = []
        rows = []
        pins = {}
        for resource_id, (name, data) in enumerate(sorted(files.items()), start=101):
            identity = native.info(data)
            owned_path = f"payload/{resource_id}.bin"
            native.write_new(staged / owned_path, data)
            rc.append(f'{resource_id} RCDATA "{owned_path}"')
            rows.append(f'    {{"{name}", {resource_id}u, {identity["bytes"]}u, "{identity["sha256"]}"}},')
            pins[name] = {"resource_id": resource_id, **identity}
        header = [
            "#ifndef LSS_LAUNCHER_RESOURCES_H", "#define LSS_LAUNCHER_RESOURCES_H", "",
            '#include "embedded_package.h"', "", "namespace lss_launcher_resources {",
            "constexpr lss_package_install::EmbeddedPackageFile kFiles[] = {", *rows,
            "};", "} // namespace lss_launcher_resources", "#endif", "",
        ]
        native.write_new(staged / "launcher_package.rc", ("\n".join(rc) + "\n").encode("ascii"))
        native.write_new(staged / "launcher_resources.h", "\n".join(header).encode("ascii"))
        native.output_path(output)
        staged.rename(output)
    return {"status": "LAUNCHER_RESOURCES_PREPARED", "variant": args.variant,
            "output": str(output), "files": pins}


def write_archive(args) -> dict:
    output = native.output_path(args.output)
    name = "LssLauncher.exe" if args.variant == "lss" else "LssFsLauncher.exe"
    launcher = native.checked_path(args.launcher, "file")
    if launcher.name != name or output.suffix.lower() != ".zip":
        raise ValueError(f"Expected {name} and a ZIP output for {args.variant}.")
    raw = native.read_file(launcher)
    native.pe32(raw, name)
    with io.BytesIO() as package:
        with zipfile.ZipFile(package, "w") as archive:
            archive.writestr(zipfile.ZipInfo(name), raw, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        native.write_new(output, package.getvalue())
    return {"status": "LAUNCHER_ARCHIVE_READY", "variant": args.variant, "output": str(output),
            "entries": {name: native.info(raw)}}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare = commands.add_parser("prepare", help="Generate the resources for the native launcher")
    archive = commands.add_parser("archive", help="Pack a verified native launcher into its ZIP")
    for command in (prepare, archive):
        command.add_argument("--variant", choices=("lss", "lssfs"), required=True)
    for path in ("game-root", "archive", "runtime", "identity", "output"):
        prepare.add_argument(f"--{path}", type=Path, required=True)
    archive.add_argument("--launcher", type=Path, required=True)
    archive.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(write_resources(args) if args.command == "prepare" else write_archive(args)))


if __name__ == "__main__":
    main()
