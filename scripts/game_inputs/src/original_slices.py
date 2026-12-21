# Project-derived pure parsing/rendering functions; provenance is recorded in evidence.
from pathlib import Path
import hashlib, json, re

RB2_SHA256 = 'BB5BA359FB1DAE7AF9708F8851C767CC3FD8AE5132A52145F413303FFE6964B5'
RB2_BYTES = 48143657
SHAPE_GROUPS = 21
LEVEL_ENTRIES = 20
DEFAULT_ITEMS = 3
NAME_WITNESS_FLOOR = 0.5
SPAN_LIMIT = 4200
UNMAPPED_REASON = 'catalogue_list_unmapped'
FRAMED_PREFIXES = (b'sbps\\', b'wargear\\', b'generic\\', b'DATA:')
POINT_BOOSTER_PREFIX = 'point_booster'
HEADER_AUTHORITY = "DERIVED: positional ordinal -> blueprint-path bridge between the game's lobby wargear catalogue and the per-hero Last Stand record shipped in simulation\\attrib\\attribmegabinary.rb2."
HEADER_CONSUMER = 'a consumer MUST re-check table_sha256 over the bytes after the first LF and MUST refuse an entry whose `refusal` is not null BY NAME (%s).' % UNMAPPED_REASON
HEADER_RESOLUTION = 'rebuild with scripts/game_inputs/src/generate_inputs.py mission_loadout'
HEROES = []
ROSTER = []
SESSION_HERO_TOKENS = ()
LEVEL_MAX = 20

class Refusal(Exception):

    def __init__(self, name: str, detail: str) -> None:
        super().__init__('%s: %s' % (name, detail))
        self.name = name
        self.detail = detail

def refuse(name: str, detail: str) -> None:
    raise Refusal(name, detail)

def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()

def read_bytes(path) -> bytes:
    with open(path, 'rb') as fh:
        return fh.read()

def strings_in(blob: bytes) -> list:
    out = []
    p, n = (0, len(blob) - 4)
    while p < n:
        ln = int.from_bytes(blob[p:p + 4], 'little')
        if 6 <= ln <= 400:
            raw = blob[p + 4:p + 4 + ln]
            if len(raw) == ln and all((32 <= c < 127 for c in raw)) and raw.startswith(FRAMED_PREFIXES):
                out.append(raw.decode('latin-1'))
                p += 4 + ln
                continue
        p += 1
    return out

def hero_record(data: bytes, page: int, key: str, race: str, sbp: str, offset: int) -> dict:
    raw = data[offset:offset + 64]
    if not raw.startswith(sbp.encode('ascii')):
        refuse('hero_record_offset_moved', 'page %d (%s) expected %r at offset %d, observed %r' % (page, key, sbp, offset, raw[:48].decode('latin-1', 'replace')))
    nxt = [h[4] for h in HEROES if h[4] > offset]
    span = min(SPAN_LIMIT, nxt[0] - offset if nxt else SPAN_LIMIT)
    seq = strings_in(data[offset:offset + span])
    defaults, levels, cur = ([], [], None)
    for s in seq:
        if s.startswith('generic\\last_stand_badges\\gems\\'):
            if cur is not None:
                levels.append(cur)
            cur = {'gem': s.rsplit('\\', 1)[-1], 'badge': None, 'items': []}
        elif s.startswith('generic\\last_stand_badges\\') and cur is not None and (cur['badge'] is None):
            cur['badge'] = s
        elif s.startswith('wargear\\'):
            if cur is None:
                defaults.append(s)
            else:
                cur['items'].append(s)
    if cur is not None:
        levels.append(cur)
    if len(levels) != LEVEL_ENTRIES:
        refuse('hero_level_table_shape_unexpected', 'page %d (%s) carries %d level entries, expected %d' % (page, key, len(levels), LEVEL_ENTRIES))
    want = ['generic\\last_stand_badges\\%d' % (i + 1) for i in range(LEVEL_ENTRIES)]
    got = [lv['badge'] for lv in levels]
    if got != want:
        refuse('hero_level_table_shape_unexpected', 'page %d (%s) level badges read %s, expected %s' % (page, key, got, want))
    own = lambda paths: [p for p in paths if '\\%s\\' % race in p and (not catalogue_excludes(p))]
    own_defaults = own(defaults)
    if not 1 <= len(defaults) <= 4:
        refuse('hero_default_set_unexpected', 'page %d (%s) carries %d `default_wargear` paths before its first level entry, outside the measured 2..3: %s' % (page, key, len(defaults), defaults))
    if not own_defaults:
        refuse('hero_default_set_unexpected', "page %d (%s) has no OWN-RACE default wargear among %s - the catalogue's group 0 could not be filled" % (page, key, defaults))
    foreign = sorted({p for lv in levels for p in lv['items'] if p not in own(lv['items'])})
    excluded = sorted({p for p in [*defaults, *(p for lv in levels for p in lv['items'])] if catalogue_excludes(p)})
    for p in excluded:
        if not p.rsplit('\\', 1)[-1].startswith(POINT_BOOSTER_PREFIX):
            refuse('excluded_item_not_a_point_booster', "page %d (%s): %r has to be dropped for the catalogue's shape to hold, but it is not one of the measured `%s*` items - the exclusion rule is not the measured one any more" % (page, key, p, POINT_BOOSTER_PREFIX))
    return {'page': page, 'hero': key, 'race': race, 'offset': offset, 'defaults': own_defaults, 'levels': [own(lv['items']) for lv in levels], 'foreign': foreign, 'excluded': excluded}

