#!/usr/bin/env python3
"""Checked filesystem, locale, native-image and identity helpers for packaging."""
from __future__ import annotations

import hashlib
import importlib.util
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(os.path.abspath(__file__)).parent.parent
OUT = ROOT / "out"
REPARSE = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
INSTALL_MANIFEST = ROOT / "src/launcher/install/install_manifest.h"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest().upper()


def info(data):
    return {"bytes": len(data), "sha256": sha(data)}


def path_under(path, root):
    try:
        return os.path.normcase(os.path.commonpath((str(path), str(root)))) == os.path.normcase(str(root))
    except ValueError:
        return False


def checked_path(raw, kind, missing=False, *, allow_hardlinks=False):
    require(not allow_hardlinks or (kind == "file" and not missing), "HARDLINK_POLICY_INVALID")
    original = Path(raw)
    require(".." not in original.parts, "PATH_PARENT_COMPONENT:" + str(raw))
    path = Path(os.path.abspath(original))
    require(not any(":" in part for part in path.parts[1:]), "PATH_ALTERNATE_STREAM:" + str(path))
    require(not any(ord(ch) < 32 for ch in str(path)), "PATH_CONTROL_CHARACTER")
    chain = list(reversed((path, *path.parents)))
    for index, item in enumerate(chain):
        try:
            st = item.lstat()
        except FileNotFoundError:
            require(missing and index == len(chain) - 1, "PATH_MISSING:" + str(item))
            return path
        require(not stat.S_ISLNK(st.st_mode) and not getattr(st, "st_file_attributes", 0) & REPARSE,
                "PATH_REPARSE_OR_SYMLINK:" + str(item))
        if index < len(chain) - 1 or kind == "dir":
            require(stat.S_ISDIR(st.st_mode), "PATH_NOT_DIRECTORY:" + str(item))
        else:
            require(stat.S_ISREG(st.st_mode) and
                    (st.st_nlink >= 1 if allow_hardlinks else st.st_nlink == 1),
                    "PATH_NOT_SINGLE_LINK_FILE:" + str(item))
    require(not missing, "OUTPUT_ALREADY_EXISTS:" + str(path))
    return path


def output_path(raw):
    checked_path(ROOT, "dir")
    checked_path(OUT, "dir")
    path = checked_path(raw, "file", missing=True)
    require(path_under(path, OUT) and os.path.normcase(str(path)) != os.path.normcase(str(OUT)),
            "OUTPUT_MUST_BE_UNDER_PUBLIC_OUT")
    return path


def read_file(path, *, allow_hardlinks=False):
    path = checked_path(path, "file", allow_hardlinks=allow_hardlinks)
    before = path.lstat()
    with path.open("rb") as stream:
        opened = os.fstat(stream.fileno())
        data = stream.read()
        after = os.fstat(stream.fileno())
    final = path.lstat()
    def signature(st):
        return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_nlink)
    require(signature(before) == signature(opened) == signature(after) == signature(final)
            and len(data) == before.st_size, "INPUT_CHANGED_DURING_READ:" + str(path))
    return data


def read_explicit_tool(path):
    """Read a caller-supplied CMake/objdump executable without following reparse points."""
    path = checked_path(path, "file", allow_hardlinks=True)
    before = path.lstat()
    data = read_file(path, allow_hardlinks=True)
    after = path.lstat()
    def identity(st):
        return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_nlink)
    require(identity(before) == identity(after), "NATIVE_TOOL_CHANGED_DURING_READ:" + str(path))
    return path, info(data), identity(before)


def module(path, name):
    checked_path(path, "file")
    spec = importlib.util.spec_from_file_location(name, path)
    require(spec is not None and spec.loader is not None, "PUBLIC_MODULE_LOAD_FAILED:" + str(path))
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


def pe32(data, name):
    require(len(data) >= 64 and data[:2] == b"MZ", "NATIVE_PE_INVALID:" + name)
    offset = struct.unpack_from("<I", data, 0x3c)[0]
    require(offset <= len(data) - 26 and data[offset:offset + 4] == b"PE\0\0" and
            struct.unpack_from("<H", data, offset + 4)[0] == 0x14c and
            struct.unpack_from("<H", data, offset + 24)[0] == 0x10b, "NATIVE_PE32_I386_REQUIRED:" + name)
    is_dll = bool(struct.unpack_from("<H", data, offset + 22)[0] & 0x2000)
    require(is_dll == name.endswith(".dll"), "NATIVE_PE_KIND_MISMATCH:" + name)


def recheck(path, expected):
    require(info(read_file(path)) == expected, "INPUT_CHANGED:" + str(path))


