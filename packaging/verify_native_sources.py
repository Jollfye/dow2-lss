"""Shared native build-recipe parsing for current product validation."""
import hashlib
import json
import re
from pathlib import Path


def fail(message):
    raise ValueError(message)


def require(ok, message):
    if not ok:
        fail(message)


def safe(path):
    if not isinstance(path, str) or not path or "\\" in path or ":" in path:
        return False
    pieces = path.split("/")
    return all(p not in ("", ".", "..") and p.rstrip(" .") == p and
               not re.fullmatch(r"(?i)(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\..*)?", p)
               for p in pieces)


def ids(rows, label):
    require(isinstance(rows, list), label + "_not_array")
    result = {}
    for row in rows:
        require(isinstance(row, dict) and isinstance(row.get("id"), str), label + "_invalid_id")
        require(row["id"] not in result, label + "_duplicate_id")
        result[row["id"]] = row
    return result


def _cmake_commands(text):
    """Read the supported command form without executing or expanding CMake."""
    commands = []
    i = 0
    while i < len(text):
        if text[i].isspace():
            i += 1
            continue
        if text[i] == "#":
            require(not re.match(r"#\[=*\[", text[i:]), "native_cmake_unsupported_comment")
            end = text.find("\n", i)
            i = len(text) if end < 0 else end + 1
            continue
        match = re.match(r"[A-Za-z_][A-Za-z0-9_]*\s*\(", text[i:])
        require(match is not None, "native_cmake_unparsed_command")
        name = match.group().split("(", 1)[0].strip().lower()
        i += match.end()
        body = []
        depth = 1
        quoted = False
        while i < len(text) and depth:
            char = text[i]
            if quoted and char == "\\":
                require(i + 1 < len(text), "native_cmake_unclosed_quote")
                body.extend((char, text[i + 1]))
                i += 2
                continue
            if char == '"':
                quoted = not quoted
            elif not quoted and char == "#":
                require(not re.match(r"#\[=*\[", text[i:]), "native_cmake_unsupported_comment")
                end = text.find("\n", i)
                i = len(text) if end < 0 else end + 1
                body.append(" ")
                continue
            elif not quoted and char == "[":
                bracket = re.match(r"\[(=*)\[", text[i:])
                if bracket:
                    closing = "]" + bracket.group(1) + "]"
                    end = text.find(closing, i + len(bracket.group(0)))
                    require(end >= 0, "native_cmake_unsupported_argument")
                    end += len(closing)
                    body.append(text[i:end])
                    i = end
                    continue
                body.append(char)
                i += 1
                continue
            elif not quoted:
                require(char != "\\", "native_cmake_unsupported_argument")
                if char == "(":
                    depth += 1
                elif char == ")":
                    depth -= 1
                    if not depth:
                        i += 1
                        break
            body.append(char)
            i += 1
        require(depth == 0 and not quoted, "native_cmake_unclosed_command")
        commands.append((name, "".join(body).strip()))
    return commands


def _native_path(path, allow_header=False):
    extension = r"(?:cpp|S|h|inc)" if allow_header else r"(?:cpp|S)"
    # Accept named test sources alongside src/ paths.
    return isinstance(path, str) and safe(path) and (
        path in ("tests/companion_loadout_display_selftest.cpp",
                 "tests/controls/native_ui_stub_page_search_selftest.cpp") or
        (allow_header and path == "tests/controls/native_ui_stub_page_search_selftest.h") or
        bool(re.fullmatch(r"src/[A-Za-z0-9_./-]+\." + extension, path)))


def _unique_native_paths(paths, label, allow_header=False):
    require(isinstance(paths, list) and paths and all(_native_path(p, allow_header) for p in paths), label + "_unsupported_source")
    require(len({p.casefold() for p in paths}) == len(paths), label + "_duplicate_source")


