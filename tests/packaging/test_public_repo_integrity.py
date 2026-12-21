#!/usr/bin/env python3
"""Offline repository integrity, legal notice, layered architecture, and packaging unit tests."""

from __future__ import annotations

import importlib
import json
import os
import re
import struct
import sys
from collections.abc import Iterator
from pathlib import Path

import pytest

PUBLIC = Path(__file__).resolve().parents[2]
try:
    import adapt_version
    import generate_descriptor
    import stage_helpers
    import verify_native_sources
    from allure_helpers import (
        allure,
        attach_json,
        check_eq,
        check_false,
        check_in,
        check_true,
    )
except ImportError:  # pragma: no cover - direct script execution without pytest.ini
    for _extra in (PUBLIC / "tests", PUBLIC / "packaging", PUBLIC / "scripts"):
        if str(_extra) not in sys.path:
            sys.path.insert(0, str(_extra))
    adapt_version = importlib.import_module("adapt_version")
    generate_descriptor = importlib.import_module("generate_descriptor")
    stage_helpers = importlib.import_module("stage_helpers")
    verify_native_sources = importlib.import_module("verify_native_sources")
    _allure_helpers = importlib.import_module("allure_helpers")
    allure = _allure_helpers.allure
    attach_json = _allure_helpers.attach_json
    check_eq = _allure_helpers.check_eq
    check_false = _allure_helpers.check_false
    check_in = _allure_helpers.check_in
    check_true = _allure_helpers.check_true

_BINARY_SUFFIXES = {
    ".bmp", ".dll", ".exe", ".gfx", ".ico", ".jpg", ".png", ".pyc", ".sga", ".swf", ".zip",
}
_FENCED_CODE_RE = re.compile(r"```.*?```", re.DOTALL)
_INLINE_CODE_RE = re.compile(r"`[^`]*`")
_MD_LINK_RE = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
_INCLUDE_BOUNDARY_RE = re.compile(r'^\s*#\s*include\s*[<"].*(?:adapters/|variants/)', re.MULTILINE)


def _isolation_files(root: Path) -> Iterator[Path]:
    out_root = root / "out"
    for directory, subdirs, files in os.walk(root):
        parent = Path(directory)
        subdirs[:] = [name for name in subdirs if name != ".git" and parent / name != out_root]
        for name in files:
            path = parent / name
            if path.suffix.lower() in _BINARY_SUFFIXES or ".git" in path.parts or path == out_root:
                continue
            if path.is_file():
                yield path


