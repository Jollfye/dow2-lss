#!/usr/bin/env python3
"""Generate local, version-pinned native build inputs from user-supplied game files."""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import struct
import sys

sys.dont_write_bytecode = True
BASE = Path(__file__).resolve().parent.parent
COMPAT_SHA256 = 'FBFC1438A966284C9C460667CBEA7BC21EC1C7B35C3DC9C5902C83A21E6E2798'

class Refused(Exception):
    def __init__(self, name, detail):
        super().__init__(detail)
        self.name, self.detail = name, detail

def refuse(name, detail):
    raise Refused(name, detail)

def digest(data):
    return hashlib.sha256(data).hexdigest().upper()

def read_file(path, label):
    try:
        return Path(path).read_bytes()
    except OSError as exc:
        refuse(label + '_unreadable', str(exc))

def canonical_text_bytes(path, label):
    # Git may check these project-owned text files out with Windows line endings.
    return read_file(path, label).replace(b'\r\n', b'\n')

def load_compat(path):
    raw = canonical_text_bytes(path, 'metadata')
    if digest(raw) != COMPAT_SHA256:
        refuse('metadata_sha256_mismatch', 'Compatibility metadata does not match the published pin.')
    try:
        meta = json.loads(raw)
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        refuse('metadata_invalid', str(exc))
    if meta.get('format') != 1:
        refuse('metadata_version_unsupported', 'Expected compatibility format 1.')
    return meta

def read_pinned(path, label, expected_sha, expected_size):
    raw = read_file(path, label)
    actual = digest(raw)
    if actual != expected_sha or len(raw) != expected_size:
        refuse(label + '_sha256_mismatch', 'Input does not match the supported game build.')
    return raw

def read_template(filename, expected_sha):
    raw = canonical_text_bytes(BASE / 'templates' / filename, 'template')
    if digest(raw) != expected_sha:
        refuse('template_sha256_mismatch', filename)
    try:
        return raw.decode('utf-8')
    except UnicodeDecodeError as exc:
        refuse('template_encoding_invalid', str(exc))

def load_original_slices(expected_sha):
    path = BASE / 'src' / 'original_slices.py'
    raw = canonical_text_bytes(path, 'source_slice')
    if digest(raw) != expected_sha:
        refuse('source_slice_sha256_mismatch', 'Original parser/rendering slice changed.')
    spec = importlib.util.spec_from_file_location('lss_original_slices', path)
    if spec is None or spec.loader is None:
        refuse('source_slice_load_failed', 'Cannot load original parser/rendering slice.')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module

def parse_pe(image, meta):
    # The input digest was verified before any PE offset is trusted.
    if len(image) < 64 or image[:2] != b'MZ':
        refuse('exe_pe_invalid', 'Missing MZ header.')
    pe = struct.unpack_from('<I', image, 0x3C)[0]
    if pe > len(image) - 24 or image[pe:pe + 4] != b'PE\0\0':
        refuse('exe_pe_invalid', 'Missing PE header.')
    machine, nsec = struct.unpack_from('<HH', image, pe + 4)
    timestamp = struct.unpack_from('<I', image, pe + 8)[0]
    opt_size = struct.unpack_from('<H', image, pe + 20)[0]
    opt = pe + 24
    if machine != 0x14C or not 1 <= nsec <= 96 or opt_size < 60 or opt + opt_size + nsec * 40 > len(image):
        refuse('exe_pe_invalid', 'Unexpected machine or section table.')
    magic = struct.unpack_from('<H', image, opt)[0]
    image_base = struct.unpack_from('<I', image, opt + 28)[0]
    image_size = struct.unpack_from('<I', image, opt + 56)[0]
    if (magic, image_base, timestamp, image_size) != (0x10B, meta['exe_image_base'], meta['exe_timestamp'], meta['exe_size_of_image']):
        refuse('exe_pe_identity_mismatch', 'Unexpected PE32 image identity.')
    sections = []
    for i in range(nsec):
        off = opt + opt_size + i * 40
        name = image[off:off + 8].rstrip(b'\0').decode('ascii', 'strict')
        _vsize, rva, raw_size, raw_ptr = struct.unpack_from('<IIII', image, off + 8)
        if raw_ptr > len(image) or raw_size > len(image) - raw_ptr:
            refuse('exe_pe_invalid', 'Section outside input file.')
        sections.append((name, rva, raw_size, raw_ptr))
    return image_base, sections