def _compact_cmake(value):
    """Normalize only unquoted whitespace, retaining significant quoted bytes."""
    result = []
    quoted = False
    pending_space = False
    i = 0
    while i < len(value):
        char = value[i]
        if quoted:
            result.append(char)
            if char == "\\" and i + 1 < len(value):
                i += 1
                result.append(value[i])
            elif char == '"':
                quoted = False
        elif char.isspace():
            pending_space = True
        elif char == "[":
            bracket = re.match(r"\[(=*)\[", value[i:])
            if bracket:
                if pending_space and result:
                    result.append(" ")
                pending_space = False
                closing = "]" + bracket.group(1) + "]"
                end = value.find(closing, i + len(bracket.group(0)))
                require(end >= 0, "native_cmake_unsupported_argument")
                end += len(closing)
                result.append(value[i:end])
                i = end
                continue
            if pending_space and result:
                result.append(" ")
            pending_space = False
            result.append(char)
        else:
            if pending_space and result:
                result.append(" ")
            pending_space = False
            result.append(char)
            if char == '"':
                quoted = True
        i += 1
    return "".join(result)


def _cmake_module_pin(text):
    commands = [(name, _compact_cmake(body)) for name, body in _cmake_commands(text)]
    canonical = json.dumps(commands, separators=(",", ":"), ensure_ascii=True).encode("ascii")
    return hashlib.sha256(canonical).hexdigest().upper()


# Each pin covers parsed CMake commands and their arguments, ignoring comments
# and insignificant unquoted whitespace. A change needs a deliberate review of
# the corresponding native target, generated input or verification boundary.
_CMAKE_MODULE_PINS = {
    "CMakeLists.txt": "4CC89BB520B957E148CCA8772739AD4A03DADCBFEC192AB10CFB52394AD51F1F",
    "cmake/NativeInputs.cmake": "BACA77A3A240508F56B330E34095468A7339EFFF93EE32B2A173FCFCEE1C9D90",
    "cmake/NativeSources.cmake": "DA2CAC22BDD5BDF25B5B7F8F105D38F54920B6DE0EF21EE07DC5E146B97611D6",
    "cmake/LastStandRuntime.cmake": "10BC7C3A7DE183F79CB44382E2FA56248413985C6F4B0D980FDB5D0FF56A49C4",
    "cmake/FinalStandRuntime.cmake": "CEF73E914BB33832442E3C113200D82D029883D5652D2E520AA5B725182FAFAE",
    "cmake/UnifiedResources.cmake": "C432F7784252015F7002E7D1355C370EE2EF59D8AD178604AA5DDD92B8869209",
    "cmake/GenerateUnifiedResources.cmake": "B66943506769C789E88EB52751A837AC356BD2D99C4F2C538E7E124A9368B695",
    "cmake/RuntimeIdentity.cmake": "B295707706764ADB7CFDEA894B8506F8891DE205F6335F5972233F1BC006A7C5",
    "cmake/GenerateRuntimeIdentity.cmake": "8B44097EB35DFCA32F6F669417C2D943914CE54792420AE9F1FDC11148621222",
    "cmake/LastStandLauncher.cmake": "457FBCAC5733F23538D226276C846544266F99BE57AB3B441182335879077A73",
    "cmake/VerifyNative.cmake": "BE9A6C289B9482EB04A2E3F4C02CD38F3EDF69093FBE752FC1C1BF2849BFD559",
    "cmake/mingw-x86.cmake": "D7709DE22A24AE4BB2AB8E1C175251DD922659CEEBFB3BC414052A0373D224D1",
}
_RECIPE_TEXT_PINS = {
    "build.ps1": "0D9590D883C5B10189F5750505541ED7F8D863DDCCBD5F7FE10CBAFBC16B282A",
    "CMakePresets.json": "CDFA15AA0BBD433AD740AFA853EC948E08AF1C546082148B95932CE9407CE01E",
    "cmake/launcher_asinvoker.manifest": "F35DA5476F98084F515107A178FBF48C124BCB76A81A0998F7A7FC33EEF4FD9E",
    "cmake/launcher_ui.rc.in": "9D37EB3E8075F3D6DA7CBAA47A9C2CA89E4DB107AD05F8704A8C27501791004A",
    "cmake/runtime_build_identity.h.in": "5FE7242746EC2A90594BCF0B8D856BAD32162CA9E3D292E2FB8F23A38E8ADAA4",
}
_LOCAL_PLAY_GUARD_COMMANDS = [
    ("option", 'LSS_LOCAL_PLAY_ONLY "Build standalone Last Stand for local matches only" OFF'),
]
_ROLE_MODULES = {
    "LSS": "cmake/LastStandRuntime.cmake",
    "LssLauncher": "cmake/LastStandRuntime.cmake",
    "LSSFS": "cmake/FinalStandRuntime.cmake",
    "LssFsLauncher": "cmake/FinalStandRuntime.cmake",
}
_LAUNCHER_ROLES = {"LssLauncher", "LssFsLauncher"}
_GENERATED_HEADERS = {
    "LssLauncher": ("${lss_runtime_identity_header}",),
    "LssFsLauncher": ("${lss_fs_runtime_identity_header}",),
}