def write_new(path, data):
    with path.open("xb") as stream:
        stream.write(data)
    require(info(read_file(path)) == info(data), "OUTPUT_READBACK_MISMATCH:" + str(path))


def publish_snapshot(output, data):
    # On Windows os.rename refuses an existing destination, including a race.
    require(os.name == "nt", "SNAPSHOT_PUBLICATION_REQUIRES_WINDOWS")
    fd, name = tempfile.mkstemp(prefix=".lss-native-", suffix=".tmp", dir=output.parent)
    temporary = Path(name)
    original = None
    try:
        original = os.fstat(fd)
        with os.fdopen(fd, "wb") as stream:
            fd = None
            require(stream.write(data) == len(data), "SNAPSHOT_PARTIAL_WRITE")
            stream.flush()
            os.fsync(stream.fileno())
        require(read_file(temporary) == data, "SNAPSHOT_READBACK_MISMATCH")
        output_path(output)
        current = temporary.lstat()
        require((current.st_dev, current.st_ino) == (original.st_dev, original.st_ino),
                "SNAPSHOT_TEMP_CHANGED")
        os.rename(temporary, output)
    finally:
        if fd is not None:
            os.close(fd)
        if os.path.lexists(temporary):
            checked_path(temporary, "file")
            current = temporary.lstat()
            require(original is not None and (current.st_dev, current.st_ino) ==
                    (original.st_dev, original.st_ino), "SNAPSHOT_TEMP_CHANGED")
            temporary.unlink()


def run_tool(command):
    env = os.environ.copy()
    for key in ("TEMP", "TMP", "TMPDIR"):
        env[key] = str(OUT)
    options = {"stdout": subprocess.PIPE, "stderr": subprocess.PIPE, "timeout": 90, "check": False, "env": env}
    if os.name == "nt":
        options["creationflags"] = subprocess.CREATE_NO_WINDOW
    result = subprocess.run([str(x) for x in command], **options)
    require(result.returncode == 0, "NATIVE_VERIFICATION_FAILED:" + str(command[-1]) + ":" +
            result.stderr.decode("utf-8", errors="replace")[-800:])
    return result.stdout.decode("utf-8", errors="replace")


def current_ui_archive_ref():
    """Return the canonical UI archive size and SHA-256."""
    identity = module(ROOT / "packaging/movies/last_stand_ui_identity.py", "lss_current_last_stand_ui_identity")
    return {"bytes": identity.ARCHIVE_BYTES, "sha256": identity.ARCHIVE_SHA256}


def match_ref(raw, ref, name):
    require(info(raw) == {"bytes": ref.get("bytes"), "sha256": ref.get("sha256")},
            "ACCEPTED_NONNATIVE_HASH_MISMATCH:" + name)


def locale_rows(variant="lss"):
    require(variant in ("lss", "lssfs"), "LOCALE_VARIANT_UNKNOWN:" + str(variant))
    locale = module(ROOT / "scripts/lss_locale_catalogs.py", "lss_locale_catalogs")
    english, translations = locale.source_catalogs(variant)
    rows = []
    for index, (code, _, folder, _) in enumerate(locale.LANGUAGES):
        raw, missing = locale.catalog_bytes(code, english, translations, variant)
        if missing:
            ids = ",".join(map(str, missing))
            raise ValueError(f"LOCALE_MISSING_TRANSLATION:{code}:{ids}")
        rows.append((index, locale.catalog_path(variant, folder), raw))
    require(len(rows) == 10, "LOCALE_COUNT")
    manifest = read_file(INSTALL_MANIFEST).decode("utf-8")
    ucs_name = re.escape(f"{variant.upper()}.ucs")
    paths = re.findall(rf'^\s*"(GameAssets/Locale/[^"/\r\n]+/{ucs_name})",\r?$', manifest, re.MULTILINE)
    require([path for _, path, _ in rows] == paths, "LOCALE_ORDER")
    return rows


def runtime_identity(header, runtime):
    text = header.decode("utf-8")
    complete = re.findall(r"\bkRuntimeIdentityComplete\s*=\s*(\d+)u\s*;", text)
    hashes = re.findall(r'\bkRuntimeImageSha256\s*\[\s*\]\s*=\s*"([0-9A-F]{64})"\s*;', text)
    sizes = re.findall(r"\bkRuntimeImageSize\s*=\s*(\d+)u\s*;", text)
    require(complete == ["1"] and len(hashes) == len(sizes) == 1,
            "RUNTIME_IDENTITY_INCOMPLETE")
    size = int(sizes[0])
    require(0 < size < 0xffffffff and info(runtime) ==
            {"bytes": size, "sha256": hashes[0]}, "RUNTIME_IDENTITY_MISMATCH")