def image_bytes(image, image_base, sections, va, length):
    rva = va - image_base
    if rva < 0 or length < 1:
        refuse('profile_range_invalid', 'Negative RVA or empty range.')
    candidates = [(raw_ptr + rva - start, name) for name, start, size, raw_ptr in sections
                  if name == '.text' and start <= rva and rva + length <= start + size]
    if len(candidates) != 1:
        refuse('profile_range_invalid', 'Expected exactly one file-backed .text range.')
    offset, _name = candidates[0]
    return image[offset:offset + length]

def code_byte_rows(code):
    return ['    ' + ', '.join(f'0x{byte:02X}u' for byte in code[offset:offset + 12]) + ','
            for offset in range(0, len(code), 12)]


def code_window_lines(name, code):
    return [f'constexpr unsigned char k{name}[] = {{', *code_byte_rows(code), '};', '']

def hero_editor_windows_header(image, image_base, sections, meta):
    lines = ['#ifndef LSS_LAST_STAND_HERO_EDITOR_WINDOWS_H',
             '#define LSS_LAST_STAND_HERO_EDITOR_WINDOWS_H', '', 'namespace lss::ui {', '']
    for name, window in meta['hero_editor_windows'].items():
        address = int(window['va'], 16)
        code = image_bytes(image, image_base, sections, address, window['length'])
        lines.append(f'constexpr unsigned kNative{name}Va = 0x{address:08X}u;')
        lines.extend(code_window_lines(f'Native{name}Bytes', code))
    lines.extend(['}  // namespace lss::ui', '', '#endif', ''])
    header = '\n'.join(lines).encode('utf-8')
    if digest(header) != meta['hero_editor_windows_sha256']:
        refuse('hero_editor_windows_mismatch', 'Generated hero editor windows differ from the pinned projection.')
    return header

def results_windows_header(image, image_base, sections, meta):
    lines = ['#ifndef LSS_LAST_STAND_RESULTS_WINDOWS_H', '#define LSS_LAST_STAND_RESULTS_WINDOWS_H', '',
             'namespace lss::dow2 {', 'namespace {', '']
    for name, window in meta['results_windows'].items():
        address = int(window['va'], 16)
        code = image_bytes(image, image_base, sections, address, window['length'])
        lines.extend(code_window_lines(name, code))
    lines.extend(['}  // namespace', '}  // namespace lss::dow2', '', '#endif', ''])
    header = '\n'.join(lines).encode('utf-8')
    if digest(header) != meta['results_windows_sha256']:
        refuse('results_windows_mismatch', 'Generated results windows differ from the pinned projection.')
    return header


def preview_windows_header(image, image_base, sections, meta):
    # Initializers let each consumer keep its existing array scope and lifetime.
    lines = ['#ifndef LSS_LAST_STAND_PREVIEW_WINDOWS_H', '#define LSS_LAST_STAND_PREVIEW_WINDOWS_H', '']
    for name, window in meta['preview_windows'].items():
        macro = 'LSS_PREVIEW_' + re.sub(r'(?<!^)(?=[A-Z])', '_', name).upper()
        address = int(window['va'], 16)
        code = image_bytes(image, image_base, sections, address, window['length'])
        lines.append(f'#define {macro} {{ \\')
        lines.extend(row + ' \\' for row in code_byte_rows(code))
        lines.extend(['}', ''])
    lines.extend(['#endif', ''])
    header = '\n'.join(lines).encode('utf-8')
    if digest(header) != meta['preview_windows_sha256']:
        refuse('preview_windows_mismatch', 'Generated preview windows differ from the pinned projection.')
    return header

