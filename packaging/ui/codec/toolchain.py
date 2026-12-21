"""Pinned, local FFDec/JDK invocation for owned-input UI recipes.

The pins and in-memory Java preferences provider are the existing public scroll
packet's.  Neither the tools nor their generated files belong in source control.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import stat
import subprocess


PUBLIC = Path(os.path.abspath(__file__)).parents[3]
OUT = PUBLIC / "out"
SCROLL = PUBLIC / "scripts" / "ui_scroll_inputs"
TOOLPINS = SCROLL / "metadata" / "toolpins.json"
PREFS_SOURCE = SCROLL / "source" / "WorkspacePreferencesFactory.java"
PROBE_SOURCE = SCROLL / "source" / "PreferencesProbe.java"
TOOLPINS_SHA256 = "C82A4A2513B7975CC15A0042A30EB97EB1E8724DE0E0D7347EF916109F5D4886"
PREFS_SHA256 = "4232AEC57A29AF8CF100ABEB0F397F1AE92758773F267E457C6468D2C6C44FE4"
PROBE_SHA256 = "5602F5559F5A11CA2FAF8E3E151A2FB67AFB1DAD78B12EA7169E7DA92DB8DD3C"
REPARSE = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)


class Refusal(Exception):
    def __init__(self, reason: str, detail: str = ""):
        super().__init__(reason)
        self.reason = reason
        self.detail = detail


def require(condition: bool, reason: str, detail: str = "") -> None:
    if not condition:
        raise Refusal(reason, detail)


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def file_identity(info: os.stat_result) -> tuple[int, int, int, int, int]:
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_nlink)


def absolute_path(raw: str | Path, label: str) -> Path:
    text = str(raw)
    require(bool(text) and not any(ord(c) < 32 for c in text), label + "_INVALID_PATH")
    original = Path(text)
    require(".." not in original.parts, label + "_PARENT_COMPONENT")
    path = Path(os.path.abspath(original))
    require(not any(":" in part for part in path.parts[1:]), label + "_ALTERNATE_STREAM")
    return path


def checked_existing(raw: str | Path, kind: str, label: str) -> Path:
    """Refuse links/reparse points at the path and every existing ancestor."""
    path = absolute_path(raw, label)
    try:
        for item in reversed((path, *path.parents)):
            info = item.lstat()
            require(not stat.S_ISLNK(info.st_mode)
                    and not getattr(info, "st_file_attributes", 0) & REPARSE,
                    label + "_REPARSE_OR_SYMLINK", str(item))
            if item != path or kind == "dir":
                require(stat.S_ISDIR(info.st_mode), label + "_NOT_DIRECTORY", str(item))
            else:
                require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1,
                        label + "_NOT_SINGLE_LINK_FILE", str(item))
    except OSError as exc:
        raise Refusal(label + "_UNREADABLE", str(exc)) from exc
    return path


def read_pinned(raw: str | Path, expected_size: int | None, expected_sha: str,
                label: str, limit: int) -> tuple[bytes, dict, tuple]:
    path = checked_existing(raw, "file", label)
    try:
        before = path.lstat()
        require(before.st_size <= limit, label + "_TOO_LARGE")
        with path.open("rb") as stream:
            opened = os.fstat(stream.fileno())
            data = stream.read(limit + 1)
            after = os.fstat(stream.fileno())
        checked_existing(path, "file", label)
        final = path.lstat()
    except OSError as exc:
        raise Refusal(label + "_UNREADABLE", str(exc)) from exc
    require(file_identity(before) == file_identity(opened) == file_identity(after)
            == file_identity(final), label + "_CHANGED_DURING_READ")
    require(len(data) <= limit and len(data) == before.st_size, label + "_READ_LENGTH")
    require((expected_size is None or len(data) == expected_size) and sha(data) == expected_sha,
            label + "_IDENTITY_MISMATCH")
    return data, {"path": str(path), "bytes": len(data), "sha256": sha(data)}, file_identity(final)


def hash_pinned(raw: str | Path, expected_sha: str, label: str) -> dict:
    path = checked_existing(raw, "file", label)
    try:
        before = path.lstat()
        digest = hashlib.sha256()
        count = 0
        with path.open("rb") as stream:
            opened = os.fstat(stream.fileno())
            while True:
                block = stream.read(1024 * 1024)
                if not block:
                    break
                digest.update(block)
                count += len(block)
            after = os.fstat(stream.fileno())
        checked_existing(path, "file", label)
        final = path.lstat()
    except OSError as exc:
        raise Refusal(label + "_UNREADABLE", str(exc)) from exc
    require(file_identity(before) == file_identity(opened) == file_identity(after)
            == file_identity(final) and count == before.st_size,
            label + "_CHANGED_DURING_READ")
    actual = digest.hexdigest().upper()
    require(actual == expected_sha, label + "_IDENTITY_MISMATCH", str(path))
    return {"path": str(path), "bytes": count, "sha256": actual,
            "identity": file_identity(final)}


def preflight_output(raw: str | Path) -> Path:
    """Validate an unused direct child of public/out without writing anything."""
    checked_existing(PUBLIC, "dir", "PUBLIC_ROOT")
    output = absolute_path(raw, "OUTPUT")
    require(os.path.normcase(str(output.parent)) == os.path.normcase(str(OUT)),
            "OUTPUT_MUST_BE_DIRECT_CHILD_OF_PUBLIC_OUT")
    require(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}", output.name) is not None,
            "OUTPUT_NAME_INVALID")
    require(re.fullmatch(r"(?i)(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])", output.name) is None,
            "OUTPUT_NAME_RESERVED")
    if os.path.lexists(OUT):
        checked_existing(OUT, "dir", "OUTPUT_ROOT")
    require(not os.path.lexists(output), "OUTPUT_ALREADY_EXISTS")
    return output


def create_output(output: Path) -> Path:
    require(preflight_output(output) == output, "OUTPUT_CHANGED")
    if not os.path.lexists(OUT):
        try:
            OUT.mkdir()
        except OSError as exc:
            raise Refusal("OUTPUT_ROOT_CREATE_FAILED", str(exc)) from exc
    checked_existing(OUT, "dir", "OUTPUT_ROOT")
    try:
        output.mkdir()
    except OSError as exc:
        raise Refusal("OUTPUT_CREATE_FAILED", str(exc)) from exc
    return checked_existing(output, "dir", "OUTPUT")


def write_new(path: Path, data: bytes) -> None:
    checked_existing(path.parent, "dir", "WRITE_PARENT")
    require(not os.path.lexists(path), "OUTPUT_FILE_ALREADY_EXISTS", str(path))
    try:
        with path.open("xb") as stream:
            stream.write(data)
    except OSError as exc:
        raise Refusal("OUTPUT_WRITE_FAILED", str(exc)) from exc
    checked_existing(path, "file", "WRITTEN_FILE")


def make_directory(path: Path) -> None:
    checked_existing(path.parent, "dir", "DIRECTORY_PARENT")
    require(not os.path.lexists(path), "OUTPUT_DIRECTORY_ALREADY_EXISTS", str(path))
    try:
        path.mkdir()
    except OSError as exc:
        raise Refusal("OUTPUT_DIRECTORY_CREATE_FAILED", str(exc)) from exc
    checked_existing(path, "dir", "CREATED_DIRECTORY")


def _relative_child(root: Path, name: str) -> Path:
    rel = PurePosixPath(name)
    require(not rel.is_absolute() and ".." not in rel.parts and bool(rel.parts), "TOOL_PINS_BAD_PATH")
    return root.joinpath(*rel.parts)


def inspect_tools(ffdec_raw: str | Path, jdk_raw: str | Path, output: Path) -> dict:
    """Validate the scroll packet's selected FFDec/JDK pins before output creation."""
    ffdec = checked_existing(ffdec_raw, "dir", "FFDEC_DIR")
    jdk = checked_existing(jdk_raw, "dir", "JDK_DIR")
    for root in (ffdec, jdk):
        out_norm = os.path.normcase(str(output))
        root_norm = os.path.normcase(str(root))
        try:
            common = os.path.commonpath((out_norm, root_norm))
        except ValueError:  # Different Windows drives cannot overlap.
            common = None
        require(common not in (out_norm, root_norm), "OUTPUT_OVERLAPS_TOOL_DIRECTORY")
    metadata_bytes, metadata_fact, metadata_identity = read_pinned(
        TOOLPINS, None, TOOLPINS_SHA256, "TOOL_PINS", 100_000)
    try:
        pins = json.loads(metadata_bytes)
    except ValueError as exc:
        raise Refusal("TOOL_PINS_BAD_JSON", str(exc)) from exc
    require(isinstance(pins.get("ffdec_jars"), dict) and isinstance(pins.get("jdk_core"), dict)
            and isinstance(pins.get("ffdec_expected_absent"), list), "TOOL_PINS_BAD_SHAPE")
    for rel in pins["ffdec_expected_absent"]:
        missing = _relative_child(ffdec, rel)
        require(not os.path.lexists(missing), "FFDEC_UNEXPECTED_CLASSPATH_ENTRY", rel)
    records = [{**metadata_fact, "identity": metadata_identity}]
    for rel, expected in pins["ffdec_jars"].items():
        records.append(hash_pinned(_relative_child(ffdec, rel), expected, "FFDEC_" + rel))
    for rel, expected in pins["jdk_core"].items():
        records.append(hash_pinned(_relative_child(jdk, rel), expected, "JDK_" + rel))
    prefs = hash_pinned(PREFS_SOURCE, PREFS_SHA256, "PREFERENCES_SOURCE")
    probe = hash_pinned(PROBE_SOURCE, PROBE_SHA256, "PREFERENCES_PROBE")
    records.extend((prefs, probe))
    return {"ffdec": ffdec, "jdk": jdk, "records": records, "metadata": metadata_fact,
            "versions": {"ffdec": pins.get("ffdec_version"), "jdk": pins.get("jdk_version")},
            "absent": [_relative_child(ffdec, rel) for rel in pins["ffdec_expected_absent"]]}