def load_current_native_recipes(public_root=None):
    """Read the current public recipe set; no private inputs are selected."""
    root = Path(public_root) if public_root is not None else Path(__file__).resolve().parents[1]
    names = set(_CMAKE_MODULE_PINS) | set(_RECIPE_TEXT_PINS)
    return {name: (root / name).read_text(encoding="utf-8") for name in sorted(names)}


def _set_source_tokens(text, variable, *, allow_extra=()):
    matches = [_compact_cmake(body).split() for name, body in _cmake_commands(text)
               if name == "set" and _compact_cmake(body).split()[:1] == [variable]]
    require(len(matches) == 1 and len(matches[0]) > 1, "native_source_set_invalid:" + variable)
    tokens = [value.strip('"') for value in matches[0][1:]]
    allowed = set(allow_extra)
    paths = [token for token in tokens if token not in allowed and not re.fullmatch(r"\$\{[A-Za-z_][A-Za-z_0-9]*\}", token)]
    if paths:
        _unique_native_paths(paths, "native_source_set", allow_header=True)
    return tokens


def _target_source_tokens(text, target):
    bodies = [_compact_cmake(body).split() for name, body in _cmake_commands(text)
              if name == "lss_add_native" and _compact_cmake(body).split()[:1] == [target]]
    require(len(bodies) == 1, "native_role_declaration:" + target)
    tokens = bodies[0]
    require(tokens.count("SOURCES") == 1, "native_role_sources:" + target)
    start = tokens.index("SOURCES") + 1
    boundaries = [i for i in range(start, len(tokens))
                  if tokens[i] in ("OPTIONS", "INCLUDE_DIRECTORIES", "LINK_OPTIONS", "LIBRARIES")]
    end = min(boundaries, default=len(tokens))
    require(start < end, "native_role_sources:" + target)
    return [value.strip('"') for value in tokens[start:end]]


def _launcher_target_source_tokens(text, launcher_recipe, target):
    base_tokens = _target_source_tokens(launcher_recipe, "${target}")
    require(len(base_tokens) >= 3 and base_tokens[-2:] == ["${ARG_SOURCES}", "${resource_object}"],
            "native_role_sources:" + target)
    bodies = [_compact_cmake(body).split() for name, body in _cmake_commands(text)
              if name == "lss_add_launcher" and _compact_cmake(body).split()[:1] == [target]]
    require(len(bodies) == 1, "native_role_declaration:" + target)
    tokens = bodies[0]
    require(tokens.count("SOURCES") == 1, "native_role_sources:" + target)
    start = tokens.index("SOURCES") + 1
    boundaries = [i for i in range(start, len(tokens))
                  if tokens[i] in ("ICON", "BANNER", "OPTIONS", "INCLUDE_DIRECTORIES", "DEPENDENCIES")]
    end = min(boundaries, default=len(tokens))
    require(start < end, "native_role_sources:" + target)
    return base_tokens[:-2] + [value.strip('"') for value in tokens[start:end]]