def emit_game_state(args, meta):
    image = read_pinned(args.exe, 'exe', meta['exe_sha256'], meta['exe_bytes'])
    image_base, sections = parse_pe(image, meta)
    template = read_template('game_state_profile.h.in', meta['game_state_template_sha256'])
    try:
        start = template.index('kSites[SITE_COUNT] = {')
        end = template.index('\n};', start)
    except ValueError:
        refuse('profile_template_invalid', 'Missing site table.')
    body = template[start:end]
    row_re = re.compile(r'\{\s*(SITE_[A-Z0-9_]+)\s*,\s*"([^"]+)"\s*,\s*(0x[0-9A-Fa-f]+)u\s*,\s*'
                        r'(KIND_[A-Z_]+)\s*,\s*(\d+)\s*,\s*"@(SITE_[A-Z0-9_]+)@"\s*,\s*'
                        r'(0x[0-9A-Fa-f]+u|0)\s*\}', re.S)
    rows = list(row_re.finditer(body))
    if len(rows) != meta['game_state_sites']:
        refuse('profile_template_invalid', 'Unexpected site count.')
    seen = set()
    replacements = {}
    byte_count = 0
    targets = 0
    for m in rows:
        ident, _name, address, _kind, n, marker, target_text = m.groups()
        if ident != marker or ident in seen:
            refuse('profile_template_invalid', 'Duplicate or mismatched site marker.')
        seen.add(ident)
        va, n = int(address, 16), int(n)
        data = image_bytes(image, image_base, sections, va, n)
        byte_count += len(data)
        target = 0 if target_text == '0' else int(target_text[:-1], 16)
        if target:
            targets += 1
            predicted = None
            if data[0] == 0xE8 and len(data) >= 5:
                predicted = va + 5 + int.from_bytes(data[1:5], 'little', signed=True)
            elif len(data) >= 2 and 0x70 <= data[-2] <= 0x7F:
                predicted = va + len(data) + int.from_bytes(data[-1:], 'little', signed=True)
            if predicted != target:
                refuse('profile_target_mismatch', ident)
        replacements['@' + ident + '@'] = ' '.join(f'{b:02x}' for b in data)
    if byte_count != meta['game_state_site_bytes'] or targets != meta['game_state_nonzero_targets']:
        refuse('profile_template_invalid', 'Unexpected byte or target count.')
    wm = re.search(r'\bkWrapperVa\s*=\s*(0x[0-9A-Fa-f]+)u\s*;', template)
    if not wm:
        refuse('profile_template_invalid', 'Missing wrapper VA.')
    wrapper = image_bytes(image, image_base, sections, int(wm.group(1), 16), meta['game_state_wrapper_bytes'])
    replacements['@WRAPPER_BYTES@'] = ' '.join(f'{b:02x}' for b in wrapper)
    output = template
    for marker, value in replacements.items():
        if output.count(marker) != 1:
            refuse('profile_template_invalid', 'Missing or duplicate ' + marker)
        output = output.replace(marker, value)
    if re.search(r'@(?:SITE_[A-Z0-9_]+|WRAPPER_BYTES)@', output):
        refuse('profile_template_invalid', 'Unfilled marker remains.')
    data = output.encode('utf-8')
    if digest(data) != meta['game_state_projection_sha256']:
        refuse('profile_projection_mismatch', 'Generated declarations differ from the pinned projection.')
    editor_windows = hero_editor_windows_header(image, image_base, sections, meta)
    results_windows = results_windows_header(image, image_base, sections, meta)
    preview_windows = preview_windows_header(image, image_base, sections, meta)
    receipt = {'kind': 'game_state', 'input_exe_sha256': meta['exe_sha256'], 'sites': len(rows),
               'site_bytes': byte_count, 'wrapper_bytes': len(wrapper), 'checked_nonzero_targets': targets,
               'profile_sha256': digest(data), 'input_role': 'user_supplied_read_only'}
    files = {'build_profile.h': data, 'last_stand_hero_editor_windows.h': editor_windows,
             'last_stand_results_windows.h': results_windows,
             'last_stand_preview_windows.h': preview_windows,
             'game_state_receipt.json': receipt_bytes(receipt)}
    return files, {**receipt, 'hero_editor_windows_sha256': digest(editor_windows),
                   'results_windows_sha256': digest(results_windows),
                   'preview_windows_sha256': digest(preview_windows)}