def verify_tools_unchanged(tools: dict) -> None:
    for record in tools["records"]:
        path = checked_existing(record["path"], "file", "TOOL_AFTER")
        require(file_identity(path.lstat()) == record["identity"], "TOOL_CHANGED", str(path))
    for path in tools["absent"]:
        require(not os.path.lexists(path), "FFDEC_UNEXPECTED_CLASSPATH_ENTRY", str(path))


def _compile(tools: dict, output: Path, template: bytes, source: bytes | None,
             edit_exported=None, continuation=None):
    """Shared isolated runner for a supplied script or an exported-script edit."""
    require((source is None) != (edit_exported is None), "SCRIPT_SOURCE_MODE_INVALID")
    scratch = output / "scratch"
    make_directory(scratch)
    for name in ("tmp", "home", "appdata", "localappdata", "classes", "cwd", "logs", "source", "cache"):
        make_directory(scratch / name)
    scripts = scratch / "source" / "scripts"
    make_directory(scripts)
    frame = scripts / "frame_1"
    make_directory(frame)
    template_path = scratch / ("template.swf" if edit_exported else "template.gfx")
    compiled_path = scratch / ("compiled_import.swf" if edit_exported else "compiled_additive.gfx")
    write_new(template_path, template)
    if source is not None:
        write_new(frame / "DoAction.as", source)
    env = os.environ.copy()
    for key in ("JAVA_TOOL_OPTIONS", "JDK_JAVA_OPTIONS", "_JAVA_OPTIONS", "CLASSPATH"):
        env.pop(key, None)
    env.update({"TEMP": str(scratch / "tmp"), "TMP": str(scratch / "tmp"),
                "TMPDIR": str(scratch / "tmp"), "HOME": str(scratch / "home"),
                "USERPROFILE": str(scratch / "home"), "APPDATA": str(scratch / "appdata"),
                "LOCALAPPDATA": str(scratch / "localappdata"), "JNA_TMPDIR": str(scratch / "tmp"),
                "XDG_CACHE_HOME": str(scratch / "cache"), "XDG_CONFIG_HOME": str(scratch / "home"),
                "XDG_DATA_HOME": str(scratch / "home"), "JAVA_HOME": str(tools["jdk"])})
    commands = []

    def run(name: str, args: list) -> bytes:
        argv = [str(a) for a in args]
        commands.append({"name": name, "argv": argv, "cwd": str(scratch / "cwd")})
        try:
            proc = subprocess.run(argv, cwd=scratch / "cwd", env=env, stdin=subprocess.DEVNULL,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120,
                                  creationflags=NO_WINDOW, check=False)
        except subprocess.TimeoutExpired as exc:
            write_new(scratch / "logs" / (name + ".stdout"), exc.stdout or b"")
            write_new(scratch / "logs" / (name + ".stderr"), exc.stderr or b"")
            raise Refusal(name.upper() + "_TIMEOUT") from exc
        except OSError as exc:
            raise Refusal(name.upper() + "_START_FAILED", str(exc)) from exc
        write_new(scratch / "logs" / (name + ".stdout"), proc.stdout)
        write_new(scratch / "logs" / (name + ".stderr"), proc.stderr)
        require(proc.returncode == 0, name.upper() + "_EXIT", str(proc.returncode))
        return proc.stdout

    java = tools["jdk"] / "bin" / "java.exe"
    javac = tools["jdk"] / "bin" / "javac.exe"
    java_opts = ["-Djava.awt.headless=true", f'-XX:ErrorFile={scratch / "tmp" / "hs_err_pid%p.log"}',
                 f'-Djava.io.tmpdir={scratch / "tmp"}', f'-Duser.home={scratch / "home"}',
                 f'-Duser.dir={scratch / "cwd"}', f'-Djna.tmpdir={scratch / "tmp"}',
                 "-Djava.util.prefs.PreferencesFactory=WorkspacePreferencesFactory"]
    run("javac", [javac, "-J-Djava.awt.headless=true", f'-J-Djava.io.tmpdir={scratch / "tmp"}',
                  f'-J-Duser.home={scratch / "home"}',
                  f'-J-XX:ErrorFile={scratch / "tmp" / "javac_hs_err_pid%p.log"}',
                  "-d", scratch / "classes", PREFS_SOURCE, PROBE_SOURCE])
    probe = run("preferences_probe", [java, *java_opts, "-cp", scratch / "classes", "PreferencesProbe"])
    require(b"MEMORY_PREFERENCES_CONFIRMED WorkspacePreferencesFactory$MemoryNode" in probe,
            "MEMORY_PREFERENCES_NOT_ACTIVE")
    classpath = str(scratch / "classes") + os.pathsep + str(tools["ffdec"] / "ffdec-cli.jar")
    edit_facts = None
    if edit_exported is not None:
        export = scratch / "export"
        make_directory(export)
        run("ffdec_export", [java, *java_opts, "-cp", classpath,
                            "com.jpexs.decompiler.flash.cli.CommandlineInterface", "-export", "script",
                            export, template_path])
        exported = checked_existing(export / "scripts" / "frame_1" / "DoAction.as", "file", "EXPORTED_SCRIPT")
        try:
            before = exported.lstat()
            require(before.st_size <= 1_000_000, "EXPORTED_SCRIPT_TOO_LARGE")
            with exported.open("rb") as stream:
                opened = os.fstat(stream.fileno())
                raw_source = stream.read(1_000_001)
                after = os.fstat(stream.fileno())
            checked_existing(exported, "file", "EXPORTED_SCRIPT")
            final = exported.lstat()
            require(file_identity(before) == file_identity(opened) == file_identity(after)
                    == file_identity(final) and len(raw_source) == before.st_size,
                    "EXPORTED_SCRIPT_CHANGED_DURING_READ")
        except OSError as exc:
            raise Refusal("EXPORTED_SCRIPT_UNREADABLE", str(exc)) from exc
        edited, edit_facts = edit_exported(raw_source)
        require(isinstance(edited, bytes) and len(edited) <= 1_000_000,
                "EDITED_SCRIPT_INVALID")
        write_new(frame / "DoAction.as", edited)
    run("ffdec_import", [java, *java_opts, "-cp", classpath,
                         "com.jpexs.decompiler.flash.cli.CommandlineInterface", "-importScript",
                         template_path, compiled_path, scripts])
    compiled = checked_existing(compiled_path, "file", "FFDEC_OUTPUT")
    try:
        before = compiled.lstat()
        require(before.st_size <= 1_000_000, "FFDEC_OUTPUT_TOO_LARGE")
        with compiled.open("rb") as stream:
            opened = os.fstat(stream.fileno())
            raw = stream.read(1_000_001)
            after = os.fstat(stream.fileno())
        checked_existing(compiled, "file", "FFDEC_OUTPUT")
        final = compiled.lstat()
        require(file_identity(before) == file_identity(opened) == file_identity(after)
                == file_identity(final) and len(raw) == before.st_size,
                "FFDEC_OUTPUT_CHANGED_DURING_READ")
    except OSError as exc:
        raise Refusal("FFDEC_OUTPUT_UNREADABLE", str(exc)) from exc
    additional = None
    if continuation is not None:
        xml_used = False

        def xml_roundtrip(donor_swf: bytes, transform):
            """Run one bounded XML conversion through this existing isolated runner."""
            nonlocal xml_used
            require(not xml_used, "XML_ROUNDTRIP_ALREADY_USED")
            xml_used = True
            require(isinstance(donor_swf, bytes) and 8 <= len(donor_swf) <= 1_000_000
                    and donor_swf[:3] == b"FWS" and int.from_bytes(donor_swf[4:8], "little") == len(donor_swf),
                    "XML_DONOR_INVALID")

            def read_generated(raw_path: Path, limit: int, label: str) -> bytes:
                path = checked_existing(raw_path, "file", label)
                try:
                    before = path.lstat()
                    require(before.st_size <= limit, label + "_TOO_LARGE")
                    with path.open("rb") as stream:
                        opened = os.fstat(stream.fileno())
                        result = stream.read(limit + 1)
                        after = os.fstat(stream.fileno())
                    checked_existing(path, "file", label)
                    final = path.lstat()
                    require(file_identity(before) == file_identity(opened) == file_identity(after)
                            == file_identity(final) and len(result) == before.st_size,
                            label + "_CHANGED_DURING_READ")
                    return result
                except OSError as exc:
                    raise Refusal(label + "_UNREADABLE", str(exc)) from exc

            folder = scratch / "xml"
            make_directory(folder)
            donor_path = folder / "donor.swf"
            original_xml = folder / "original.xml"
            changed_xml = folder / "changed.xml"
            remapped_swf = folder / "remapped.swf"
            write_new(donor_path, donor_swf)
            cli = [java, *java_opts, "-cp", classpath, "com.jpexs.decompiler.flash.cli.CommandlineInterface"]
            run("ffdec_swf2xml", [*cli, "-swf2xml", donor_path, original_xml])
            source_xml = read_generated(original_xml, 64_000_000, "FFDEC_XML")
            edited, edit_info = transform(source_xml)
            require(isinstance(edited, bytes) and len(edited) <= 64_000_000, "FFDEC_XML_EDIT_INVALID")
            write_new(changed_xml, edited)
            run("ffdec_xml2swf", [*cli, "-xml2swf", changed_xml, remapped_swf])
            result = read_generated(remapped_swf, 1_000_000, "FFDEC_XML_OUTPUT")
            return result, edit_info

        additional = continuation(raw, xml_roundtrip)
    verify_tools_unchanged(tools)
    facts = {"commands": commands, "logs": str(scratch / "logs"),
             "memory_preferences_confirmed": True, "compiled_bytes": len(raw),
             "compiled_sha256": sha(raw)}
    if edit_exported is not None:
        facts["exported_script_edit"] = edit_facts
    if continuation is not None:
        return raw, facts, additional
    return raw, facts


def compile_additive(tools: dict, output: Path, template: bytes, source: bytes) -> tuple[bytes, dict]:
    """Invoke pinned javac and FFDec headlessly with all writable paths under output."""
    return _compile(tools, output, template, source)


def compile_additive_then(tools: dict, output: Path, template: bytes, source: bytes, continuation):
    """Run an optional single XML roundtrip after additive compilation using the same runner."""
    return _compile(tools, output, template, source, None, continuation)


def compile_export_import(tools: dict, output: Path, template: bytes, edit_exported) -> tuple[bytes, dict]:
    """Export root AS2 locally, apply the caller's guarded edit, then import it."""
    return _compile(tools, output, template, None, edit_exported)


def compile_export_import_then(tools: dict, output: Path, template: bytes, edit_exported, continuation):
    """Run an optional single XML roundtrip after import using the same isolated JVM runner."""
    return _compile(tools, output, template, None, edit_exported, continuation)
