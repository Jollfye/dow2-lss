"""Derive a Last Stand mod descriptor from a caller-owned game module."""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from game_input_profile import (  # noqa: E402
    DESCRIPTOR,
    FINAL_STAND_DIRECT_DESCRIPTOR,
)
from game_input_profile import (  # noqa: E402
    FINAL_STAND_DESCRIPTOR as FINAL_STAND_DESCRIPTOR_PIN,
)

INPUT_SIZE, INPUT_SHA256 = DESCRIPTOR
OUTPUT_SIZE = 7619
OUTPUT_SHA256 = "472FDA63A41EF29128DFA546BF2BA8293174EB4B007CC46151BFDD308AE3A786"
LSS_OUTPUT_SIZE = 7623
LSS_OUTPUT_SHA256 = "F1231F245C933E49321EED7C322B85BC06F816EAE2354E5F1FE5BB4248E0B832"

LSS_GLOBAL_EDITS = (
    (b"Name = DOW2", b"Name = LSS"),
    (b"UIName = $1081", b"UIName = Last Stand Solo"),
    (b"Description = Dawn of War 2", b"Description = Last Stand Solo"),
    (b"ModFolder = GameAssets", b"ModFolder = LSS"),
)

LSSFS_GLOBAL_EDITS = (
    (b"Name = finalstand", b"Name = LSSFS"),
    (b"UIName = Final Stand", b"UIName = Last Stand Solo for Final Stand"),
    ((b"Description = A sizeable and sustainable update to the last stand mode, "
      b"unifying and expanding the last stand's mod landscape."), b"Description = Last Stand Solo for Final Stand"),
    (b"ModFolder = finalstand", b"ModFolder = LSSFS"),
)


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def prepend_section_entry(data, entry_kind, value, original_count, *, section_name=b"data"):
    section_header = rb"(?ms)^\[" + re.escape(section_name) + rb":common\]\r?\n"
    sections = list(re.finditer(section_header + rb".*?(?=^\[[^\r\n]+\]\r?\n|\Z)", data))
    require(len(sections) == 1, "DESCRIPTOR_SECTION_MISMATCH")
    section = sections[0]
    pattern = rb"(?m)^" + re.escape(entry_kind) + rb"\.(\d{2}) = ([^\r\n]+)(\r?)$"
    entries = list(re.finditer(pattern, section.group()))
    require([int(m.group(1)) for m in entries] == list(range(1, original_count + 1)),
            f"DESCRIPTOR_{entry_kind.decode('ascii').upper()}_MISMATCH")
    shifted = re.sub(pattern, lambda m: entry_kind + b"." + f"{int(m.group(1)) + 1:02d}".encode() +
                     b" = " + m.group(2) + m.group(3), section.group())
    first = entries[0].start()
    return (data[:section.start()] + shifted[:first] + entry_kind + b".01 = " + value + b"\r\n" +
            shifted[first:] + data[section.end():])


def prepend_data_archive(data, archive, original_archive_count, *, section_name=b"data"):
    return prepend_section_entry(data, b"archive", archive, original_archive_count, section_name=section_name)


def prepend_data_folder(data, folder, original_folder_count, *, section_name=b"data"):
    return prepend_section_entry(data, b"folder", folder, original_folder_count, section_name=section_name)


def transform(data):
    require(len(data) == INPUT_SIZE and hashlib.sha256(data).hexdigest().upper() == INPUT_SHA256,
            "UNSUPPORTED_DESCRIPTOR_INPUT")
    output = prepend_data_archive(data, b"LSS\\Archives\\LSS.sga", 28)
    require(len(output) == OUTPUT_SIZE and hashlib.sha256(output).hexdigest().upper() == OUTPUT_SHA256,
            "DESCRIPTOR_OUTPUT_PIN_MISMATCH")
    return output


def edit_global_section(data, edits, label):
    sections = list(re.finditer(rb"(?ms)^\[global\]\r?\n.*?(?=^\[[^\r\n]+\]\r?\n|\Z)", data))
    require(len(sections) == 1, label + "_GLOBAL_SECTION_MISMATCH")
    section = sections[0]
    lines = section.group().splitlines(keepends=True)
    for old, new in edits:
        old_line = old + b"\r\n"
        require(lines.count(old_line) == 1, label + "_GLOBAL_LINE_MISMATCH")
        lines[lines.index(old_line)] = new + b"\r\n"
    return data[:section.start()] + b"".join(lines) + data[section.end():]


def transform_lss(data):
    output = edit_global_section(transform(data), LSS_GLOBAL_EDITS, "LSS_DESCRIPTOR")
    require(len(output) == LSS_OUTPUT_SIZE and hashlib.sha256(output).hexdigest().upper() == LSS_OUTPUT_SHA256,
            "LSS_DESCRIPTOR_OUTPUT_PIN_MISMATCH")
    return output


def transform_lssfs_direct(data):
    require((len(data), hashlib.sha256(data).hexdigest().upper()) == FINAL_STAND_DESCRIPTOR_PIN,
            "UNSUPPORTED_FINAL_STAND_DESCRIPTOR")
    overlay = prepend_data_folder(data, b"LSSFS\\Data", 2)
    overlay = prepend_data_archive(overlay, b"LSSFS\\Archives\\LSSFS.sga", 41)
    output = edit_global_section(overlay, LSSFS_GLOBAL_EDITS, "LSSFS_DESCRIPTOR")
    require((len(output), hashlib.sha256(output).hexdigest().upper()) == FINAL_STAND_DIRECT_DESCRIPTOR,
            "LSSFS_DESCRIPTOR_OUTPUT_PIN_MISMATCH")
    return output


def transform_lssfs_local(data):
    # Both direct and local LSSFS archives use the single [data:common]-only
    # descriptor; [attrib:common] stays byte-identical to stock finalstand.module
    # for Final Stand 0.81 dataCRC / GetSyncToken parity.
    return transform_lssfs_direct(data)


def main(argv=None):
    variants = {"native": transform, "lss": transform_lss,
                "lssfs-direct": transform_lssfs_direct, "lssfs-local": transform_lssfs_local}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--variant", choices=variants, default="native")
    args = parser.parse_args(argv)
    input_bytes = args.input.read_bytes()
    output = variants[args.variant](input_bytes)
    require(not args.output.is_symlink(), "DESCRIPTOR_OUTPUT_SYMLINK")
    if args.output.exists():
        require(args.output.is_file() and args.output.read_bytes() == output, "DESCRIPTOR_OUTPUT_EXISTS_DIFFERENT")
        action = "unchanged"
    else:
        with args.output.open("xb") as stream:
            stream.write(output)
        action = "created"
    output_sha256 = hashlib.sha256(output).hexdigest().upper()
    return {"status": "PASS", "action": action, "bytes": len(output), "sha256": output_sha256}


if __name__ == "__main__":
    try:
        print(json.dumps(main(), sort_keys=True))
    except (OSError, ValueError) as exc:
        print(json.dumps({"status": "FAIL", "error": str(exc)}, sort_keys=True))
        sys.exit(1)