def receipt_bytes(receipt):
    return (json.dumps(receipt, indent=2, sort_keys=True) + '\n').encode('utf-8')

def derive_records(rb2, meta, original):
    heroes = []
    roster = []
    tokens = []
    for h in meta['heroes']:
        p, key, race, offset = h['page'], h['hero'], h['race'], h['offset']
        if offset < 4 or offset + 64 > len(rb2):
            refuse('rb2_record_invalid', 'Hero offset outside RB2.')
        n = int.from_bytes(rb2[offset - 4:offset], 'little')
        if not 6 <= n <= 64 or offset + n > len(rb2):
            refuse('rb2_record_invalid', 'Hero identifier has an invalid length.')
        try:
            sbp = rb2[offset:offset+n].decode('ascii')
        except UnicodeDecodeError:
            refuse('rb2_record_invalid', 'Hero identifier is not ASCII.')
        if not sbp.startswith('sbps\\core\\' + race + '\\survive\\'):
            refuse('rb2_record_invalid', 'Hero identifier has an unexpected race prefix.')
        heroes.append((p, key, race, sbp, offset))
        roster.append((p, key, sbp))
        tokens.append(h['session_token'])
    if [h[0] for h in heroes] != list(range(8)):
        refuse('metadata_invalid', 'Hero pages are not ordered 0–7.')
    original.HEROES = heroes
    original.ROSTER = roster
    original.SESSION_HERO_TOKENS = tuple(tokens)

def stock_prestige_rewards(rb2, original, rank_count):
    # In the pinned RB2 each hero ends with the three framed reward paths.
    rewards = {}
    for page, hero, _race, sbp, offset in original.HEROES:
        end = rb2.find(b'sbps\\', offset + len(sbp))
        if end < 0:
            refuse('rb2_prestige_boundary', hero)
        paths = original.strings_in(rb2[offset:end - 4])[-rank_count:]
        if len(paths) != rank_count or any(
            not path.startswith('wargear\\') or path.rsplit('\\', 1)[-1] != f'point_booster_{rank}'
            for rank, path in enumerate(paths, 1)
        ):
            refuse('rb2_prestige_rewards', hero)
        rewards[page] = paths
    return rewards

