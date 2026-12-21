#!/usr/bin/env python3
"""Run public source lint without modifying sources."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
NATIVE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx"}
GAME_PROFILE_SOURCES = (
    "adapters/dow2/match/native_last_stand_progression.cpp",
    "variants/lss/runtime/hooks/native_last_stand_bindings.cpp",
    "adapters/dow2/ui/results/native_last_stand_debrief.cpp",
    "adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.cpp",
    "adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.cpp",
)
FINAL_STAND_PROGRESS = "variants/lssfs/hero_selection/progression/final_stand_hero_progress.cpp"
TOOL_TIMEOUT_SECONDS = 600
NATIVE_TOOL_TIMEOUT_SECONDS = 3600
CLANG_TIDY_UNSUPPORTED_FLAGS = {"-mno-stackrealign"}
DEFAULT_CLANG_TIDY_CHECKS = (
    "-*,bugprone-*,clang-analyzer-*,misc-redundant-expression,"
    "-bugprone-easily-swappable-parameters,"
    "-bugprone-narrowing-conversions,"
    "-bugprone-signed-bitwise,"
    "-bugprone-implicit-widening-of-multiplication-result,"
    "-bugprone-branch-clone,"
    "-clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling"
)


def python_sources():
    # This packet's outputs are generated from separately supplied game inputs.
    generated = ROOT / "scripts" / "ui_scroll_inputs" / "outputs"
    return sorted(
        path
        for directory in (ROOT / "scripts", ROOT / "packaging", ROOT / "tests")
        for path in directory.rglob("*.py")
        if not path.is_relative_to(generated)
    )


def tokenize_compile_command(entry):
    if "arguments" in entry:
        return [str(token) for token in entry["arguments"]]
    # Parse CMake Windows command lines without stripping literal path backslashes.
    tokens = []
    current = []
    in_token = False
    in_quotes = False
    index = 0
    command = entry["command"]
    while index < len(command):
        ch = command[index]
        if ch == "\\":
            slashes = 0
            while index < len(command) and command[index] == "\\":
                slashes += 1
                index += 1
            if index < len(command) and command[index] == '"':
                current.extend(["\\"] * (slashes // 2))
                if slashes % 2 == 1:
                    current.append('"')
                else:
                    in_quotes = not in_quotes
                index += 1
            else:
                current.extend(["\\"] * slashes)
            in_token = True
            continue
        if ch == '"':
            in_quotes = not in_quotes
            in_token = True
            index += 1
            continue
        if not in_quotes and ch.isspace():
            if in_token:
                tokens.append("".join(current))
                current.clear()
                in_token = False
            index += 1
            continue
        current.append(ch)
        in_token = True
        index += 1
    if in_token:
        tokens.append("".join(current))
    return tokens


def include_paths(entry, directory):
    tokens = iter(tokenize_compile_command(entry))
    paths = set()
    for token in tokens:
        if token == "-I":
            path = next(tokens).strip("\"'")
        elif token.startswith("-I"):
            path = token[2:].strip("\"'")
        else:
            continue
        paths.add((directory / path).resolve())
    return paths


def require_headers(required):
    missing = [str(path) for path in required if not path.is_file()]
    if missing:
        raise ValueError("missing generated native inputs: " + ", ".join(missing))


def native_compile_entries(database):
    entries = json.loads(database.read_text(encoding="utf-8"))
    if not isinstance(entries, list):
        raise ValueError("compile database must contain a JSON array")
    for entry in entries:
        directory = Path(entry["directory"])
        if not directory.is_absolute():
            directory = database.parent / directory
        source = (directory / entry["file"]).resolve()
        if source.suffix.lower() not in NATIVE_SUFFIXES:
            continue  # Assembly is not analyzed by Cppcheck.
        command = entry.get("command", " ".join(entry.get("arguments", [])))
        if not re.search(r"(?:^|\s)-m32(?:\s|$)", command):
            raise ValueError(f"native compile command lacks -m32: {source}")
        yield source, entry, directory


def require_include(source, entry, directory, required_dir):
    if required_dir is not None and required_dir.resolve() not in include_paths(entry, directory):
        raise ValueError(f"generated include directory does not match database: {source}: {required_dir}")


def require_source_coverage(expected, found):
    missing_units = expected - found
    unexpected_units = found - expected
    if not expected or missing_units or unexpected_units:
        details = [f"missing: {path}" for path in sorted(missing_units)]
        details += [f"unexpected: {path}" for path in sorted(unexpected_units)]
        raise ValueError("incomplete or foreign compile database: " + "; ".join(details))


def expected_native_sources(database, filename, *directories):
    roots = tuple((ROOT / name).resolve() for name in directories)
    source_list = database.parent / filename
    expected = Counter(
        (ROOT / path).resolve()
        for path in source_list.read_text(encoding="utf-8").splitlines()
        if Path(path).suffix.lower() in NATIVE_SUFFIXES
    )
    if any(not path.is_file() or not any(path.is_relative_to(root) for root in roots) for path in expected):
        raise ValueError(f"{filename} must name files in the current source tree")
    return expected


def require_native_inputs(database, profile_dir, loadout_dir, runtime_identity_dir,
                          final_stand_roster_dir=None):
    required = (
        profile_dir / "build_profile.h",
        profile_dir / "last_stand_hero_editor_windows.h",
        profile_dir / "last_stand_results_windows.h",
        profile_dir / "last_stand_preview_windows.h",
        loadout_dir / "configured_loadout_scar.h",
        runtime_identity_dir / "runtime_build_identity.h",
    )
    if final_stand_roster_dir is not None:
        required += (final_stand_roster_dir / "final_stand_roster.generated.h",)
    require_headers(required)

    source_root = (ROOT / "src").resolve()
    final_stand_progress = source_root / FINAL_STAND_PROGRESS
    expected = expected_native_sources(database, "lss-lint-sources.txt", "src", "tests")
    if (final_stand_progress in expected) != (final_stand_roster_dir is not None):
        raise ValueError("Final Stand compile contexts and the roster directory must be supplied together")
    found = Counter()
    game_state_root = source_root / "adapters/dow2/game_state"
    profile_sources = {source_root / path for path in GAME_PROFILE_SOURCES}
    build_identity = source_root / "adapters/dow2/runtime/game_image/last_stand_game_build_identity.cpp"
    mission_bridge = source_root / "adapters/dow2/match/match_mission_bridge.cpp"
    runtime_bootstrap = (ROOT / "src" / "bootstrap" / "injector" / "runtime_bootstrap.cpp").resolve()
    last_stand_launcher = (ROOT / "src" / "launcher" / "LastStandLauncher.cpp").resolve()
    for source, entry, directory in native_compile_entries(database):
        required_dir = None
        if source in profile_sources or source.is_relative_to(game_state_root) or source == build_identity:
            required_dir = profile_dir.resolve()
        elif source == mission_bridge:
            required_dir = loadout_dir.resolve()
        elif source in (runtime_bootstrap, last_stand_launcher):
            required_dir = runtime_identity_dir.resolve()
        elif source == final_stand_progress:
            required_dir = final_stand_roster_dir
        require_include(source, entry, directory, required_dir)
        found[source] += 1
    require_source_coverage(expected, found)
    return expected.total()


def require_final_stand_inputs(database, roster_dir, runtime_identity_dir, profile_dir):
    mount_dir = database.parent / "generated" / "final-stand"
    require_headers((
        roster_dir / "final_stand_roster.generated.h",
        roster_dir / "final_stand_random_pool.generated.h",
        roster_dir / "final_stand_host_equipment.generated.h",
        roster_dir / "final_stand_debrief_portraits.generated.h",
        mount_dir / "final_stand_mount_identity.h",
        runtime_identity_dir / "runtime_build_identity.h",
        profile_dir / "last_stand_results_windows.h",
        profile_dir / "last_stand_preview_windows.h",
    ))
    expected = expected_native_sources(database, "lssfs-lint-sources.txt", "src")
    source_root = (ROOT / "src").resolve()
    final_stand = source_root / "variants/lssfs"
    required_dirs = {
        source_root / FINAL_STAND_PROGRESS: roster_dir,
        final_stand / "wargear/final_stand_host_equipment.cpp": roster_dir,
        final_stand / "results/final_stand_debrief_party.cpp": roster_dir,
        final_stand / "lobby/start/final_stand_local_start.cpp": roster_dir,
        final_stand / "runtime/final_stand_profile.cpp": mount_dir,
        source_root / "launcher" / "LastStandLauncher.cpp": runtime_identity_dir,
        **{source_root / path: profile_dir for path in GAME_PROFILE_SOURCES},
    }
    found = Counter()
    for source, entry, directory in native_compile_entries(database):
        require_include(source, entry, directory, required_dirs.get(source))
        found[source] += 1
    require_source_coverage(expected, found)
    return expected.total()


def run(name, executable, arguments, timeout=None):
    if timeout is None:
        timeout = TOOL_TIMEOUT_SECONDS
    tool = shutil.which(executable)
    if tool is None:
        print(f"{name}: executable not found: {executable}", file=sys.stderr)
        return False
    print(f"{name}: {tool}", flush=True)
    try:
        result = subprocess.run(
            [tool, *map(str, arguments)],
            cwd=ROOT,
            # Explicit handles survive CREATE_NO_WINDOW on Windows. Implicit
            # inheritance can silently discard a native child's output.
            stdout=sys.stdout,
            stderr=sys.stderr,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
            check=False,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired:
        print(f"{name}: timed out after {timeout}s; no lint verdict", file=sys.stderr)
        return False
    except OSError as error:
        print(f"{name}: could not start: {error}", file=sys.stderr)
        return False
    print(f"{name}: exit {result.returncode}", flush=True)
    return result.returncode == 0


def positive_jobs(raw: str) -> int:
    value = int(raw)
    if value < 1:
        raise argparse.ArgumentTypeError("--jobs must be >= 1")
    return value


def infer_clang_tidy_extra_args(tokens):
    if not tokens:
        return []
    raw_compiler = tokens[0]
    compiler = Path(raw_compiler)
    if not compiler.is_absolute():
        resolved = shutil.which(raw_compiler)
        if resolved:
            compiler = Path(resolved)
    compiler_name = compiler.name.lower()
    extra = []
    if "i686-w64-mingw32" in compiler_name or ("mingw" in compiler.as_posix().lower() and "-m32" in tokens):
        extra.append("--extra-arg=--target=i686-w64-windows-gnu")
    if compiler.parent.name.lower() == "bin" and len(compiler.parents) >= 2:
        sysroot = compiler.parents[1]
        if (sysroot / "i686-w64-mingw32").is_dir() or (sysroot / "include").is_dir():
            extra.append(f"--extra-arg=--sysroot={sysroot.as_posix()}")
    return extra


def sanitize_clang_tidy_tokens(tokens):
    sanitized = []
    skip_next = False
    for token in tokens:
        if skip_next:
            skip_next = False
            continue
        if token == "-mpreferred-stack-boundary":
            skip_next = True
            continue
        if token.startswith("-mpreferred-stack-boundary=") or token in CLANG_TIDY_UNSUPPORTED_FLAGS:
            continue
        sanitized.append(token)
    return sanitized


def prepare_clang_tidy_database(database, temp_dir):
    sanitized_entries = []
    unique_sources = []
    seen_sources = set()
    extra_args = []
    seen_extra = set()
    for source, entry, directory in native_compile_entries(database):
        tokens = tokenize_compile_command(entry)
        for arg in infer_clang_tidy_extra_args(tokens):
            if arg not in seen_extra:
                seen_extra.add(arg)
                extra_args.append(arg)
        sanitized_entries.append({
            "directory": str(directory.resolve()),
            "file": str(source),
            "arguments": sanitize_clang_tidy_tokens(tokens),
        })
        if source not in seen_sources:
            seen_sources.add(source)
            unique_sources.append(source)
    if not unique_sources:
        raise ValueError(f"no analyzable native translation units in {database}")
    sanitized_db = temp_dir / "compile_commands.json"
    sanitized_db.write_text(json.dumps(sanitized_entries, indent=2), encoding="utf-8")
    return sanitized_db, unique_sources, extra_args


def clang_tidy_header_filter():
    root_pattern = re.escape(ROOT.resolve().as_posix()).replace("/", r"[/\\]")
    return f"^{root_pattern}[/\\\\](?:src|tests)[/\\\\].*"


def _run_clang_tidy_unit(tool, sanitized_dir, checks, header_filter, extra_args,
                         warnings_as_errors, source, timeout):
    command = [
        tool,
        "--quiet",
        "-p", str(sanitized_dir),
        f"--checks={checks}",
        f"--header-filter={header_filter}",
        *extra_args,
    ]
    if warnings_as_errors:
        command.append(f"--warnings-as-errors={warnings_as_errors}")
    command.append(str(source))
    try:
        result = subprocess.run(
            command,
            cwd=ROOT,
            capture_output=True,
            text=True,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
            check=False,
            timeout=timeout,
        )
        return source, result.returncode, result.stdout, result.stderr, None
    except subprocess.TimeoutExpired:
        return source, 1, "", "", f"timed out after {timeout}s"
    except OSError as error:
        return source, 1, "", "", f"could not start: {error}"


def run_clang_tidy(executable, database, jobs, checks=DEFAULT_CLANG_TIDY_CHECKS,
                   warnings_as_errors="", timeout=NATIVE_TOOL_TIMEOUT_SECONDS):
    database = database.resolve()
    tool = shutil.which(executable)
    if tool is None:
        print(f"Clang-Tidy: executable not found: {executable}", file=sys.stderr)
        return False
    print(f"Clang-Tidy: {tool}", flush=True)
    header_filter = clang_tidy_header_filter()
    per_unit_timeout = max(60, min(timeout, 300))
    failed = 0
    with TemporaryDirectory(dir=database.parent, prefix=".clang-tidy-") as temp_dir:
        sanitized_db, sources, extra_args = prepare_clang_tidy_database(database, Path(temp_dir))
        print(f"Clang-Tidy: {len(sources)} unique public native translation units", flush=True)
        results = {}
        with ThreadPoolExecutor(max_workers=jobs) as executor:
            futures = {
                executor.submit(
                    _run_clang_tidy_unit, tool, sanitized_db.parent, checks, header_filter,
                    extra_args, warnings_as_errors, source, per_unit_timeout
                ): source
                for source in sources
            }
            for future in as_completed(futures):
                source, rc, out, err, exc_msg = future.result()
                results[source] = (rc, out, err, exc_msg)
        for source in sources:
            rc, out, err, exc_msg = results[source]
            if out:
                sys.stdout.write(out if out.endswith("\n") else out + "\n")
            if err:
                sys.stderr.write(err if err.endswith("\n") else err + "\n")
            if exc_msg:
                print(f"Clang-Tidy: {source}: {exc_msg}", file=sys.stderr)
            if rc != 0:
                failed += 1
    sys.stdout.flush()
    sys.stderr.flush()
    print(f"Clang-Tidy: finished ({len(sources) - failed}/{len(sources)} clean exits)", flush=True)
    return failed == 0


def run_ruff(executable, sources):
    if not sources:
        print("Ruff: no Python source files found", file=sys.stderr)
        return False
    return run(
        "Ruff",
        executable,
        ["check", "--isolated", "--no-cache", "--target-version", "py310",
         "--select", "E4,E7,E9,F",
         # The compatibility packet pins this source island's bytes and function AST.
         # Keep its two existing style constructs; correctness rules remain active.
         "--extend-per-file-ignores", "scripts/game_inputs/src/original_slices.py:E401",
         "--extend-per-file-ignores", "scripts/game_inputs/src/original_slices.py:E731",
         *sources],
    )


def validate_required_native_args(parser, args):
    if args.clang_tidy_only:
        if args.compile_commands is None:
            parser.error("the following arguments are required: --compile-commands")
        return
    required = {
        "--compile-commands": args.compile_commands,
        "--runtime-identity-dir": args.runtime_identity_dir,
        "--profile-dir": args.profile_dir,
    }
    if args.final_stand_only:
        required["--final-stand-roster-dir"] = args.final_stand_roster_dir
    else:
        required["--loadout-dir"] = args.loadout_dir
    missing = [name for name, value in required.items() if value is None]
    if missing:
        parser.error("the following arguments are required: " + ", ".join(missing))


def validate_native_database(args, database):
    if args.final_stand_only:
        count = require_final_stand_inputs(database, args.final_stand_roster_dir, args.runtime_identity_dir,
                                           args.profile_dir)
        return "LSSFS", count
    count = require_native_inputs(
        database, args.profile_dir, args.loadout_dir, args.runtime_identity_dir,
        args.final_stand_roster_dir
    )
    scope = "LSS and LSSFS" if args.final_stand_roster_dir is not None else "LSS"
    return scope, count


def main():
    default_jobs = max(1, min(os.cpu_count() or 1, 8))
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--python-only", action="store_true",
                      help="run Ruff only; do not run native checks")
    mode.add_argument("--final-stand-only", action="store_true",
                      help="analyze the standalone LSSFS build")
    tidy_mode = parser.add_mutually_exclusive_group()
    tidy_mode.add_argument("--with-clang-tidy", action="store_true",
                           help="run Clang-Tidy alongside Ruff and Cppcheck")
    tidy_mode.add_argument("--clang-tidy-only", action="store_true",
                           help="run Clang-Tidy only over --compile-commands; skip Ruff and Cppcheck")
    parser.add_argument("--compile-commands", type=Path)
    parser.add_argument("--profile-dir", type=Path)
    parser.add_argument("--loadout-dir", type=Path)
    parser.add_argument("--runtime-identity-dir", type=Path)
    parser.add_argument("--final-stand-roster-dir", type=Path,
                        help="include the Final Stand runtime configured with this roster")
    parser.add_argument("-j", "--jobs", type=positive_jobs, default=default_jobs,
                        help="parallel worker jobs for native analyzers (default: auto up to 8)")
    parser.add_argument("--ruff", default=os.environ.get("LSS_RUFF", "ruff"))
    parser.add_argument("--cppcheck", default=os.environ.get("LSS_CPPCHECK", "cppcheck"))
    parser.add_argument("--clang-tidy", default=os.environ.get("LSS_CLANG_TIDY", "clang-tidy"))
    parser.add_argument("--clang-tidy-checks", default=DEFAULT_CLANG_TIDY_CHECKS)
    parser.add_argument("--clang-tidy-warnings-as-errors", default="")
    args = parser.parse_args()

    if args.python_only and (args.with_clang_tidy or args.clang_tidy_only):
        parser.error("--python-only cannot be combined with --with-clang-tidy or --clang-tidy-only")
    if not args.python_only:
        validate_required_native_args(parser, args)

    python_ok = True
    if not args.clang_tidy_only:
        python_ok = run_ruff(args.ruff, python_sources())

    if args.python_only:
        print("Cppcheck: not run (--python-only); native lint was not performed", flush=True)
        return 0 if python_ok else 1

    database = args.compile_commands.resolve()
    native_ok = True
    tidy_ok = True

    if not args.clang_tidy_only:
        try:
            scope, count = validate_native_database(args, database)
            print(f"Cppcheck: {scope}, {count} public native translation units", flush=True)
            native_ok = run(
                "Cppcheck",
                args.cppcheck,
                [f"--project={database}",
                 "-j", str(args.jobs),
                 "--platform=win32A", "--library=windows",
                 "--std=c++17", "--enable=warning,style,performance,portability",
                 "--error-exitcode=1", "-D_WIN32=1", "-D__MINGW32__=1", "-D__i386__=1",
                 "-D__GNUC__=1", "-D__CPPCHECK__=1"],
                timeout=NATIVE_TOOL_TIMEOUT_SECONDS,
            )
        except (OSError, ValueError, KeyError, TypeError, StopIteration) as error:
            print(f"Cppcheck: input error: {error}", file=sys.stderr)
            native_ok = False
    elif args.profile_dir is not None and args.runtime_identity_dir is not None and (
        args.final_stand_roster_dir is not None if args.final_stand_only else args.loadout_dir is not None
    ):
        try:
            validate_native_database(args, database)
        except (OSError, ValueError, KeyError, TypeError, StopIteration) as error:
            print(f"Clang-Tidy: input error: {error}", file=sys.stderr)
            return 1

    if args.clang_tidy_only or args.with_clang_tidy:
        try:
            tidy_ok = run_clang_tidy(
                args.clang_tidy,
                database,
                args.jobs,
                checks=args.clang_tidy_checks,
                warnings_as_errors=args.clang_tidy_warnings_as_errors,
            )
        except (OSError, ValueError, KeyError, TypeError, StopIteration) as error:
            print(f"Clang-Tidy: input error: {error}", file=sys.stderr)
            tidy_ok = False

    return 0 if python_ok and native_ok and tidy_ok else 1


if __name__ == "__main__":
    sys.exit(main())