def _runtime_source_sets(recipes):
    source_sets = {}
    guard_commands = []
    for name, body in _cmake_commands(recipes["cmake/NativeSources.cmake"]):
        compact = _compact_cmake(body)
        if name != "set":
            guard_commands.append((name, compact))
            continue
        tokens = compact.split()
        require(len(tokens) > 1 and
                re.fullmatch(r"lss_[a-z_]+_sources", tokens[0]) is not None and
                tokens[0] not in source_sets, "native_source_set_invalid")
        _unique_native_paths(tokens[1:], "native_source_set", allow_header=True)
        source_sets[tokens[0]] = tokens[1:]
    require(guard_commands == _LOCAL_PLAY_GUARD_COMMANDS, "native_source_set_invalid")
    source_sets["lss_unified_module_sources"] = _set_source_tokens(
        recipes["cmake/LastStandRuntime.cmake"], "lss_unified_module_sources")
    source_sets["lss_launcher_common_sources"] = _set_source_tokens(
        recipes["CMakeLists.txt"], "lss_launcher_common_sources")
    source_sets["lss_last_stand_launcher_sources"] = _set_source_tokens(
        recipes["cmake/LastStandRuntime.cmake"], "lss_last_stand_launcher_sources",
        allow_extra=_GENERATED_HEADERS["LssLauncher"])
    source_sets["lss_final_stand_launcher_sources"] = _set_source_tokens(
        recipes["cmake/FinalStandRuntime.cmake"], "lss_final_stand_launcher_sources",
        allow_extra=_GENERATED_HEADERS["LssFsLauncher"])
    return source_sets


def _expand_role_tokens(tokens, source_sets, label, *, preserve=()):
    preserved = set(preserve)

    def expand(token, ancestors):
        if token in preserved:
            return [token]
        variable = re.fullmatch(r"\$\{([A-Za-z_][A-Za-z_0-9]*)\}", token)
        if not variable:
            require(_native_path(token, allow_header=True), label + "_source_invalid:" + token)
            return [token]
        key = variable.group(1)
        require(key in source_sets and key not in ancestors, label + "_variable_invalid:" + key)
        return [item for child in source_sets[key] for item in expand(child, ancestors | {key})]

    return [item for token in tokens for item in expand(token, set())]


def validate_current_native_sources(public_root=None, *, recipes=None):
    """Validate build recipe identities and resolve the native target source sets.

    This checks source-to-target declarations and pinned build recipes. It does
    not claim that a compiler opened those sources or that a binary is accepted.
    """
    root = Path(public_root) if public_root is not None else Path(__file__).resolve().parents[1]
    recipes = load_current_native_recipes(root) if recipes is None else recipes
    require(isinstance(recipes, dict) and set(recipes) == set(_CMAKE_MODULE_PINS) | set(_RECIPE_TEXT_PINS),
            "native_recipe_set")
    for name, expected in _CMAKE_MODULE_PINS.items():
        require(isinstance(recipes[name], str) and _cmake_module_pin(recipes[name]) == expected,
                "native_cmake_module_changed:" + name)
    for name, expected in _RECIPE_TEXT_PINS.items():
        require(isinstance(recipes[name], str) and
                hashlib.sha256(recipes[name].encode("utf-8")).hexdigest().upper() == expected,
                "native_recipe_changed:" + name)
    for text in recipes.values():
        require("work/private-tests" not in text.replace("\\", "/") and
                "LSS_GAME_STATE_PRIVATE_FIXTURES" not in text, "native_private_source_dependency")

    source_sets = _runtime_source_sets(recipes)
    roles = {}
    for role, module in _ROLE_MODULES.items():
        generated = _GENERATED_HEADERS.get(role, ())
        raw_tokens = (
            _launcher_target_source_tokens(recipes[module], recipes["cmake/LastStandLauncher.cmake"], role)
            if role in _LAUNCHER_ROLES else _target_source_tokens(recipes[module], role)
        )
        tokens = _expand_role_tokens(
            raw_tokens,
            source_sets,
            "native_runtime" if role == "LSS" else "native_role:" + role,
            preserve=generated,
        )
        if generated:
            require(all(tokens.count(header) == 1 for header in generated),
                    "native_generated_identity:" + role)
        paths = [token for token in tokens if token not in generated]
        _unique_native_paths(paths, "native_runtime" if role == "LSS" else "native_role:" + role, allow_header=True)
        for path in paths:
            require((root / path).is_file(), "native_source_missing:" + path)
        roles[role] = paths
    return {"status": "PASS", "roles": roles,
            "cmake_modules_checked": len(_CMAKE_MODULE_PINS),
            "other_recipes_checked": len(_RECIPE_TEXT_PINS),
            "compiler_input_provenance": False}