def runtime_header(table, meta, original, receiver, prestige_rewards):
    lines = table.decode('utf-8').split('\n')
    head = json.loads(lines[0])
    body = '\n'.join(lines[1:]).encode('utf-8')
    for key in ('authority', 'consumer', 'counts', 'entry_fields', 'table_sha256'):
        if not head.get(key):
            refuse('bridge_invalid', 'Missing field ' + key)
    if digest(body) != head['table_sha256']:
        refuse('bridge_invalid', 'Body digest mismatch.')
    entries = {}
    for line in lines[1:]:
        if line.strip():
            entry = json.loads(line)
            if entry['ordinal'] in entries:
                refuse('bridge_invalid', 'Duplicate ordinal.')
            entries[entry['ordinal']] = entry
    mapped, max_ordinal = original.configured_use_mapping(entries)
    hero_rows = ['    [%s] = { page = %d, sbp = %s },' %
                 (original.lua_quote(original.SESSION_HERO_TOKENS[p]), p, original.lua_quote(sbp))
                 for p, _key, sbp in original.ROSTER]
    item_rows = []
    for ordinal in sorted(mapped):
        entry = mapped[ordinal]
        item_rows.append('    [%d] = { page = %d, hero_token = %s, level = %d, blueprint = %s },' %
                         (ordinal, entry['page'], original.lua_quote(entry['hero_token']), entry['level'], original.lua_quote(entry['blueprint'])))
    for ordinal, entry in sorted(entries.items()):
        if entry['list'] != 1:
            continue
        page, rank = entry['page'], entry['group']
        if entry['slot'] != 0 or not 1 <= rank <= len(prestige_rewards[page]):
            refuse('rb2_prestige_ordinal', str(ordinal))
        item_rows.append('    [%d] = { page = %d, hero_token = %s, level = 0, host_only = true, blueprint = %s },' %
                         (ordinal, page, original.lua_quote(original.SESSION_HERO_TOKENS[page]),
                          original.lua_quote(prestige_rewards[page][rank - 1])))
    replacements = {'@TABLE_NAME@': meta['bridge_basename'], '@TABLE_SHA256@': digest(table),
                    '@HERO_ROWS@': '\n'.join(hero_rows), '@ITEM_ROWS@': '\n'.join(item_rows),
                    '@MAX_ORDINAL@': str(max_ordinal)}
    script = receiver
    for key, value in replacements.items():
        if script.count(key) != 1:
            refuse('receiver_template_invalid', 'Missing or duplicate ' + key)
        script = script.replace(key, value)
    if any(key in script for key in replacements):
        refuse('receiver_template_invalid', 'Unfilled placeholder remains.')
    script = script.replace('\r\n', '\n').replace('\n', '\r\n')
    try:
        script.encode('ascii')
    except UnicodeEncodeError:
        refuse('receiver_template_invalid', 'Receiver is not ASCII.')
    if not script.endswith('\r\n'):
        refuse('receiver_template_invalid', 'Receiver must end with CRLF.')
    out = ['// Generated by scripts/game_inputs/src/generate_inputs.py; do not edit.',
           '// Source: %s sha256=%s' % (meta['bridge_basename'], digest(table)),
           '#pragma once', '#include <stddef.h>', '', 'static const char kConfiguredLoadoutScar[] =']
    out.extend('    %s' % json.dumps(line, ensure_ascii=True) for line in script.splitlines(True))
    out.extend(['    ;', 'static const size_t kConfiguredLoadoutScarSize = sizeof(kConfiguredLoadoutScar) - 1;', ''])
    return '\r\n'.join(out).encode('ascii')

