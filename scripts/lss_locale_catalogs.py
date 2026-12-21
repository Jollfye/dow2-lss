"""Emit project-owned lobby strings as deterministic native UCS files.

The source format is strict UTF-8 JSON. UCS uses UTF-16LE with a BOM; each
ID/TAB/value record ends in CRLF. The established tooltip format represents an
in-value newline as a literal LF, distinct from the CRLF record separator.
Other control characters and backslashes are rejected rather than ambiguously
escaping them. A missing translation uses the exact canonical English value.

Each profile has one catalog per engine language and its own IDs.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import stat
import unicodedata
from pathlib import Path

ROOT = Path(os.path.abspath(__file__)).parent.parent
TOOLTIPS = ROOT / 'assets/shared/localization/tooltips.json'
START_BLOCK_TOOLTIPS = ROOT / 'assets/shared/localization/start_block_tooltips.json'
WARGEAR_DESCRIPTIONS = ROOT / 'assets/shared/localization/final_stand_wargear_descriptions.json'
LABELS = ROOT / 'assets/shared/localization/ui_labels.json'
TRANSLATIONS = ROOT / 'assets/shared/localization/translations.json'
LANGUAGES = (
    ('en', 'english', 'English', True),
    ('fr', 'french', 'French', True),
    ('de', 'german', 'German', True),
    ('ru', 'russian', 'Russian', True),
    ('es', 'spanish', 'Spanish', False),
    ('it', 'italian', 'Italian', True),
    ('cs', 'czech', 'Czech', True),
    ('zh-Hant', 'tchinese', 'TChinese', True),
    ('pl', 'polish', 'Polish', True),
    ('hu', 'hungarian', 'hungarian', False),
)
KEYS = (
    'local.start_tooltip', 'companion.random_hero_tooltip',
    'companion.random_gear_tooltip', 'companion.empty_hero_tooltip',
    'companion.empty_gear_tooltip', 'companion.custom_hero_tooltip',
    'companion.random', 'companion.custom', 'companion.empty',
    'companion.open', 'local.description',
)
START_BLOCK_KEYS = (
    'local.start_block.open_unjoined',
    'local.start_block.guest_checking',
    'local.start_block.guest_missing_mod',
    'local.start_block.guest_version_older',
    'local.start_block.guest_version_newer',
    'local.start_block.guest_different_mod',
    'local.start_block.guest_editing',
    'local.start_block.need_open_slot',
    'local.start_block.too_many_humans',
    'local.start_block.invalid_composition',
    'local.start_block.guest_host_controls',
)
LSSFS_START_BLOCK_KEYS = (
    'final_stand.start_block.open_unjoined',
    'final_stand.start_block.guest_checking',
    'final_stand.start_block.guest_missing_mod',
    'final_stand.start_block.guest_version_older',
    'final_stand.start_block.guest_version_newer',
    'final_stand.start_block.guest_different_mod',
    'final_stand.start_block.guest_editing',
    'final_stand.start_block.need_open_slot',
    'final_stand.start_block.too_many_humans',
    'final_stand.start_block.invalid_composition',
    'final_stand.start_block.guest_host_controls',
)
IDS = tuple(range(65001001, 65001012))
START_BLOCK_IDS = tuple(range(65001012, 65001023))
INVITE_LINK_KEYS = (
    'invite.copy_link_tooltip',
    'invite.link_copied_tooltip',
    'invite.stale_lobby_title',
    'invite.stale_lobby_body',
)
INVITE_LINK_IDS = tuple(range(65001023, 65001027))
HOST_INDICATOR_KEY = 'party.host_indicator_tooltip'
HOST_INDICATOR_ID = 65001027
LSSFS_MAP_PROMPT_ID = 65002001
LSSFS_START_TOOLTIP_ID = 65002011
LSSFS_START_BLOCK_IDS = tuple(range(65002012, 65002023))
LSSFS_WARGEAR_DESC_KEYS = (
    'final_stand.wargear.acc_valk_reinforce',
    'final_stand.wargear.nec_glyph_combat',
)
LSSFS_WARGEAR_DESC_IDS = (65002023, 65002024)
LSSFS_INVITE_LINK_IDS = tuple(range(65002025, 65002029))
LSSFS_HOST_INDICATOR_ID = 65002029
# The engine loads loose UCS files into one namespace. Reuse the translations
# for the common controls with separate IDs so both products can be installed.
PROFILE_IDS = {
    'lss': {ident: ident for ident in (*IDS, *START_BLOCK_IDS, *INVITE_LINK_IDS, HOST_INDICATOR_ID)},
    'lssfs': {
        LSSFS_MAP_PROMPT_ID: LSSFS_MAP_PROMPT_ID,
        65002002: 65001007,
        65002003: 65001008,
        65002004: 65001009,
        65002005: 65001010,
        65002006: 65001002,
        65002007: 65001003,
        65002008: 65001004,
        65002009: 65001005,
        65002010: 65001006,
        LSSFS_START_TOOLTIP_ID: LSSFS_START_TOOLTIP_ID,
        **{ident: ident for ident in LSSFS_START_BLOCK_IDS},
        **{ident: ident for ident in LSSFS_WARGEAR_DESC_IDS},
        **dict(zip(LSSFS_INVITE_LINK_IDS, INVITE_LINK_IDS, strict=True)),
        LSSFS_HOST_INDICATOR_ID: HOST_INDICATOR_ID,
    },
}


def require(ok: bool, reason: str) -> None:
    if not ok:
        raise ValueError(reason)


def _workspace_path(path: Path, *, allow_missing: bool, regular_file: bool) -> Path:
    """Check lexical ancestors before reads or writes; never follow a reparse point."""
    require(path.is_absolute(), 'PATH_ABSOLUTE_REQUIRED')
    target = Path(os.path.abspath(path))
    try:
        inside = os.path.normcase(os.path.commonpath((str(ROOT), str(target)))) == os.path.normcase(str(ROOT))
    except ValueError:
        inside = False
    require(inside and target != ROOT, 'PATH_OUTSIDE_SOURCE_ROOT')
    require(all(':' not in part for part in target.parts[1:]), 'PATH_ALTERNATE_STREAM')
    cursor = Path(target.parts[0])
    missing = False
    for index, part in enumerate(target.parts):
        if index:
            cursor = cursor / part
        try:
            info = cursor.lstat()
        except FileNotFoundError:
            require(allow_missing, 'PATH_MISSING:' + str(cursor))
            missing = True
            continue
        require(not missing, 'PATH_CHANGED_DURING_INSPECTION:' + str(cursor))
        attrs = getattr(info, 'st_file_attributes', 0)
        require(not stat.S_ISLNK(info.st_mode) and not (attrs & getattr(stat, 'FILE_ATTRIBUTE_REPARSE_POINT', 1024)),
                'PATH_REPARSE_POINT:' + str(cursor))
        if index == len(target.parts) - 1 and regular_file:
            require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1,
                    'PATH_NOT_SINGLE_LINK_REGULAR:' + str(cursor))
        else:
            require(stat.S_ISDIR(info.st_mode), 'PATH_NOT_DIRECTORY:' + str(cursor))
    return target


def _unique_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result = {}
    for key, value in pairs:
        require(key not in result, 'DUPLICATE_JSON_KEY:' + key)
        result[key] = value
    return result


def _read_json(path: Path) -> object:
    path = _workspace_path(path, allow_missing=False, regular_file=True)
    raw = path.read_bytes()
    require(not raw.startswith(b'\xef\xbb\xbf'), 'JSON_UTF8_BOM:' + str(path))
    text = raw.decode('utf-8', errors='strict')
    def bad_constant(value: str) -> None:
        raise ValueError('INVALID_JSON_CONSTANT:' + value)
    return json.loads(text, object_pairs_hook=_unique_object, parse_constant=bad_constant)


def _valid_text(value: object, name: str) -> str:
    require(isinstance(value, str) and bool(value) and value == value.strip(), 'TEXT_EMPTY_OR_PADDING:' + name)
    require('\\' not in value, 'TEXT_AMBIGUOUS_ESCAPE:' + name)
    for ch in value:
        require(ch == '\n' or (unicodedata.category(ch) not in ('Cc', 'Cf', 'Cs') and
                               ch not in ('\ufffd', '\u2028', '\u2029')),
                'TEXT_INVALID_CHARACTER:' + name)
    raw = value.encode('utf-16le', errors='strict')
    require(len(raw) <= 2048, 'TEXT_TOO_LONG:' + name)
    return value


def _english(path: Path, schema: str, keys: tuple[str, ...], ids: tuple[int, ...]) -> list[dict]:
    doc = _read_json(path)
    require(isinstance(doc, dict) and set(doc) == {'schema', 'entries'} and doc['schema'] == schema,
            'ENGLISH_SCHEMA:' + str(path))
    entries = doc['entries']
    require(isinstance(entries, list) and len(entries) == len(ids), 'ENGLISH_COUNT:' + str(path))
    for index, entry in enumerate(entries):
        require(isinstance(entry, dict) and set(entry) == {'key', 'id', 'text'} and
                entry['key'] == keys[index] and type(entry['id']) is int and entry['id'] == ids[index],
                'ENGLISH_KEY_OR_ID:' + str(index))
        _valid_text(entry['text'], str(entry['id']))
    return entries


def source_catalogs(variant: str = 'lss') -> tuple[dict[int, str], dict[str, dict[str, str]]]:
    _workspace_path(Path(os.path.abspath(__file__)), allow_missing=False, regular_file=True)
    entries = (_english(TOOLTIPS, 'lss-owned-english-tooltips-v1', KEYS[:6], IDS[:6]) +
               _english(START_BLOCK_TOOLTIPS, 'lss-owned-english-start-block-tooltips-v1',
                        (*START_BLOCK_KEYS, *LSSFS_START_BLOCK_KEYS),
                        (*START_BLOCK_IDS, *LSSFS_START_BLOCK_IDS)) +
               _english(WARGEAR_DESCRIPTIONS, 'lss-owned-english-wargear-descriptions-v1',
                        LSSFS_WARGEAR_DESC_KEYS, LSSFS_WARGEAR_DESC_IDS) +
               _english(LABELS, 'lss-owned-english-ui-labels-v1',
                        (*KEYS[6:], 'final_stand.local_map_prompt', 'final_stand.local_start_tooltip',
                         *INVITE_LINK_KEYS, HOST_INDICATOR_KEY),
                        (*IDS[6:], LSSFS_MAP_PROMPT_ID, LSSFS_START_TOOLTIP_ID, *INVITE_LINK_IDS,
                         HOST_INDICATOR_ID)))
    english = {entry['id']: entry['text'] for entry in entries}
    require(len(english) == len(entries), 'ENGLISH_ID_COLLISION')
    doc = _read_json(TRANSLATIONS)
    require(isinstance(doc, dict) and set(doc) == {'schema', 'locales'} and
            doc['schema'] == 'lss-owned-ui-translations-v1', 'TRANSLATION_SCHEMA')
    locales = doc['locales']
    require(isinstance(locales, dict) and set(locales) == {row[0] for row in LANGUAGES[1:]},
            'TRANSLATION_LOCALE_SET')
    english_ids = {str(ident) for ident in english}
    for locale, values in locales.items():
        require(isinstance(values, dict), 'TRANSLATION_VALUES:' + locale)
        for ident, text in values.items():
            require(ident in english_ids, 'TRANSLATION_ID:' + repr(ident))
            text = _valid_text(text, locale + ':' + ident)
            require(text.count('\n') == english[int(ident)].count('\n'), 'TRANSLATION_NEWLINES:' + locale + ':' + ident)
    sources = PROFILE_IDS[variant]
    return ({target: english[source] for target, source in sources.items()},
            {locale: {str(target): values[str(source)] for target, source in sources.items() if str(source) in values}
             for locale, values in locales.items()})


def catalog_bytes(locale: str, english: dict[int, str], locales: dict[str, dict[str, str]],
                  variant: str = 'lss') -> tuple[bytes, list[int]]:
    require(locale in {row[0] for row in LANGUAGES}, 'UNKNOWN_LOCALE:' + locale)
    ids = PROFILE_IDS[variant]
    require(english.keys() == ids.keys(), 'ENGLISH_ID_SET')
    translations = {} if locale == 'en' else locales[locale]
    missing = [ident for ident in ids if locale != 'en' and str(ident) not in translations]
    records = [str(ident) + '\t' + translations.get(str(ident), english[ident]) for ident in ids]
    raw = b'\xff\xfe' + ('\r\n'.join(records) + '\r\n').encode('utf-16le', errors='strict')
    require(raw[2:].decode('utf-16le', errors='strict').split('\r\n') == records + [''], 'UCS_ROUNDTRIP')
    return raw, missing


def catalog_path(variant: str, folder: str) -> str:
    return f'GameAssets/Locale/{folder}/{variant.upper()}.ucs'


def emit(locale: str, path: Path, variant: str = 'lss') -> dict:
    english, locales = source_catalogs(variant)
    raw, missing = catalog_bytes(locale, english, locales, variant)
    output = _workspace_path(path, allow_missing=True, regular_file=True)
    if output.exists():
        require(output.read_bytes() == raw, 'UCS_OUTPUT_EXISTS_DIFFERENT')
        unchanged = True
    else:
        output.parent.mkdir(parents=True, exist_ok=True)
        _workspace_path(output, allow_missing=True, regular_file=True)
        with output.open('xb') as handle:
            handle.write(raw)
        _workspace_path(output, allow_missing=False, regular_file=True)
        require(output.read_bytes() == raw, 'UCS_OUTPUT_READBACK')
        unchanged = False
    row = next(row for row in LANGUAGES if row[0] == locale)
    return {'locale': locale, 'engine_token': row[1], 'folder': row[2], 'steam_advertised': row[3],
            'relative_path': catalog_path(variant, row[2]),
            'bytes': len(raw), 'sha256': hashlib.sha256(raw).hexdigest().upper(),
            'fallback_ids': missing, 'unchanged': unchanged}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--locale', required=True, choices=[row[0] for row in LANGUAGES])
    parser.add_argument('--variant', choices=PROFILE_IDS, default='lss')
    parser.add_argument('--output', type=Path, required=True, help='absolute path under this source root')
    args = parser.parse_args()
    print(json.dumps(emit(args.locale, args.output, args.variant), ensure_ascii=False, sort_keys=True))


if __name__ == '__main__':
    main()