def _make_pe32(*, is_dll: bool, payload: bytes = b"\x00" * 16) -> bytes:
    lfanew = 0x40
    characteristics = 0x2102 if is_dll else 0x0102
    dos = bytearray(lfanew)
    dos[0:2] = b"MZ"
    struct.pack_into("<i", dos, 60, lfanew)
    nt = b"PE\x00\x00" + struct.pack("<HHIIIHH", 0x014C, 1, 0, 0, 0, 0x00E0, characteristics)
    opt = struct.pack("<H", 0x010B) + bytes(0x00E0 - 2)
    return bytes(dos) + nt + opt + payload


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Repository Legal & Documentation Integrity")
@allure.story("GPLv3 license, third-party notices, and README attribution")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "legal", "integrity")
@allure.title("Public repository ships GPLv3 license, third-party notices, and complete README credits")
@allure.description(
    """Before any public release, the repository root must display the GPLv3 license, third-party IP notices, and contributor/AI credits clearly.

This test verifies that:

1. `public/LICENSE` exists and contains the GNU General Public License Version 3 text;
2. `public/THIRD_PARTY_NOTICES.md` exists and names Games Workshop Limited, Relic Entertainment, SEGA Corporation, Final Stand, and GPLv3;
3. `public/README.md` links both legal files and retains all required studio and AI attribution tokens.

**Technical terms:**

1. `LICENSE` — canonical GPLv3 legal text at the root of `public/`.
2. `THIRD_PARTY_NOTICES.md` — IP and mod attribution disclosures for *Dawn of War II* and *Final Stand*."""
)
def test_license_notices_and_readme_credits() -> None:
    with allure.step("Verify public/LICENSE contains GNU General Public License v3"):
        license_path = PUBLIC / "LICENSE"
        check_true("public/LICENSE exists", license_path.is_file())
        license_text = license_path.read_text(encoding="utf-8")
        check_in("LICENSE declares GNU GENERAL PUBLIC LICENSE", "GNU GENERAL PUBLIC LICENSE", license_text)
        check_in("LICENSE declares Version 3, 29 June 2007", "Version 3, 29 June 2007", license_text)

    with allure.step("Verify public/THIRD_PARTY_NOTICES.md contains required IP notices"):
        notices_path = PUBLIC / "THIRD_PARTY_NOTICES.md"
        check_true("public/THIRD_PARTY_NOTICES.md exists", notices_path.is_file())
        notices = notices_path.read_text(encoding="utf-8")
        required_notices = (
            "Games Workshop Limited",
            "Relic Entertainment",
            "SEGA Corporation",
            "Final Stand",
            "GNU General Public License v3.0",
        )
        missing_notices = [tok for tok in required_notices if tok not in notices]
        attach_json(
            "Third-party notice audit",
            {"required": list(required_notices), "missing": missing_notices},
        )
        check_eq("All required third-party notices are present", missing_notices, [])

    with allure.step("Verify public/README.md links legal files and lists required credits"):
        readme = (PUBLIC / "README.md").read_text(encoding="utf-8")
        required_readme = (
            "(LICENSE)",
            "(THIRD_PARTY_NOTICES.md)",
            "Games Workshop",
            "Relic Entertainment",
            "SEGA",
            "OpenAI",
            "Google",
            "DeepSeek",
        )
        missing_readme = [tok for tok in required_readme if tok not in readme]
        attach_json(
            "README credit audit",
            {"required": list(required_readme), "missing": missing_readme},
        )
        check_eq("All required README legal links and credits are present", missing_readme, [])


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Repository Legal & Documentation Integrity")
@allure.story("Provenance scope manifest paths and license references")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "legal", "provenance")
@allure.title("PROVENANCE-SCOPE.json references valid license files and existing concrete paths")
@allure.description(
    """The provenance scope manifest documents which files originate from this project and which files represent third-party inputs or exclusions.

This test verifies that:

1. `docs/legal/PROVENANCE-SCOPE.json` points to `LICENSE` and `THIRD_PARTY_NOTICES.md`;
2. every concrete non-glob, non-URL path listed under `paths` or `evidence` resolves to an existing file or directory in `public/`.

**Technical terms:**

1. `PROVENANCE-SCOPE.json` — machine-readable provenance inventory under `docs/legal/`.
2. `project_expression_candidates` / `material_exclusions_and_overlays` / `external_inputs_and_outputs` — provenance inventory sections."""
)
def test_provenance_scope_paths_exist_and_reference_license() -> None:
    with allure.step("Load PROVENANCE-SCOPE.json and verify license references"):
        scope_path = PUBLIC / "docs/legal/PROVENANCE-SCOPE.json"
        scope = json.loads(scope_path.read_text(encoding="utf-8"))
        check_eq("Provenance license field is LICENSE", scope.get("license"), "LICENSE")
        check_eq(
            "Provenance third_party_notices field is THIRD_PARTY_NOTICES.md",
            scope.get("third_party_notices"),
            "THIRD_PARTY_NOTICES.md",
        )

    with allure.step("Verify all concrete provenance paths and evidence entries exist under public/"):
        concrete_paths: list[str] = []
        for group_key in ("project_expression_candidates", "material_exclusions_and_overlays"):
            for entry in scope.get(group_key, []):
                concrete_paths.extend(entry.get("paths", []))
                concrete_paths.extend(entry.get("evidence", []))
        for entry in scope.get("external_inputs_and_outputs", []):
            concrete_paths.extend(entry.get("evidence", []))

        checked_paths: list[str] = []
        skipped_globs_or_urls: list[str] = []
        missing_paths: list[str] = []
        for rel in concrete_paths:
            if "*" in rel or "?" in rel or rel.startswith(("http://", "https://")):
                skipped_globs_or_urls.append(rel)
                continue
            checked_paths.append(rel)
            if not (PUBLIC / rel).exists():
                missing_paths.append(rel)

        attach_json(
            "Provenance concrete path sweep summary",
            {
                "checked_count": len(checked_paths),
                "skipped_globs_or_urls_count": len(skipped_globs_or_urls),
                "missing_paths": missing_paths,
            },
        )
        check_eq("All concrete PROVENANCE-SCOPE paths exist under public/", missing_paths, [])


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Source Layering & Native Recipe Pins")
@allure.story("CMake role validation and core/ui/utils/launcher include boundaries")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "architecture", "cpp")
@allure.title("Native CMake sources pass recipe validation and respect layered include boundaries")
@allure.description(
    """Shared C++ layers (`core`, `ui`, `utils`, `launcher/window`) must remain completely decoupled from game adapters (`adapters/`) and product variants (`variants/`).

This test verifies that:

1. `verify_native_sources.validate_current_native_sources()` passes and covers all 4 shipped binary roles (`LSS`, `LssLauncher`, `LSSFS`, `LssFsLauncher`);
2. no C/C++ source or header inside `src/{core,ui,utils,launcher/window}` includes anything from `adapters/` or `variants/`.

**Technical terms:**

1. `validate_current_native_sources()` — verifies native CMake target source lists and pins.
2. `_INCLUDE_BOUNDARY_RE` — regex detecting forbidden `#include` directives targeting `adapters/` or `variants/`."""
)
def test_native_recipe_pins_and_layer_boundaries() -> None:
    with allure.step("Validate native source recipe pins for all 4 shipped roles"):
        validation = verify_native_sources.validate_current_native_sources(PUBLIC)
        attach_json(
            "Native source recipe validation summary",
            {"status": validation["status"], "roles": sorted(validation["roles"])},
        )
        check_eq("Native source validation status is PASS", validation["status"], "PASS")
        check_eq(
            "Validated roles cover LSS, LssLauncher, LSSFS, and LssFsLauncher",
            set(validation["roles"]),
            {"LSS", "LssLauncher", "LSSFS", "LssFsLauncher"},
        )

    with allure.step("Scan core, ui, utils, and launcher/window headers/sources for include violations"):
        layer_file_counts: dict[str, int] = {}
        violations: list[str] = []
        for layer in ("core", "ui", "utils", "launcher/window"):
            scanned = 0
            for path in sorted((PUBLIC / "src" / layer).rglob("*")):
                if path.suffix.lower() not in {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp"}:
                    continue
                scanned += 1
                text = path.read_text(encoding="utf-8", errors="replace")
                if _INCLUDE_BOUNDARY_RE.search(text) is not None:
                    violations.append(path.relative_to(PUBLIC).as_posix())
            layer_file_counts[layer] = scanned

        attach_json(
            "Layered C++ include boundary scan",
            {"layer_file_counts": layer_file_counts, "violations": violations},
        )
        check_eq(
            "Zero forbidden adapters/ or variants/ includes in shared C++ layers",
            violations,
            [],
        )


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Public Tree Hygiene & Isolation")
@allure.story("Public tree excludes forbidden non-public workspace tokens")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.BLOCKER)
@allure.tag("python", "isolation", "security")
@allure.title("Public repository text files contain zero non-public workspace or external mod tokens")
@allure.description(
    """Every text file shipped in `public/` (excluding `.git` and generated `public/out` artifacts) must remain self-contained and free of non-public workspace references.

This test scans every non-binary file under `public/` and verifies that zero forbidden isolation tokens appear in decoded lowercase text.

**Technical terms:**

1. `_isolation_files()` — recursive tree walker excluding `.git`, `public/out`, and known binary extensions.
2. `b"\\x00"` check — skips binary payloads that lack an excluded suffix."""
)
def test_public_tree_isolation_boundaries() -> None:
    forbidden = ("lss" + "ru", "pri" + "vate/")
    scanned_files = 0
    skipped_null_byte_files = 0
    violations: list[str] = []

    with allure.step("Scan all non-binary files under public/ (excluding .git and public/out)"):
        for path in sorted(_isolation_files(PUBLIC)):
            raw = path.read_bytes()
            if b"\x00" in raw:
                skipped_null_byte_files += 1
                continue
            scanned_files += 1
            lowered = raw.decode("utf-8", errors="ignore").lower()
            for token in forbidden:
                if token in lowered:
                    violations.append(path.relative_to(PUBLIC).as_posix())

        attach_json(
            "Public tree isolation scan summary",
            {
                "scanned_files": scanned_files,
                "skipped_null_byte_files": skipped_null_byte_files,
                "violation_count": len(violations),
            },
        )
        check_eq("Zero isolation boundary violations found in public tree", violations, [])


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Version Pin Synchronization")
@allure.story("Internal build and packaging version pin consistency")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "versioning")
@allure.title("Internal build, manifest, and packaging version pins are mutually consistent")
@allure.description(
    """All version constants shared across C++ headers, CMake metadata, and Python packaging scripts must stay synchronized.

This test verifies that `adapt_version.verify_internal_pins()` reports `PINS_CONSISTENT`.

**Technical terms:**

1. `adapt_version.verify_internal_pins()` — cross-file version and pin verifier in `scripts/adapt_version.py`.
2. `PINS_CONSISTENT` — expected status returned when all version declarations match."""
)
def test_version_pins_consistent() -> None:
    with allure.step("Run adapt_version.verify_internal_pins()"):
        summary = adapt_version.verify_internal_pins()
        attach_json("Internal version pin summary", summary)
        check_eq("Version pins status is PINS_CONSISTENT", summary["status"], "PINS_CONSISTENT")


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Repository Legal & Documentation Integrity")
@allure.story("Markdown relative documentation links")
@allure.label("layer", "integration")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.NORMAL)
@allure.tag("python", "docs")
@allure.title("All relative Markdown links across public documentation resolve to existing targets")
@allure.description(
    """Every contributor guide, test README, legal notice, and developer specification in `public/` must keep valid relative Markdown links so navigation never breaks.

This test scans all top-level READMEs, `docs/**/*.md`, and `packaging/**/*.md` files (ignoring fenced and inline code blocks and external URLs/anchors) and verifies every relative link resolves to an existing file or directory.

**Technical terms:**

1. `_MD_LINK_RE` — regex matching `[label](target)` and image links outside code blocks.
2. `docs/**/*.md` — developer and legal documentation tree including `ALLURE_REPORTING.md`."""
)
def test_markdown_relative_links_resolve() -> None:
    markdown_files = [
        PUBLIC / "README.md",
        PUBLIC / "AGENTS.md",
        PUBLIC / "THIRD_PARTY_NOTICES.md",
        PUBLIC / "tests/README.md",
        PUBLIC / "src/storage/config/CONFIGURATION.md",
        PUBLIC / "scripts/game_inputs/README.md",
        PUBLIC / "scripts/ui_scroll_inputs/README.md",
        *sorted((PUBLIC / "docs").rglob("*.md")),
        *sorted((PUBLIC / "packaging").rglob("*.md")),
    ]

    with allure.step("Resolve relative Markdown links across all documentation files"):
        seen: set[Path] = set()
        docs_checked = 0
        links_checked = 0
        missing_docs: list[str] = []
        broken_links: list[dict[str, str]] = []

        for md_path in markdown_files:
            if md_path in seen:
                continue
            seen.add(md_path)
            if not md_path.is_file():
                missing_docs.append(md_path.relative_to(PUBLIC).as_posix())
                continue
            docs_checked += 1
            raw_text = md_path.read_text(encoding="utf-8")
            stripped = _INLINE_CODE_RE.sub("", _FENCED_CODE_RE.sub("", raw_text))
            for target in _MD_LINK_RE.findall(stripped):
                if target.startswith(("http://", "https://", "mailto:", "#")):
                    continue
                clean = target.split("#", 1)[0]
                if not clean:
                    continue
                links_checked += 1
                resolved = (md_path.parent / clean).resolve()
                if not resolved.exists():
                    broken_links.append(
                        {"doc": md_path.relative_to(PUBLIC).as_posix(), "link": target}
                    )

        attach_json(
            "Markdown relative link check summary",
            {
                "docs_checked": docs_checked,
                "links_checked": links_checked,
                "missing_docs": missing_docs,
                "broken_links": broken_links,
            },
        )
        check_eq("No expected Markdown documents are missing", missing_docs, [])
        check_eq("Zero broken relative Markdown links found", broken_links, [])