def emit_loadout(args, meta):
    rb2 = read_pinned(args.rb2, 'rb2', meta['rb2_sha256'], meta['rb2_bytes'])
    original = load_original_slices(meta['original_slices_sha256'])
    receiver = read_template('configured_receiver.scar.in', meta['receiver_template_sha256'])
    derive_records(rb2, meta, original)
    try:
        heroes = original.load_heroes(args.rb2)
        bitmap = bytes.fromhex(meta['witness_bitmap_hex'])
        if len(bitmap) != 31 or digest(bitmap) != meta['witness_bitmap_sha256']:
            refuse('metadata_invalid', 'Witness bitmap does not match its pin.')
        rows, shapes = [], {}
        for hero in heroes:
            pools = [hero['defaults']] + hero['levels']
            shapes[hero['hero']] = [len(pool) for pool in pools]
            for group, pool in enumerate(pools):
                for slot, bp in enumerate(pool):
                    n = len(rows)
                    if n >= meta['witness_total']:
                        refuse('rb2_shape_mismatch', 'Too many mapped catalogue rows.')
                    rows.append({'ordinal': n, 'page': hero['page'], 'hero': hero['hero'], 'race': hero['race'],
                                 'list': 0, 'group': group, 'slot': slot, 'blueprint': bp, 'refusal': None,
                                 'level': group, 'witness': bool(bitmap[n // 8] & (1 << (n % 8)))})
        if len(rows) != meta['witness_total'] or sum(bool(r['witness']) for r in rows) != meta['witness_true']:
            refuse('rb2_shape_mismatch', 'Unexpected mapped-row or witness census.')
        for hero in heroes:
            for group in range(1, meta['list1_groups_per_page'] + 1):
                rows.append({'ordinal': len(rows), 'page': hero['page'], 'hero': hero['hero'], 'race': hero['race'],
                             'list': 1, 'group': group, 'slot': 0, 'blueprint': None,
                             'refusal': 'catalogue_list_unmapped', 'level': None, 'witness': None})
        if len(rows) != 272:
            refuse('rb2_shape_mismatch', 'Unexpected complete catalogue size.')
        rb2_note = {'path': 'simulation/attrib/attribmegabinary.rb2', 'sha256': digest(rb2), 'bytes': len(rb2),
                    'extracted_by': 'GameAttrib.sga'}
        witness = {'hit': meta['witness_true'], 'total': meta['witness_total']}
        header = original.header_for(rows, shapes, witness, {'table_sha256': meta['art_body_sha256']}, rb2_note)
        table = original.render(header, rows).encode('utf-8')
        body = table.split(b'\n', 1)[1]
        if digest(body) != meta['bridge_body_sha256'] or digest(table) != meta['bridge_sha256']:
            refuse('bridge_projection_mismatch', 'Generated bridge differs from the pinned compatibility result.')
        prestige = stock_prestige_rewards(rb2, original, meta['list1_groups_per_page'])
        configured = runtime_header(table, meta, original, receiver, prestige)
        if digest(configured) != meta['loadout_header_sha256']:
            refuse('header_projection_mismatch', 'Generated receiver differs from the pinned compatibility result.')
    except original.Refusal as exc:
        refuse(exc.name, exc.detail)
    receipt = {'kind': 'mission_loadout', 'input_rb2_sha256': meta['rb2_sha256'], 'mapped_rows': 248,
               'unmapped_rows': 24, 'host_prestige_rows': sum(map(len, prestige.values())),
               'witness_true': 160, 'witness_total': 248,
               'fresh_art_witness_performed': False, 'witness_origin': 'pinned_catalogue_bitmap',
               'bridge_body_sha256': digest(body), 'bridge_sha256': digest(table),
               'configured_header_sha256': digest(configured), 'input_role': 'user_supplied_read_only'}
    return {meta['bridge_basename']: table, 'configured_loadout_scar.h': configured,
            'mission_loadout_receipt.json': receipt_bytes(receipt)}, receipt

def write_outputs(directory, files, protected):
    root = Path(directory).resolve()
    protected = {Path(p).resolve() for p in protected}
    for name, content in files.items():
        if Path(name).name != name:
            refuse('output_invalid', 'Output names must be basenames.')
        dest = root / name
        if dest in protected or dest.is_symlink():
            refuse('output_invalid', 'Output would overwrite a protected input or symlink.')
        if dest.exists():
            if not dest.is_file() or dest.read_bytes() != content:
                refuse('output_conflict', 'Existing output differs: ' + name)
    root.mkdir(parents=True, exist_ok=True)
    for name, content in files.items():
        dest = root / name
        if not dest.exists():
            try:
                with dest.open('xb') as f:
                    f.write(content)
            except FileExistsError:
                refuse('output_conflict', 'Output appeared concurrently: ' + name)

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--metadata', default=str(BASE / 'metadata' / 'compatibility.json'))
    sp = ap.add_subparsers(dest='command', required=True)
    ob = sp.add_parser('game_state')
    ob.add_argument('--exe', required=True)
    ob.add_argument('--out-dir', required=True)
    so = sp.add_parser('mission_loadout')
    so.add_argument('--rb2', required=True)
    so.add_argument('--out-dir', required=True)
    args = ap.parse_args()
    try:
        meta = load_compat(args.metadata)
        if args.command == 'game_state':
            files, receipt = emit_game_state(args, meta)
            protected = [args.exe, args.metadata]
        else:
            files, receipt = emit_loadout(args, meta)
            protected = [args.rb2, args.metadata]
        write_outputs(args.out_dir, files, protected)
        print(json.dumps({'status': 'OK', **receipt}, sort_keys=True))
        return 0
    except Refused as exc:
        print(json.dumps({'status': 'REFUSED', 'reason': exc.name, 'detail': exc.detail}, sort_keys=True), file=sys.stderr)
        return 2
    except (OSError, ValueError, KeyError, struct.error) as exc:
        print(json.dumps({'status': 'REFUSED', 'reason': 'input_or_output_error', 'detail': str(exc)}, sort_keys=True), file=sys.stderr)
        return 2

if __name__ == '__main__':
    raise SystemExit(main())