def load_heroes(rb2, pinned: bool=True) -> list:
    rb2 = Path(rb2)
    if not rb2.exists():
        refuse('rb2_missing', '%s does not exist' % rb2)
    data = read_bytes(rb2)
    if pinned:
        digest = sha256_bytes(data)
        if digest != RB2_SHA256 or len(data) != RB2_BYTES:
            refuse('rb2_hash_mismatch', '%s is %d bytes hashing to %s, not the pinned %d / %s - the per-hero records were measured against the pinned extraction' % (rb2, len(data), digest, RB2_BYTES, RB2_SHA256))
    return [hero_record(data, p, k, r, s, o) for p, k, r, s, o in HEROES]

def catalogue_excludes(path: str) -> bool:
    return path.rsplit('\\', 1)[-1].startswith(POINT_BOOSTER_PREFIX)

def header_for(rows: list, shapes: dict, witness: dict, art_header: dict, rb2_note: dict) -> dict:
    mapped = [r for r in rows if r['blueprint']]
    unmapped = [r for r in rows if not r['blueprint']]
    return {'ev': 'wargear_ordinal_blueprint_table', 'kind': 'derived', 'format': 1, 'authority': HEADER_AUTHORITY, 'consumer': HEADER_CONSUMER, 'resolution': HEADER_RESOLUTION, 'entry_fields': ['ordinal', 'page', 'hero', 'race', 'list', 'group', 'slot', 'blueprint', 'refusal', 'level', 'witness'], 'counts': {'entries': len(rows), 'mapped': len(mapped), 'unmapped': len(unmapped), 'unmapped_ordinals': [r['ordinal'] for r in unmapped], 'min_ordinal': min((r['ordinal'] for r in rows)), 'max_ordinal': max((r['ordinal'] for r in rows)), 'pages': len(shapes), 'witness_hit': witness['hit'], 'witness_total': witness['total'], 'witness_fraction': round(witness['hit'] / max(witness['total'], 1), 4), 'witness_floor': NAME_WITNESS_FLOOR, 'level_gate_source': 'group (0 = the 3 default_wargear paths, 1..20 = level 1..20)'}, 'shape_per_hero': shapes, 'rb2': rb2_note, 'art_table_sha256': art_header.get('table_sha256'), 'hero_record_offsets': [[p, k, r, s, o] for p, k, r, s, o in HEROES]}

def render(header: dict, rows: list) -> str:
    body = ('\n'.join((json.dumps(r, sort_keys=True, separators=(',', ':')) for r in rows)) + '\n').encode('utf-8')
    out = dict(header)
    out['table_bytes'] = len(body)
    out['table_sha256'] = sha256_bytes(body)
    return json.dumps(out, sort_keys=True, separators=(',', ':')) + '\n' + body.decode('utf-8')

def configured_use_mapping(entries: dict) -> tuple[dict, int]:
    by_page = {page: (table_hero, sbp) for page, table_hero, sbp in ROSTER}
    if len(SESSION_HERO_TOKENS) != len(ROSTER):
        refuse('configured_use_roster_incoherent', 'session-token and bridge-roster sizes differ')
    max_ordinal = -1
    mapped = {}
    for ordinal, entry in entries.items():
        if not isinstance(ordinal, int) or ordinal < 0 or ordinal > 65535:
            refuse('configured_use_table_corrupt', 'ordinal key %r is outside the u16 catalogue' % ordinal)
        max_ordinal = max(max_ordinal, ordinal)
        if entry.get('ordinal') != ordinal:
            refuse('configured_use_table_corrupt', 'ordinal key %r disagrees with its row' % ordinal)
        if entry.get('refusal') is not None or entry.get('blueprint') is None:
            continue
        page = entry.get('page')
        level = entry.get('level')
        if not isinstance(page, int) or page not in by_page:
            refuse('configured_use_table_corrupt', 'ordinal %d has an unknown hero page %r' % (ordinal, page))
        expected_table_hero, _sbp = by_page[page]
        if entry.get('hero') != expected_table_hero:
            refuse('configured_use_table_corrupt', 'ordinal %d page %d names bridge hero %r, expected %r' % (ordinal, page, entry.get('hero'), expected_table_hero))
        if not isinstance(level, int) or level < 0 or level > LEVEL_MAX:
            refuse('configured_use_table_corrupt', 'ordinal %d has invalid level %r' % (ordinal, level))
        blueprint = entry.get('blueprint')
        if not isinstance(blueprint, str) or not re.fullmatch('[A-Za-z0-9_\\\\.-]+', blueprint):
            refuse('configured_use_table_corrupt', 'ordinal %d has an unsafe blueprint path' % ordinal)
        mapped[ordinal] = {'page': page, 'hero_token': SESSION_HERO_TOKENS[page], 'level': level, 'blueprint': blueprint}
    if max_ordinal < 0 or not mapped:
        refuse('configured_use_table_corrupt', 'the bridge table has no usable mapped entries')
    return (mapped, max_ordinal)

def lua_quote(text: str) -> str:
    return '"%s"' % text.replace('\\', '\\\\').replace('"', '\\"')