@allure.epic("Packaging, Assets & Quality Gates")
@allure.feature("Packaging & Descriptor Primitives")
@allure.story("SHA-256, path safety, PE32 validation, and module descriptor helpers")
@allure.label("layer", "module")
@allure.label("owner", "lss-packaging")
@allure.severity(allure.severity_level.CRITICAL)
@allure.tag("python", "pe32", "security")
@allure.title("Staging and module descriptor helpers validate PE32 kinds, safe paths, and archive prepending")
@allure.description(
    """Packaging helpers must fail closed on unsafe file paths, invalid PE32 headers, or unexpected donor `.module` descriptors while transforming valid inputs deterministically.

This test verifies that:

1. `stage_helpers.sha()` and `path_under()` compute expected SHA-256 digests and containment checks;
2. `stage_helpers.pe32()` accepts matching x86 EXE/DLL headers and rejects mismatched kinds or invalid PE blobs;
3. `stage_helpers.checked_path()` rejects parent traversal (`..`) and NTFS alternate data streams (`:`);
4. `generate_descriptor.prepend_data_archive()`, `edit_global_section()`, and `transform()` rewrite `[data:common]`/`[global]` sections cleanly and reject malformed donors.

**Technical terms:**

1. `stage_helpers.pe32()` — validates 32-bit x86 PE headers (`0x014C` / `0x010B`) against EXE/DLL expectations.
2. `checked_path()` — path sanitizer rejecting `PATH_PARENT_COMPONENT` and `PATH_ALTERNATE_STREAM`.
3. `generate_descriptor` — transforms stock `DOW2.module` descriptors for mod mounting."""
)
def test_stage_helpers_and_descriptor_primitives() -> None:
    with allure.step("Verify SHA-256 digest and path_under containment checks"):
        digest = stage_helpers.sha(b"abc")
        check_eq(
            "sha(b'abc') matches SHA-256 test vector",
            digest,
            "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
        )
        check_true(
            "public/out/sample is inside public/out",
            stage_helpers.path_under(PUBLIC / "out" / "sample", PUBLIC / "out"),
        )
        check_false(
            "public/src is outside public/out",
            stage_helpers.path_under(PUBLIC / "src", PUBLIC / "out"),
        )

    with allure.step("Verify PE32 EXE/DLL validation and path traversal guards"):
        exe_bytes = _make_pe32(is_dll=False)
        dll_bytes = _make_pe32(is_dll=True)
        stage_helpers.pe32(exe_bytes, "LssLauncher.exe")
        stage_helpers.pe32(dll_bytes, "LSS.dll")

        with pytest.raises(ValueError, match="^NATIVE_PE_KIND_MISMATCH"):
            stage_helpers.pe32(dll_bytes, "LssLauncher.exe")
        check_true("DLL rejected when EXE expected (NATIVE_PE_KIND_MISMATCH)", True)

        with pytest.raises(ValueError, match="^NATIVE_PE_INVALID"):
            stage_helpers.pe32(b"not-pe", "bad.exe")
        check_true("Non-PE payload rejected (NATIVE_PE_INVALID)", True)

        with pytest.raises(ValueError, match="^PATH_PARENT_COMPONENT"):
            stage_helpers.checked_path(PUBLIC / ".." / "outside.txt", "file")
        check_true("Parent traversal path rejected (PATH_PARENT_COMPONENT)", True)

        with pytest.raises(ValueError, match="^PATH_ALTERNATE_STREAM"):
            stage_helpers.checked_path(PUBLIC / "README.md:stream", "file")
        check_true("NTFS alternate stream path rejected (PATH_ALTERNATE_STREAM)", True)

    with allure.step("Verify .module descriptor archive prepending, global editing, and donor rejection"):
        module = (
            b"[global]\r\nName = DOW2\r\nUIName = $1081\r\n"
            b"[data:common]\r\narchive.01 = DOW2\\Data.sga\r\narchive.02 = DOW2\\Art.sga\r\n"
        )
        prepended = generate_descriptor.prepend_data_archive(module, b"LSS\\Archives\\LSS.sga", 2)
        edited = generate_descriptor.edit_global_section(
            prepended, ((b"Name = DOW2", b"Name = LSS"),), "LSS_TEST"
        )
        attach_json(
            "Transformed descriptor snapshot",
            {
                "prepended_text": prepended.decode("ascii"),
                "edited_text": edited.decode("ascii"),
            },
        )
        check_in("Prepend sets archive.01 to LSS\\Archives\\LSS.sga", b"archive.01 = LSS\\Archives\\LSS.sga\r\n", prepended)
        check_in("Prepend shifts Data.sga to archive.02", b"archive.02 = DOW2\\Data.sga\r\n", prepended)
        check_in("Prepend shifts Art.sga to archive.03", b"archive.03 = DOW2\\Art.sga\r\n", prepended)
        check_in("Global edit updates Name = LSS", b"Name = LSS\r\n", edited)

        with pytest.raises(ValueError, match="^UNSUPPORTED_DESCRIPTOR_INPUT$"):
            generate_descriptor.transform(b"invalid-donor")
        check_true("Invalid donor descriptor rejected (UNSUPPORTED_DESCRIPTOR_INPUT)", True)


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-v"]))
