"""Project-authored release-base changes applied to caller-owned derived inputs.

Only the dependency closure of patch_product_start_tooltip is retained.
Native arrow bodies are supplied dynamically by lobby_slot_arrows.
"""
from __future__ import annotations

import struct

from . import lobby_slot_arrows, party_panel_interactions as avm
from ui.codec.gfx_codec import (
    ACTION_FUNCS, BitReader, Movie, decode_matrix, emit_long_tag, encode_matrix, encode_rect,
    find_function_actions, iter_actions, make_tag, sprite_children,
)
from .lobby_base_layout import (
    enc_define_function2, enc_push, reg, number, literal, call_function, call_function_actions,
    if_true, sha256,
)
from .lobby_level_dropdown_skin import (
    bake_accepted_arrow, compact_level_rows, route_private_level_rows, CAPTION_WIDTH,
)


PRODUCT_INPUT_SIZE = 80860


PRODUCT_INPUT_SHA256 = "CBA61F969AC7A7B47AC440604525EFE1675B1049943A0A6CDDC67A7633E2ECE7"


PRODUCT_PREVIEW_INPUT_MATRIX = bytes.fromhex('c5 33 d2 99 e9 3c 22 da 0d e0')


PRODUCT_PREVIEW_TARGET_TX = 3865


PRODUCT_SLOT_ARROW_IDS = {'shape_up': 600, 'shape_over': 601, 'shape_down': 602,
                           'button': 603, 'wrapper': 604}


PRODUCT_SLOT_KIND_CAPTION_CHAR = 605


PRODUCT_SLOT_KIND_CAPTION_WIDTH_PX = 88


PRODUCT_SLOT_KIND_CAPTION_RECT_TWIPS = (
    0, PRODUCT_SLOT_KIND_CAPTION_WIDTH_PX * 20, 0, 640)


PRODUCT_SLOT_KIND_ARROW_GAP_PX = 4


PRODUCT_SLOT_KIND_ARROW_SIZE_PX = 32
PRODUCT_SLOT_KIND_HALF_WIDTH_PX = (PRODUCT_SLOT_KIND_ARROW_SIZE_PX +
                                  PRODUCT_SLOT_KIND_ARROW_GAP_PX + PRODUCT_SLOT_KIND_CAPTION_WIDTH_PX // 2)


PRODUCT_SLOT_KIND_CENTER_OFFSET_PX = -24


PRODUCT_SLOT_ARROW_EXPORT = 'lss_slot_kind_arrow'


PRODUCT_SLOT_ARROW_OFFSTAGE = (-100000, -100000)


PRODUCT_SLOT_ARROW_PLACEMENTS = (
    ('ai1kindprev', 34, 'arrow', 0, -1),
    ('ai1kindcaption', 35, 'caption', 0, 0),
    ('ai1kindnext', 36, 'arrow', 0, 1),
    ('ai2kindprev', 37, 'arrow', 1, -1),
    ('ai2kindcaption', 38, 'caption', 1, 0),
    ('ai2kindnext', 39, 'arrow', 1, 1),
)


INFO_SPRITE_ID = 180


NATIVE_DROPDOWN_LABEL_CHAR = 177


CHARACTER_DEFINITION_TAG_CODES = {
    2, 6, 7, 10, 11, 14, 20, 21, 22, 32, 33, 34, 35, 36, 37, 39, 46, 48, 60, 73,
    75, 82, 83, 87, 1001, 1003, 1004, 1005, 1007, 1009, 1011, 1012, 1013, 1016,
    1017, 1019, 1022, 1024, 1025, 1026, 1027, 1028, 1029, 1033, 1034, 1038, 1039,
    1040, 1043, 1048, 1049, 1050, 1053, 1054,
}


NATIVE_DROPDOWN_LABEL_RECT_TWIPS = (-40, 7906, -40, 683)


NATIVE_DROPDOWN_LABEL_FONT_ID = 97


NATIVE_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS = 480


SLOT_CONTROL_SCALE_Y = 38011


SLOT_CONTROL_SPECS = (
    {'name': 'ai1kinddropdown', 'callback': 'OnSelectAi1Kind', 'function': 'SelAi1KindCB',
     'depth': 11, 'tx': 24623, 'ty': 2990, 'scale_y': SLOT_CONTROL_SCALE_Y, 'index': 2,
     'character': 291, 'row_symbol': 'list_item2_readable'},
    {'name': 'ai2kinddropdown', 'callback': 'OnSelectAi2Kind', 'function': 'SelAi2KindCB',
     'depth': 10, 'tx': 24623, 'ty': 5746, 'scale_y': SLOT_CONTROL_SCALE_Y, 'index': 3,
     'character': 291, 'row_symbol': 'list_item2_readable'},
)


ADD2, CALLFUNC, CALLMETHOD, GETMEMBER, GETVAR = 0x47, 0x3D, 0x52, 0x4E, 0x1C


IF, LESS2, NEWOBJ, NOT, POP = 0x9D, 0x48, 0x40, 0x12, 0x17


def set_start_text(value: str) -> bytes:
    # last_stand_btns.start_search.text_txt.text = value
    return (enc_push([literal('last_stand_btns')]) + bytes([GETVAR])
            + enc_push([literal('start_search')]) + bytes([GETMEMBER])
            + enc_push([literal('text_txt')]) + bytes([GETMEMBER])
            + enc_push([literal('text'), literal(value)]) + bytes([0x4F]))


def selected_global_mode_is(item: int) -> bytes:
    """Compare the movie's registered global selector with one product mode item."""
    return (enc_push([number(0), literal('g_dropDownBoxes')]) + bytes([GETVAR])
            + enc_push([number(1)]) + bytes([GETMEMBER])
            + enc_push([literal('GetSelectedItem')]) + bytes([CALLMETHOD])
            + enc_push([number(item)]) + bytes([0x49]))


LOCAL_LAST_STAND_DESCRIPTION = (
    'Face relentless waves of enemies, alone or alongside your companions. '
    'Hold your ground and fight to the last. How long will you survive?'
)


LOCAL_DESCRIPTION_INSTANCE_NAME = 'lss_description_tf'


NATIVE_DESCRIPTION_CACHE = '_lss_native_description'


NATIVE_DESCRIPTION_CACHED = '_lss_native_description_captured'


LOCALE_RECEIVER = 'Receive_LssLocalizedText'


LOCALE_FIELDS = (
    '_lss_localized_description', '_lss_localized_start', '_lss_tooltip_local_start',
    *avm.COMPANION_HINT_FIELDS,
)


LOCAL_START_TOOLTIP = 'Start a match on the selected map.'


def last_stand_description_field() -> bytes:
    """Resolve the specifically named native description EditText in the info clip."""
    return (enc_push([literal('last_stand_info_mc')]) + bytes([GETVAR])
            + enc_push([literal(LOCAL_DESCRIPTION_INSTANCE_NAME)]) + bytes([GETMEMBER]))


def last_stand_description_member(name: str) -> bytes:
    return (enc_push([literal('last_stand_info_mc')]) + bytes([GETVAR])
            + enc_push([literal(name)]) + bytes([GETMEMBER]))


def set_last_stand_description_panel_member(name: str, value: bytes) -> bytes:
    return (enc_push([literal('last_stand_info_mc')]) + bytes([GETVAR])
            + enc_push([literal(name)]) + value + bytes([0x4F]))


def guarded_description_field(body: bytes) -> bytes:
    """Skip description access safely when the native panel or measured field is absent."""
    field_guard = (last_stand_description_field() + bytes([NOT])
                   + if_true(body) + body)
    panel_guard = (enc_push([literal('last_stand_info_mc')]) + bytes([GETVAR, NOT])
                   + if_true(field_guard) + field_guard)
    return panel_guard


def local_description_write() -> bytes:
    """Capture the localized native copy once, then show the shared local-mode copy."""
    capture = (
        set_last_stand_description_panel_member(
            NATIVE_DESCRIPTION_CACHE,
            last_stand_description_field()
            + enc_push([literal('text')]) + bytes([GETMEMBER]))
        + set_last_stand_description_panel_member(NATIVE_DESCRIPTION_CACHED,
                                                  enc_push([number(1)]))
    )
    capture_only_if_needed = (last_stand_description_member(NATIVE_DESCRIPTION_CACHED)
                              + if_true(capture) + capture)
    write_local = (last_stand_description_field() + enc_push([literal('text'),
                                                              literal(LOCAL_LAST_STAND_DESCRIPTION)])
                   + bytes([0x4F]))
    localized = last_stand_description_member(LOCALE_FIELDS[0])
    write_cached = (last_stand_description_field() + enc_push([literal('text')]) +
                    localized + bytes([0x4F]))
    return guarded_description_field(capture_only_if_needed + write_local +
                                     _as_if_true(_as_nonempty_string(localized), write_cached))


def native_description_restore() -> bytes:
    """Restore the exact per-movie native/localized copy after a local-mode visit."""
    restore = (last_stand_description_field() + enc_push([literal('text')])
               + last_stand_description_member(NATIVE_DESCRIPTION_CACHE)
               + bytes([0x4F]))
    restore_if_cached = (last_stand_description_member(NATIVE_DESCRIPTION_CACHED)
                         + bytes([NOT]) + if_true(guarded_description_field(restore))
                         + guarded_description_field(restore))
    return (enc_push([literal('last_stand_info_mc')]) + bytes([GETVAR, NOT])
            + if_true(restore_if_cached) + restore_if_cached)


def product_start_tooltip_write(description: str) -> bytes:
    """Use the owned locale packet only for local mode; native tooltip keys stay native."""
    start = _as_member(_as_global('last_stand_btns'), 'start_search')
    fallback = _as_set_member(start, 'tooltip_description', enc_push([literal(description)]))
    if description != LOCAL_START_TOOLTIP:
        return fallback
    panel = _as_global('last_stand_info_mc')
    cached = _as_member(panel, LOCALE_FIELDS[2])
    use_cached = _as_set_member(start, 'tooltip_description', cached)
    return fallback + _as_if_true(_as_defined(panel),
                                  _as_if_true(_as_nonempty_string(cached), use_cached))


def patch_local_description_instance_name(data: bytes) -> tuple[bytes, dict]:
    """Name only the pinned native EditText placement so AVM1 can address it directly."""
    mv = Movie(data, 'accepted product input')
    panels = [sp for sp in mv.sprites()
              if struct.unpack_from('<H', data, sp.body)[0] == 180]
    if len(panels) != 1:
        raise SystemExit(f'expected one native info sprite 180, found {len(panels)}')
    panel = panels[0]
    children = sprite_children(data, panel)
    target_indexes = []
    for index, child in enumerate(children):
        if child.code != 26 or child.len < 5:
            continue
        flags = data[child.body]
        if not flags & 0x02:
            continue
        depth = struct.unpack_from('<H', data, child.body + 1)[0]
        character = struct.unpack_from('<H', data, child.body + 3)[0]
        if (depth, character) == (33, 179):
            target_indexes.append(index)
    if len(target_indexes) != 1:
        raise SystemExit('expected one PlaceObject2 for native description char 179 at depth 33; '
                         f'found {len(target_indexes)}')
    target_index = target_indexes[0]
    target = children[target_index]
    expected_raw_sha256 = '81C836E3B00ECB97D2B23823D894D835F92CE321A872A3D6D61D295CE3B724D1'
    if len(target.raw) != 11 or sha256(target.raw) != expected_raw_sha256:
        raise SystemExit('the native description placement no longer matches its pinned flags, '
                         'depth, character and matrix bytes')
    name = LOCAL_DESCRIPTION_INSTANCE_NAME.encode('ascii')
    if not name or len(name) > 255 or name + b'\x00' in data:
        raise SystemExit('the native description instance name is invalid or already present')

    original_body = data[target.body:target.body + target.len]
    renamed_body = bytes([original_body[0] | 0x20]) + original_body[1:] + name + b'\x00'
    renamed_tag = make_tag(26, renamed_body)
    panel_body = (data[panel.body:target.off] + renamed_tag
                  + data[target.body + target.len:panel.body + panel.len])
    renamed_panel_tag = make_tag(39, panel_body)
    out = bytearray(data[:panel.off] + renamed_panel_tag
                    + data[panel.off + len(panel.raw):])
    if struct.unpack_from('<I', data, 4)[0] != len(data):
        raise SystemExit('the accepted input FileLength no longer matches its bytes')
    struct.pack_into('<I', out, 4, len(out))

    parsed = Movie(bytes(out), 'named native description field')
    if len(parsed.tags) != len(mv.tags) or parsed.file_length != len(out):
        raise SystemExit('naming the description field changed the top-level tag count or FileLength')
    changed_top_level = [i for i, (before, after) in enumerate(zip(mv.tags, parsed.tags))
                         if before.raw != after.raw]
    panel_top_index = next(i for i, tag in enumerate(mv.tags) if tag is panel)
    if changed_top_level != [panel_top_index]:
        raise SystemExit('naming the description field changed top-level tags outside sprite 180: '
                         f'{changed_top_level}')
    renamed_panels = [sp for sp in parsed.sprites()
                      if struct.unpack_from('<H', out, sp.body)[0] == 180]
    if len(renamed_panels) != 1:
        raise SystemExit('sprite 180 became absent or ambiguous after its bounded edit')
    renamed_children = sprite_children(bytes(out), renamed_panels[0])
    if len(renamed_children) != len(children):
        raise SystemExit('naming the description field changed the panel child tag count')
    for index, (before, after) in enumerate(zip(children, renamed_children)):
        if index == target_index:
            if after.raw != renamed_tag:
                raise SystemExit('the named description placement did not round-trip exactly')
        elif before.raw != after.raw:
            raise SystemExit(f'naming the description field changed panel child tag {index}')
    expected_body = renamed_body
    if (expected_body[0] != 0x26 or expected_body[1:9] != original_body[1:]
            or expected_body[9:] != name + b'\x00'):
        raise SystemExit('the description placement changed a field other than HasName/name')
    return bytes(out), {
        'property': f'last_stand_info_mc.{LOCAL_DESCRIPTION_INSTANCE_NAME}.text',
        'sprite_id': 180, 'sprite_tag_offset_before': panel.off,
        'placement_tag_offset_before': target.off, 'placement_tag_hex_before': target.raw.hex(),
        'placement_tag_hex_after': renamed_tag.hex(), 'flags_before': '0x06',
        'flags_after': '0x26', 'depth': 33, 'character_id': 179,
        'depth_character_matrix_bytes_preserved': True,
        'other_panel_children_preserved': True,
        'other_top_level_tags_preserved': True,
        'delta_bytes': len(out) - len(data),
    }


def patch_product_map_preview_x(data: bytes) -> tuple[bytes, dict]:
    """Centre the accepted product's existing map-thumbnail placement in its map selector."""
    mv = Movie(data, 'accepted product input with named description field')
    panels = [sp for sp in mv.sprites()
              if struct.unpack_from('<H', data, sp.body)[0] == 180]
    if len(panels) != 1:
        raise SystemExit(f'expected one product info sprite 180, found {len(panels)}')
    panel = panels[0]
    children = sprite_children(data, panel)
    preview_hits = []
    for index, child in enumerate(children):
        if child.code != 26 or child.len != 32:
            continue
        body = data[child.body:child.body + child.len]
        if len(body) < 15:
            continue
        depth = struct.unpack_from('<H', body, 1)[0]
        character = struct.unpack_from('<H', body, 3)[0]
        if (depth, character) == (2, 162):
            preview_hits.append((index, child, body))
    if len(preview_hits) != 1:
        raise SystemExit('expected one map preview PlaceObject2 at depth 2 / char 162; '
                         f'found {len(preview_hits)}')
    preview_index, preview, body = preview_hits[0]
    if (body[0] != 0x26 or body[15:] != b'map_thumbnail_mc\x00' or
            len(body) != 32):
        raise SystemExit('the product map preview no longer matches its pinned flags/name/body')
    matrix_bytes = body[5:15]
    if matrix_bytes != PRODUCT_PREVIEW_INPUT_MATRIX:
        raise SystemExit('the product map preview matrix no longer matches its pinned tx=1115 input')
    matrix, matrix_len = decode_matrix(matrix_bytes, 0)
    expected_matrix = {'scale_x': 39401, 'scale_y': 39401, 'rot0': 0, 'rot1': 0,
                       'tx': 1115, 'ty': 8414}
    if matrix_len != len(PRODUCT_PREVIEW_INPUT_MATRIX) or matrix != expected_matrix:
        raise SystemExit(f'the product preview matrix fields moved: {matrix}')

    moved_matrix = encode_matrix(dict(matrix, tx=PRODUCT_PREVIEW_TARGET_TX))
    if len(moved_matrix) != len(matrix_bytes):
        raise SystemExit('centering the product preview would change its matrix length')
    moved_fields, moved_len = decode_matrix(moved_matrix, 0)
    expected_fields = dict(expected_matrix, tx=PRODUCT_PREVIEW_TARGET_TX)
    if moved_len != matrix_len or moved_fields != expected_fields:
        raise SystemExit(f'the product preview re-encoding changed fields beyond tx: {moved_fields}')

    new_body = bytearray(body)
    new_body[5:15] = moved_matrix
    if new_body[:5] != body[:5] or new_body[15:] != body[15:]:
        raise SystemExit('centering the preview changed placement fields outside its MATRIX')
    new_preview_tag = emit_long_tag(26, bytes(new_body))
    if len(new_preview_tag) != len(preview.raw):
        raise SystemExit('centering the product preview changed the placement tag length')

    panel_body = (data[panel.body:preview.off] + new_preview_tag
                  + data[preview.body + preview.len:panel.body + panel.len])
    new_panel_tag = make_tag(39, panel_body)
    out = bytes(data[:panel.off] + new_panel_tag +
                data[panel.off + len(panel.raw):])
    if len(out) != len(data) or out[:panel.off] != data[:panel.off] or \
            out[panel.off + len(new_panel_tag):] != data[panel.off + len(panel.raw):]:
        raise SystemExit('the product preview edit changed bytes outside the existing panel tag')

    parsed = Movie(out, 'product input with centred map preview')
    if parsed.file_length != len(out) or len(parsed.tags) != len(mv.tags):
        raise SystemExit('centering the product preview changed FileLength or top-level tag count')
    changed_top_level = [i for i, (before, after) in enumerate(zip(mv.tags, parsed.tags))
                         if before.raw != after.raw or before.code != after.code]
    panel_top_index = next(i for i, tag in enumerate(mv.tags) if tag is panel)
    if changed_top_level != [panel_top_index]:
        raise SystemExit('centering the product preview changed top-level tags outside sprite 180: '
                         f'{changed_top_level}')
    new_panels = [sp for sp in parsed.sprites()
                  if struct.unpack_from('<H', out, sp.body)[0] == 180]
    if len(new_panels) != 1:
        raise SystemExit('sprite 180 became absent or ambiguous after the preview edit')
    new_children = sprite_children(out, new_panels[0])
    if len(new_children) != len(children):
        raise SystemExit('centering the product preview changed the panel child count')
    for index, (before, after) in enumerate(zip(children, new_children)):
        if index == preview_index:
            if after.raw != new_preview_tag:
                raise SystemExit('the centered map preview placement did not round-trip exactly')
        elif before.raw != after.raw:
            raise SystemExit(f'centering the preview changed panel child tag {index}')
    return out, {
        'sprite_id': 180, 'placement_tag_offset_before': preview.off,
        'placement_tag_hex_before': preview.raw.hex(),
        'placement_tag_hex_after': new_preview_tag.hex(),
        'character_id': 162, 'depth': 2, 'instance_name': 'map_thumbnail_mc',
        'matrix_before': matrix, 'matrix_after': moved_fields,
        'matrix_bytes_before': matrix_bytes.hex(' '),
        'matrix_bytes_after': moved_matrix.hex(' '),
        'only_matrix_tx_changed': True,
        'other_panel_children_preserved': True,
        'other_top_level_tags_preserved': True,
        'delta_bytes': len(out) - len(data),
    }


def product_slot_arrow_placement(name: str, depth: int, character: int,
                                 *, scale_x: int = 65536, scale_y: int = 65536) -> bytes:
    tx, ty = PRODUCT_SLOT_ARROW_OFFSTAGE
    matrix = encode_matrix({'scale_x': scale_x, 'scale_y': scale_y,
                            'rot0': 0, 'rot1': 0, 'tx': tx, 'ty': ty})
    return emit_long_tag(26, b'\x26' + struct.pack('<HH', depth, character) + matrix +
                         name.encode('ascii') + b'\x00')


def product_slot_kind_caption_definition(data: bytes, mv: Movie) -> bytes:
    """Clone only the native dropdown text field, with zero-origin bounds for direct alignment."""
    labels = [tag for tag in mv.tags if tag.code == 37 and
              struct.unpack_from('<H', data, tag.body)[0] == NATIVE_DROPDOWN_LABEL_CHAR]
    if len(labels) != 1:
        raise SystemExit('the native dropdown text field is no longer unique')
    label = labels[0]
    body = data[label.body:label.body + label.len]
    br = BitReader(body, 2)
    nbits = br.u(5)
    rect_values = tuple(br.s(nbits) for _ in range(4))
    br.align()
    rect_end = br.byte
    if rect_values != NATIVE_DROPDOWN_LABEL_RECT_TWIPS:
        raise SystemExit(f'native dropdown text field bounds moved: {rect_values}')
    flags = struct.unpack_from('<H', body, rect_end)[0]
    font_id, font_height = struct.unpack_from('<HH', body, rect_end + 2)
    if (flags != 0x318D or font_id != NATIVE_DROPDOWN_LABEL_FONT_ID or
            font_height != NATIVE_DROPDOWN_LABEL_FONT_HEIGHT_TWIPS):
        raise SystemExit('native dropdown text field flags/font metrics moved')
    rect = encode_rect(*PRODUCT_SLOT_KIND_CAPTION_RECT_TWIPS)
    if len(rect) == 0:
        raise SystemExit('the slot-kind caption bounds could not be encoded')
    clone = bytearray(body[:2] + rect + body[rect_end:])
    struct.pack_into('<H', clone, 0, PRODUCT_SLOT_KIND_CAPTION_CHAR)
    if clone[2 + len(rect):] != body[rect_end:]:
        raise SystemExit('the slot-kind caption clone changed native text-field attributes')
    return emit_long_tag(37, bytes(clone))


def patch_product_slot_kind_arrow_assets(data: bytes, hero: bytes) -> tuple[bytes, dict]:
    """Add the bounded native arrow closure and six named, offstage panel placements."""
    mv = Movie(data, 'accepted product input before slot-kind arrow assets')
    ids = tuple(PRODUCT_SLOT_ARROW_IDS.values()) + (PRODUCT_SLOT_KIND_CAPTION_CHAR,)
    if len(set(ids)) != len(ids) or any(not 1 <= value <= 0xFFFF for value in ids):
        raise SystemExit('the private slot-arrow character IDs are invalid')
    used = {struct.unpack_from('<H', data, tag.body)[0] for tag in mv.tags
            if tag.code in CHARACTER_DEFINITION_TAG_CODES and tag.len >= 2}
    if used.intersection(ids):
        raise SystemExit('a private slot-arrow character ID is already used in the product movie')
    names = [PRODUCT_SLOT_ARROW_EXPORT] + [row[0] for row in PRODUCT_SLOT_ARROW_PLACEMENTS]
    if any(name.encode('ascii') + b'\x00' in data for name in names):
        raise SystemExit('a private slot-arrow export or panel instance name already exists')

    # The four native bodies come from this run's owned, pinned HERO original.
    arrow_tags, arrow_source_facts = lobby_slot_arrows.derive_from_owned_hero(hero)
    shape_tags = arrow_tags[:3]
    button_tag = arrow_tags[3]
    caption_tag = product_slot_kind_caption_definition(data, mv)

    identity = encode_matrix({'scale_x': 65536, 'scale_y': 65536,
                              'rot0': 0, 'rot1': 0, 'tx': 0, 'ty': 0})
    child = emit_long_tag(26, b'\x26' + struct.pack('<HH', 1,
                            PRODUCT_SLOT_ARROW_IDS['button']) + identity + b'arrow_btn\x00')
    wrapper = emit_long_tag(39, struct.pack('<HH', PRODUCT_SLOT_ARROW_IDS['wrapper'], 1) +
                            child + emit_long_tag(1, b'') + emit_long_tag(0, b''))
    export_body = (struct.pack('<HH', 1, PRODUCT_SLOT_ARROW_IDS['wrapper']) +
                   PRODUCT_SLOT_ARROW_EXPORT.encode('ascii') + b'\x00')
    export = emit_long_tag(56, export_body)
    definitions = shape_tags + [caption_tag, button_tag, wrapper, export]

    panels = [tag for tag in mv.sprites()
              if struct.unpack_from('<H', data, tag.body)[0] == INFO_SPRITE_ID]
    if len(panels) != 1:
        raise SystemExit(f'expected one product info sprite {INFO_SPRITE_ID}, found {len(panels)}')
    panel = panels[0]
    children = sprite_children(data, panel)
    ends = [child for child in children if child.code == 0]
    if len(ends) != 1 or children[-1] is not ends[0]:
        raise SystemExit('the product panel does not have one final End tag')
    panel_frames = [child for child in children if child.code == 1]
    if len(panel_frames) != 1:
        raise SystemExit('the product panel does not have one unique ShowFrame tag')
    panel_frame = panel_frames[0]
    panel_frame_index = children.index(panel_frame)
    existing_depths = set()
    for child_tag in children:
        if child_tag.code != 26 or child_tag.len < 5:
            continue
        child_body = data[child_tag.body:child_tag.body + child_tag.len]
        if child_body[0] & 0x02:
            depth = struct.unpack_from('<H', child_body, 1)[0]
            if depth in existing_depths:
                raise SystemExit(f'the product panel already has duplicate depth {depth}')
            existing_depths.add(depth)
    placement_tags = []
    for name, depth, kind, slot, _direction in PRODUCT_SLOT_ARROW_PLACEMENTS:
        if depth in existing_depths:
            raise SystemExit(f'slot-arrow panel depth {depth} is already occupied')
        character = (PRODUCT_SLOT_ARROW_IDS['wrapper'] if kind == 'arrow' else
                     PRODUCT_SLOT_KIND_CAPTION_CHAR)
        placement = product_slot_arrow_placement(name, depth, character)
        placement_tags.append(placement)
    panel_end = ends[0]
    panel_body = (data[panel.body:panel_frame.off] + b''.join(placement_tags) +
                  data[panel_frame.off:panel_end.body + panel_end.len])
    new_panel_tag = emit_long_tag(39, panel_body)
    panel_data = bytearray(data[:panel.off] + new_panel_tag +
                            data[panel.off + len(panel.raw):])
    struct.pack_into('<I', panel_data, 4, len(panel_data))
    panel_mv = Movie(bytes(panel_data), 'product panel with named slot-arrow placements')
    if len(panel_mv.tags) != len(mv.tags):
        raise SystemExit('adding slot-arrow panel placements changed the top-level tag count')
    changed_panel = [index for index, (before, after) in enumerate(zip(mv.tags, panel_mv.tags))
                     if before.raw != after.raw]
    panel_index = next(index for index, tag in enumerate(mv.tags) if tag is panel)
    if changed_panel != [panel_index]:
        raise SystemExit('adding slot arrows changed a top-level tag outside panel sprite 180')
    new_panels = [tag for tag in panel_mv.sprites()
                  if struct.unpack_from('<H', panel_data, tag.body)[0] == INFO_SPRITE_ID]
    if len(new_panels) != 1:
        raise SystemExit('the slot-arrow panel sprite became absent or ambiguous')
    new_children = sprite_children(bytes(panel_data), new_panels[0])
    if len(new_children) != len(children) + len(placement_tags):
        raise SystemExit('the slot-arrow placements changed the wrong number of panel children')
    for index, old_child in enumerate(children):
        new_index = index if index < panel_frame_index else index + len(placement_tags)
        if new_children[new_index].raw != old_child.raw:
            raise SystemExit(f'slot-arrow placement changed existing panel child {index}')
    if [child.raw for child in new_children[panel_frame_index:panel_frame_index +
                                             len(placement_tags)]] != placement_tags:
        raise SystemExit('the six named slot-arrow panel placements did not round-trip exactly')

    frame_tags = [(index, tag) for index, tag in enumerate(panel_mv.tags) if tag.code == 1]
    if not frame_tags:
        raise SystemExit('the product movie has no root ShowFrame before its definitions')
    frame_index, first_frame = frame_tags[0]
    if panel_mv.tags.index(new_panels[0]) >= frame_index:
        raise SystemExit('the product panel definition no longer precedes the root first frame')
    insert = b''.join(definitions)
    out = bytearray(panel_data[:first_frame.off] + insert + panel_data[first_frame.off:])
    struct.pack_into('<I', out, 4, len(out))
    parsed = Movie(bytes(out), 'product input with native slot-arrow closure')
    if len(parsed.tags) != len(panel_mv.tags) + len(definitions) or parsed.file_length != len(out):
        raise SystemExit('the slot-arrow definition insertion changed FileLength or tag count')
    if ([tag.raw for tag in parsed.tags[:frame_index]] !=
            [tag.raw for tag in panel_mv.tags[:frame_index]] or
            [tag.raw for tag in parsed.tags[frame_index:frame_index + len(definitions)]] != definitions or
            [tag.raw for tag in parsed.tags[frame_index + len(definitions):]] !=
            [tag.raw for tag in panel_mv.tags[frame_index:]]):
        raise SystemExit('the six slot-arrow definitions were not inserted as one bounded root block')
    return bytes(out), {
        'source_owned_hero_sha256': arrow_source_facts['donor_sha256'],
        'source_shape_ids': [281, 278, 279], 'shape_ids': [600, 601, 602],
        'source_bitmap_ids': [100, 102, 103], 'lobby_bitmap_ids': [55, 57, 58],
        'button_source_id': 282, 'button_id': 603, 'wrapper_id': 604,
        'caption_source_id': NATIVE_DROPDOWN_LABEL_CHAR,
        'caption_id': PRODUCT_SLOT_KIND_CAPTION_CHAR,
        'caption_rect_twips': list(PRODUCT_SLOT_KIND_CAPTION_RECT_TWIPS),
        'export': PRODUCT_SLOT_ARROW_EXPORT, 'native_sentinel_65535_preserved': True,
        'panel_sprite_id': INFO_SPRITE_ID, 'panel_child_count_before': len(children),
        'panel_child_count_after': len(new_children), 'panel_instance_depths':
            {name: depth for name, depth, *_ in PRODUCT_SLOT_ARROW_PLACEMENTS},
        'panel_instance_names': [name for name, *_ in PRODUCT_SLOT_ARROW_PLACEMENTS],
        'initial_arrow_translation_twips': list(PRODUCT_SLOT_ARROW_OFFSTAGE),
        'definition_tags_inserted_before_root_showframe': len(definitions),
        'other_panel_children_preserved': True, 'other_top_level_tags_preserved': True,
    }


def _as_global(name: str) -> bytes:
    return enc_push([literal(name)]) + bytes([0x1C])


def _as_member(target: bytes, name: str | int) -> bytes:
    member = literal(name) if isinstance(name, str) else number(name)
    return target + enc_push([member]) + bytes([0x4E])


def _as_set_member(target: bytes, name: str, value: bytes) -> bytes:
    return target + enc_push([literal(name)]) + value + bytes([0x4F])


def _as_call_method(target: bytes, name: str, args: tuple[bytes, ...] = ()) -> bytes:
    return (b''.join(reversed(args)) + enc_push([number(len(args))]) + target +
            enc_push([literal(name)]) + bytes([0x52]))


def _as_apply_native_caption_format(caption: bytes) -> bytes:
    """Center and size this instance while retaining its native font and color."""
    fmt = _as_call_method(caption, 'getTextFormat')
    fmt += (bytes([0x4C]) + enc_push([literal('size')]) + enc_push([number(18)]) +
            bytes([0x4F]))
    fmt += (bytes([0x4C]) + enc_push([literal('align')]) +
            enc_push([literal('center')]) + bytes([0x4F]))
    return _as_call_method(caption, 'setTextFormat', (fmt,)) + bytes([0x17])


def _as_if_true(condition: bytes, body: bytes) -> bytes:
    """Run body only when condition is true, branching over it otherwise."""
    if len(body) > 0x7FFF:
        raise SystemExit('the slot-arrow AVM1 branch exceeds signed-16-bit range')
    return condition + bytes([0x12, 0x9D, 2, 0]) + struct.pack('<h', len(body)) + body


def _as_selected_kind(slot: int) -> bytes:
    box = _as_member(_as_global('g_dropDownBoxes'), 2 + slot)
    return _as_call_method(box, 'GetSelectedItem')


def _as_companion_level_style_enabled(slot: int) -> bytes:
    """Select the shared compact level style for AI RANDOM and AI CUSTOM."""
    return (_as_selected_kind(slot) + enc_push([number(1)]) + bytes([0x49]) +
            _as_selected_kind(slot) + enc_push([number(2)]) + bytes([0x49, 0x11]) +
            selected_global_mode_is(2) + bytes([0x10]))


def _as_kind_enabled(slot: int) -> bytes:
    box = _as_member(_as_global('g_dropDownBoxes'), 2 + slot)
    drop_box = _as_member(box, 'm_dropDownBox')
    return _as_call_method(drop_box, 'IsEnabled')


def _as_kind_arrow_open_conflict(slot: int, direction: int) -> bytes:
    """True only when this arrow would select OPEN while the other AI slot is OPEN."""
    source = 1 if direction > 0 else 2
    return (_as_selected_kind(slot) + enc_push([number(source)]) + bytes([0x49]) +
            _as_selected_kind(1 - slot) + enc_push([number(3)]) + bytes([0x49, 0x10]))


def _as_kind_arrow_enabled(slot: int, direction: int) -> bytes:
    """Keep the native enabled state and block only a duplicate OPEN transition."""
    return (_as_kind_enabled(slot) + _as_kind_arrow_open_conflict(slot, direction) +
            bytes([0x12, 0x10]))


def _as_kind_arrow_handler(slot: int, direction: int) -> bytes:
    selector = _as_member(_as_global('g_dropDownBoxes'), 2 + slot)
    box_count = _as_member(_as_global('g_dropDownBoxes'), 'length')
    cases = ({2: 1, 1: 3, 3: 2} if direction > 0 else {2: 3, 3: 1, 1: 2})
    actions = b''
    for current, target in cases.items():
        row = _as_member(selector, 'm_listBox')
        item = _as_call_method(row, 'GetItem', (enc_push([number(target)]),))
        item_clip = _as_member(item, 'mc')
        select = (_as_call_method(selector, 'OnSelectItem', (item_clip,)) +
                  bytes([0x17]) + enc_push([b'\x03']) + bytes([0x3E]))
        actions += _as_if_true(_as_selected_kind(slot) + enc_push([number(current)]) +
                               bytes([0x49]), select)
    actions = _as_if_true(_as_kind_arrow_enabled(slot, direction), actions)
    actions = _as_if_true(selected_global_mode_is(2), actions)
    actions += enc_push([b'\x03']) + bytes([0x3E])
    if len(actions) > 0x7FFF:
        raise SystemExit('the slot-arrow click handler exceeds signed-16-bit range')
    short = (box_count + enc_push([number(4)]) + bytes([0x0F, 0x9D, 2, 0]) +
             struct.pack('<h', len(actions)))
    return short + actions


def _as_four_kind_arrow_handler(slot: int, direction: int, visible: bytes | None = None) -> bytes:
    """Cycle the native list, skipping a duplicate EMPTY choice."""
    selector = _as_member(_as_global('g_dropDownBoxes'), 2 + slot)
    count = _as_member(_as_global('g_dropDownBoxes'), 'length')
    cases = ({2: 1, 1: 3, 3: 4, 4: 2} if direction > 0 else
             {1: 2, 2: 4, 4: 3, 3: 1})
    if visible is not None:
        # Some installations expose a subset of the same kind list. Walk its
        # ordinary order and let the populated rows declare availability.
        current, candidate, row, order = (avm.variable(name) for name in ('current', 'candidate', 'row', 'order'))
        next_kind = order + candidate + bytes([GETMEMBER])
        choices = b''.join(avm.number(cases.get(i, 0)) for i in reversed(range(5))) + avm.number(5) + b'\x42'
        other = _as_selected_kind(1 - slot)
        conflict = avm.all_of(avm.equal(candidate, avm.number(3)), avm.equal(candidate, other))
        item = avm.call_method(_as_member(selector, 'm_listBox'), 'GetItem', (candidate,))
        done = avm.push(b'\x03') + b'\x3e'
        pick = avm.call_method(selector, 'OnSelectItem', (avm.member(row, 'mc'),)) + bytes([POP]) + done
        attempt = avm.local('row', item)
        available = avm.all_of(avm.member(avm.member(row, 'btn'), 'm_enabled'), conflict + bytes([NOT]))
        attempt += avm.guarded(avm.defined(row), avm.guarded(available, pick))
        attempt += avm.literal('candidate') + next_kind + b'\x1d'
        can_cycle = avm.all_of(visible, _as_kind_enabled(slot))
        actions = avm.guarded(can_cycle + bytes([NOT]), done)
        actions += avm.local('current', _as_selected_kind(slot)) + avm.local('order', choices)
        actions += avm.local('candidate', order + current + bytes([GETMEMBER]))
        # Only indices 1–4 participate. Index 0 is the disabled caption row.
        return actions + avm.while_true(avm.all_of(avm.defined(candidate),
            candidate + avm.number(0) + b'\x67', avm.equal(candidate, current) + bytes([NOT])), attempt) + done

    def select(target: int) -> bytes:
        row = _as_member(selector, 'm_listBox')
        item = _as_call_method(row, 'GetItem', (enc_push([number(target)]),))
        return (_as_call_method(selector, 'OnSelectItem', (_as_member(item, 'mc'),)) +
                bytes([0x17]) + enc_push([b'\x03']) + bytes([0x3E]))

    other = _as_selected_kind(1 - slot)
    actions = b''
    for current, target in cases.items():
        selected = _as_selected_kind(slot) + enc_push([number(current)]) + bytes([0x49])
        if target == 3:
            duplicate = other + enc_push([number(target)]) + bytes([0x49])
            actions += _as_if_true(selected + duplicate + bytes([0x10]), select(cases[target]))
        actions += _as_if_true(selected, select(target))
    actions = _as_if_true(_as_kind_enabled(slot), actions)
    actions = _as_if_true(selected_global_mode_is(2), actions)
    actions += enc_push([b'\x03']) + bytes([0x3E])
    if len(actions) > 0x7FFF:
        raise SystemExit('the four-kind slot-arrow handler exceeds signed-16-bit range')
    return (count + enc_push([number(4)]) + bytes([0x0F, 0x9D, 2, 0]) +
            struct.pack('<h', len(actions)) + actions)


def _as_kind_arrow_geometry(slot: int, direction: int, four_choices: bool = False,
                            center: tuple[int, int] | None = None, visible: bytes | None = None) -> bytes:
    panel = _as_global('last_stand_info_mc')
    spec = SLOT_CONTROL_SPECS[slot]
    box = _as_member(panel, spec['name'])
    arrows = _as_member(panel, f'ai{slot + 1}kind{"prev" if direction < 0 else "next"}')
    arrow_button = _as_member(arrows, 'arrow_btn')
    bounds_name = '_lss_slot_kind_bounds'
    box_bounds = _as_member(box, bounds_name)
    arrow_bounds = _as_call_method(arrows, 'getBounds', (panel,))

    body = _as_set_member(arrows, '_width', enc_push([number(PRODUCT_SLOT_KIND_ARROW_SIZE_PX)]))
    body += _as_set_member(arrows, '_height', enc_push([number(PRODUCT_SLOT_KIND_ARROW_SIZE_PX)]))
    body += _as_set_member(arrows, '_rotation', enc_push([number(-90 if direction < 0 else 90)]))
    box_center = (_as_member(box_bounds, 'xMin') + _as_member(box_bounds, 'xMax') +
                  bytes([0x47]) + enc_push([number(2)]) + bytes([0x0D]))
    if center is None:
        target_edge = (box_center + enc_push([number(PRODUCT_SLOT_KIND_CENTER_OFFSET_PX +
                       direction * PRODUCT_SLOT_KIND_HALF_WIDTH_PX)]) + bytes([ADD2]))
    else:
        target_edge = _as_twips(center[0] + direction * PRODUCT_SLOT_KIND_HALF_WIDTH_PX * 20)
    arrow_edge = _as_member(arrow_bounds, 'xMin' if direction < 0 else 'xMax')
    x_delta = target_edge + arrow_edge + bytes([0x0B])
    body += _as_set_member(arrows, '_x', _as_member(arrows, '_x') + x_delta + bytes([0x47]))
    target_center = (_as_member(box_bounds, 'yMin') + _as_member(box_bounds, 'yMax') +
                     bytes([0x47]) + enc_push([number(2)]) + bytes([0x0D]))
    if center is not None:
        target_center = _as_twips(center[1])
    arrow_center = (_as_member(arrow_bounds, 'yMin') + _as_member(arrow_bounds, 'yMax') +
                    bytes([0x47]) + enc_push([number(2)]) + bytes([0x0D]))
    y_delta = target_center + arrow_center + bytes([0x0B])
    body += _as_set_member(arrows, '_y', _as_member(arrows, '_y') + y_delta + bytes([0x47]))
    body += _as_set_member(arrow_button, 'onRollOver', _as_global('OnRollOverAccept'))
    body += (arrows + enc_push([literal('arrow_btn')]) + bytes([0x4E]) +
             enc_push([literal('onRelease')]) +
             enc_define_function2('', 0, 1, 0x002A, [],
                                  (_as_four_kind_arrow_handler(slot, direction, visible) if four_choices else
                                   _as_kind_arrow_handler(slot, direction))) +
             bytes([0x4F]))
    visible = selected_global_mode_is(2) if visible is None else visible
    body += _as_set_member(arrows, '_visible', visible)
    enabled = _as_kind_enabled(slot) if four_choices else _as_kind_arrow_enabled(slot, direction)
    body += _as_set_member(arrow_button, 'enabled', enabled)
    alpha = (enabled + enc_push([number(65)]) + bytes([0x0C]) +
             enc_push([number(35)]) + bytes([0x47]))
    body += _as_set_member(arrows, '_alpha', alpha)
    return body


def _as_populated_slot_caption(slot: int, item: int, caption: bytes, fallback: str) -> bytes:
    """Project the selected native list row's caption, with an English fallback.

    GenericDropDownBox.SelectItem already uses m_listBox.GetItem(index).btn.GetCaption().
    Every step is guarded because registration and programmatic selection refresh this
    projection before some rows exist. GetItem is the existing side-effect-free list lookup.
    """
    selector = _as_member(_as_global('g_dropDownBoxes'), 2 + slot)
    listbox = _as_member(selector, 'm_listBox')
    row = _as_call_method(listbox, 'GetItem', (enc_push([number(item)]),))
    button = _as_member(row, 'btn')
    text = _as_call_method(button, 'GetCaption')
    undefined = enc_push([b'\x03'])

    def defined(value: bytes) -> bytes:
        return value + undefined + bytes([0x49, 0x12])

    def method_is_function(obj: bytes, method: str) -> bytes:
        return (_as_member(obj, method) + bytes([0x44]) +
                enc_push([literal('function')]) + bytes([0x49]))

    text_ok = (text + bytes([0x44]) + enc_push([literal('string')]) + bytes([0x49]) +
               text + enc_push([literal('')]) + bytes([0x49, 0x12, 0x10]))
    use_row = _as_if_true(text_ok, _as_set_member(caption, 'text', text))
    use_row = _as_if_true(method_is_function(button, 'GetCaption'), use_row)
    use_row = _as_if_true(defined(button), use_row)
    use_row = _as_if_true(defined(row), use_row)
    use_row = _as_if_true(method_is_function(listbox, 'GetItem'), use_row)
    use_row = _as_if_true(defined(listbox), use_row)
    return _as_set_member(caption, 'text', enc_push([literal(fallback)])) + use_row


def _as_twips(value: int) -> bytes:
    return enc_push([number(value), number(20)]) + b'\x0d'


def slot_kind_arrow_projection(four_choices: bool = False,
                               centers: tuple[tuple[int, int], ...] | None = None) -> bytes:
    """Keep the native bar background; replace its down menu with two native-style arrows."""
    panel = _as_global('last_stand_info_mc')
    body = b''
    for slot in range(len(SLOT_CONTROL_SPECS)):
        caption = _as_member(panel, f'ai{slot + 1}kindcaption')
        body += _as_set_member(caption, 'variable', enc_push([literal('')]))

    for slot, spec in enumerate(SLOT_CONTROL_SPECS):
        box = _as_member(panel, spec['name'])
        center = centers[slot] if centers is not None else None
        clip_visibility = _as_member(box, '_visible') if center is not None else None
        visible = selected_global_mode_is(2) if clip_visibility is None else clip_visibility
        if center is None:
            bounds = _as_call_method(box, 'getBounds', (panel,))
            bounds_name = '_lss_slot_kind_bounds'
            unmeasured = (_as_member(box, bounds_name) + enc_push([b'\x03']) + bytes([0x49]))
            body += _as_if_true(unmeasured, _as_set_member(box, bounds_name, bounds))
            body += call_function_actions('Receive_SetDropDownVisible',
                                          (enc_push([number(spec['index'])]), visible))
            body += bytes([0x17])
        body += _as_set_member(box, '_alpha', enc_push([number(0)]))
        for part in ('dropdown_button_mc', 'selected_item_mc', 'dropdown_list_mc', 'label_txt'):
            body += _as_set_member(_as_member(box, part), '_visible',
                                   enc_push([b'\x05\x00']))
        body += _as_set_member(_as_member(box, 'background_mc'), '_visible', visible)
        body += _as_kind_arrow_geometry(slot, -1, four_choices, center, clip_visibility)
        body += _as_kind_arrow_geometry(slot, 1, four_choices, center, clip_visibility)

        caption = _as_member(panel, f'ai{slot + 1}kindcaption')
        left_arrow = _as_member(panel, f'ai{slot + 1}kindprev')
        left_bounds = _as_call_method(left_arrow, 'getBounds', (panel,))
        body += _as_set_member(caption, '_width',
                               enc_push([number(PRODUCT_SLOT_KIND_CAPTION_WIDTH_PX)]))
        body += _as_set_member(caption, '_height', enc_push([number(32)]))
        box_bounds = _as_member(box, '_lss_slot_kind_bounds')
        body += _as_set_member(caption, '_x', _as_member(left_bounds, 'xMax') +
                               enc_push([number(PRODUCT_SLOT_KIND_ARROW_GAP_PX)]) + bytes([0x47]))
        target_y = (_as_member(box_bounds, 'yMin') + _as_member(box_bounds, 'yMax') +
                    bytes([0x47]) + enc_push([number(2)]) + bytes([0x0D]) +
                    enc_push([number(16)]) + bytes([0x0B]))
        if center is not None:
            target_y = _as_twips(center[1] - PRODUCT_SLOT_KIND_ARROW_SIZE_PX * 10)
        body += _as_set_member(caption, '_y', target_y)
        labels = ((1, 'RANDOM'), (2, 'CUSTOM'), (3, 'EMPTY'))
        if four_choices:
            labels += ((4, 'OPEN'),)
        for item, label in labels:
            set_label = _as_populated_slot_caption(slot, item, caption, label)
            body += _as_if_true(_as_selected_kind(slot) + enc_push([number(item)]) +
                                bytes([0x49]), set_label)
        body += _as_apply_native_caption_format(caption)
        body += _as_set_member(caption, '_visible', visible)

    if len(body) > 0x7FFF:
        raise SystemExit('the slot-arrow projection exceeds signed-16-bit range')
    box_count = _as_member(_as_global('g_dropDownBoxes'), 'length')
    missing = box_count + enc_push([number(4)]) + bytes([0x0F])
    return missing + bytes([0x9D, 2, 0]) + struct.pack('<h', len(body)) + body


def append_to_function_body(stream: bytes, hit: dict, addition: bytes) -> bytes:
    """Append actions to a bounded function body; only its UI16 codeLen and body may change."""
    start, end = hit['code_off'], hit['code_off'] + hit['code_len']
    if end != hit['nxt'] or hit['code_len'] + len(addition) > 0xFFFF:
        raise SystemExit(f'{hit["name"]} cannot safely accept the bounded action append')
    body = stream[start:end]
    actions = iter_actions(body)
    if not actions or actions[-1]['nxt'] != len(body) or any(
            action['op'] in (0x00, 0x3E) for action in actions):
        raise SystemExit(f'{hit["name"]} has an explicit terminal action before its function end')
    out = bytearray(stream[:end] + addition + stream[end:])
    struct.pack_into('<H', out, hit['code_len_off'], hit['code_len'] + len(addition))
    return bytes(out)


def patch_product_random_level_skin(data: bytes) -> tuple[bytes, dict]:
    """Private native sliced skins; only the two level placements leave sprite291."""
    mv = Movie(data)
    wanted = {169: 'FCF3B749C4E41392B419ECF0C880C5765A0B747A8F6E5EDF78BDEA8C9F178021',
              176: '1AEC2B8A87C70D9DE058868CD5B1144F626F15ADD685FFEA25ECDFB2AF3105D1',
              291: 'C54C789D33640DD08EF521B9916484D95ADBBD775C0BB41B5E6CEDA2FDB5365E'}
    used = {struct.unpack_from('<H', data, t.body)[0] for t in mv.tags
            if t.code in CHARACTER_DEFINITION_TAG_CODES and t.len >= 2}
    if used.intersection((620, 621, 622)):
        raise SystemExit('private native level skin IDs620..622 are already used')
    # Native footer buttons are root117; the hero editor remains above us at180.
    root_places = mv.places(None)
    if any(t.code in (26, 70) and struct.unpack_from('<H', data, t.body +
               (2 if t.code == 70 else 1))[0] == 118 for t in root_places):
        raise SystemExit('native popup root depth118 is already used')
    root_info = [t for t in root_places if t.code == 26 and
                 data[t.body:t.body + t.len].endswith(b'last_stand_info_mc\0')]
    if len(root_info) != 1 or struct.unpack_from('<HH', data, root_info[0].body + 1) != (18, 180):
        raise SystemExit('native info-panel root placement changed')
    raised = bytearray(data)
    struct.pack_into('<H', raised, root_info[0].body + 1, 118)
    data = bytes(raised)
    sources = {}
    for character, digest in wanted.items():
        hits = [t for t in mv.sprites() if struct.unpack_from('<H', data, t.body)[0] == character]
        if len(hits) != 1 or sha256(hits[0].raw) != digest:
            raise SystemExit(f'native level skin source{character} changed')
        sources[character] = hits[0]
    definitions = []
    for source, target, grid in ((169, 620, (320, 8400, 320, 880)),
                                 (176, 621, (-5656, 2424, 320, 880))):
        original = sources[source]
        body = bytearray(data[original.body:original.body + original.len])
        struct.pack_into('<H', body, 0, target)
        definitions += [emit_long_tag(39, bytes(body)),
                        emit_long_tag(78, struct.pack('<H', target) + encode_rect(*grid))]
    original = sources[291]
    body = bytearray(data[original.body:original.body + original.len])
    struct.pack_into('<H', body, 0, 622)
    changed = []
    for child in sprite_children(data, original):
        raw = data[child.body:child.body + child.len]
        for name, source, target in (('background_mc', 169, 620),
                                     ('dropdown_button_mc', 176, 621)):
            if child.code == 26 and raw.endswith(name.encode('ascii') + b'\0'):
                if struct.unpack_from('<H', raw, 3)[0] != source:
                    raise SystemExit('native level skin child reference changed')
                struct.pack_into('<H', body, child.body - original.body + 3, target)
                changed.append(name)
    if changed != ['background_mc', 'dropdown_button_mc']:
        raise SystemExit('native level skin closure is not exact')
    definitions.append(emit_long_tag(39, bytes(body)))
    panels = [t for t in mv.sprites() if struct.unpack_from('<H', data, t.body)[0] == 180]
    if len(panels) != 1 or original.off >= panels[0].off:
        raise SystemExit('level skin dependencies must precede the native info panel')
    panel = panels[0]
    if any(c.code in (26, 70) and struct.unpack_from('<H', data, c.body +
               (2 if c.code == 70 else 1))[0] in (41, 42) for c in sprite_children(data, panel)):
        raise SystemExit('native popup level depths41/42 are already used')
    replacement = bytearray(panel.raw)
    names = []
    for child in sprite_children(data, panel):
        raw = data[child.body:child.body + child.len]
        for name in ('ai1lev_dropdown', 'ai2lev_dropdown'):
            if child.code == 26 and raw.endswith(name.encode('ascii') + b'\0'):
                if struct.unpack_from('<H', raw, 3)[0] != 291:
                    raise SystemExit('native level placement source changed')
                expected_depth, popup_depth = ((9, 42) if name == 'ai1lev_dropdown' else (8, 41))
                if struct.unpack_from('<H', raw, 1)[0] != expected_depth:
                    raise SystemExit('native level placement depth changed')
                struct.pack_into('<H', replacement, child.body - panel.off + 3, 622)
                struct.pack_into('<H', replacement, child.body - panel.off + 1, popup_depth)
                names.append(name)
    if names != ['ai1lev_dropdown', 'ai2lev_dropdown']:
        raise SystemExit('private level skin requires exactly two native level placements')
    out = bytearray(data[:panel.off] + b''.join(definitions) + replacement +
                    data[panel.body + panel.len:])
    struct.pack_into('<I', out, 4, len(out))
    return bytes(out), {'private_ids': [620, 621, 622], 'native_sources': [169, 176, 291],
                        'grids_twips': [[320, 8400, 320, 880], [-5656, 2424, 320, 880]],
                        'level_placements': names, 'native_bitmaps_and_kind_instances_unchanged': True,
                        'popup_root_depth': [18, 118], 'popup_level_depths': [[9, 42], [8, 41]]}


def _as_companion_level_caption(caption: bytes, xscale: bytes, width: bytes) -> bytes:
    """Match the native party rank's type metrics on existing RANDOM captions."""
    # The level parent is uniformly70%. Only its selected hit span is shortened;
    # its text counter-scales, while the native-wide popup uses unit text scale.
    body = _as_set_member(caption, '_xscale', enc_push([number(100)]))
    body += _as_set_member(caption, '_width', width)
    for name, value in (('_height', 44), ('_yscale', 100), ('_y', 3)):
        body += _as_set_member(caption, name, enc_push([number(value)]))
    body += _as_set_member(caption, '_xscale', xscale)
    fmt = _as_call_method(caption, 'getTextFormat')
    # HOST and CUSTOM share party sprite169.rank_txt (field141): $NormalFont,
    # size16, letterSpacing1, kerning0. The compact stage preserves the pinned
    # baseline; lobby callbacks auto-fit tier 0..4 dynamically in LssFitCompanionLevelBox.
    for name, numerator in (('size', 1600), ('letterSpacing', 100)):
        fmt += (bytes([0x4C]) + enc_push([literal(name), number(numerator), number(70)]) +
                bytes([0x0D, 0x4F]))
    fmt += (bytes([0x4C]) + enc_push([literal('align'), literal('left')]) +
            bytes([0x4F]))
    body += _as_call_method(caption, 'setTextFormat', (fmt,)) + bytes([POP])
    present = caption + enc_push([b'\x03']) + bytes([0x49, NOT])
    return _as_if_true(present, body)


def companion_level_layout_projection(positions: tuple[tuple[int, int], ...] | None = None) -> bytes:
    """Style the existing companion level boxes and their actual list rows."""
    # originAction0 formats popup rows;1 captures/applies selected native origins;
    #2 restores only captured selected origins without any font/handler writes.
    # Local register ownership avoids repeating the long root GetMC path in every
    # state: the prior outer branch already skipped27509 of32767 available bytes.
    button = enc_push([reg(1)])
    capture_body = format_body = position_body = restore_body = b''
    for state in ('', 'up', 'over', 'down', 'toggled_on', 'disabled'):
        clip = _as_member(button, state) if state else button
        caption = _as_member(clip, 'caption')
        present = caption + enc_push([b'\x03']) + bytes([0x49, NOT])
        saved_x = '_lss_companion_level_caption_x_' + (state or 'direct')
        saved_y = '_lss_companion_level_caption_y_' + (state or 'direct')
        captured = b''
        for saved in (saved_x, saved_y):
            captured += _as_member(button, saved) + enc_push([b'\x03']) + bytes([0x49, NOT])
        captured += bytes([0x10])
        save_origins = (_as_set_member(button, saved_x, _as_member(caption, '_x')) +
                        _as_set_member(button, saved_y, _as_member(caption, '_y')))
        capture_body += _as_if_true(present, _as_if_true(captured + bytes([NOT]), save_origins))
        format_body += _as_companion_level_caption(caption, enc_push([reg(2)]),
                                                enc_push([reg(3)]))
        # The shortened selected hit span compresses its caption origin as well
        # as glyphs. Counter the original X by70/29; retain native selected Y13.4.
        native_x = (_as_member(button, saved_x) + enc_push([number(70), number(29)]) +
                    bytes([0x0D, 0x0C]))
        position_body += _as_if_true(present,
            _as_set_member(caption, '_x', native_x) +
            _as_set_member(caption, '_y', enc_push([number(67), number(5)]) + bytes([0x0D])))
        restore_origins = (_as_set_member(caption, '_x', _as_member(button, saved_x)) +
                           _as_set_member(caption, '_y', _as_member(button, saved_y)))
        restore_body += _as_if_true(present + captured + bytes([0x10]), restore_origins)
        for saved in (saved_x, saved_y):
            restore_body += button + enc_push([literal(saved)]) + bytes([0x3A, POP])
    native_origins = enc_push([reg(4), number(1)]) + bytes([0x49])
    restoring = enc_push([reg(4), number(2)]) + bytes([0x49])
    button_body = (_as_if_true(native_origins, capture_body) +
                   _as_if_true(restoring + bytes([NOT]), format_body) +
                   _as_if_true(native_origins, position_body) +
                   _as_if_true(restoring, restore_body))
    body = enc_define_function2('LssStyleCompanionLevelButton', 4, 5, 0x002A,
                                [(1, 'button'), (2, 'textXScale'), (3, 'textWidth'),
                                 (4, 'originAction')], button_body)

    box = enc_push([reg(1)])
    counter = enc_push([reg(2)])
    item = _as_call_method(_as_member(box, 'm_listBox'), 'GetItem', (counter,))
    item_clip = _as_call_method(_as_member(item, 'btn'), 'GetButtonMovieClip')
    loop_body = call_function_actions('LssStyleCompanionLevelButton',
                                      (item_clip, enc_push([number(100)]),
                                       enc_push([number(CAPTION_WIDTH.numerator), number(CAPTION_WIDTH.denominator)]) + bytes([0x0D]),
                                       enc_push([number(0)])))
    loop_body += bytes([POP])
    loop_body += (counter + enc_push([number(1)]) + bytes([ADD2, 0x87, 1, 0, 2, POP]))
    condition = counter + _as_call_method(box, 'GetItemCount') + bytes([LESS2, NOT])
    exit_loop = bytes([IF, 2, 0]) + struct.pack('<h', len(loop_body) + 5)
    back = -(len(condition) + len(exit_loop) + len(loop_body) + 5)
    loop = condition + exit_loop + loop_body + bytes([0x99, 2, 0]) + struct.pack('<h', back)
    items_body = enc_push([number(0)]) + bytes([0x87, 1, 0, 2, POP]) + loop
    body += enc_define_function2('LssStyleCompanionLevelItems', 1, 3, 0x002A,
                                 [(1, 'box')], items_body)

    # Retain the accepted gear-centered native button Y and right inset.
    for slot, y_numerator in enumerate((1021, 1687)):
        selector = _as_member(_as_global('g_dropDownBoxes'), 4 + slot)
        clip = _as_call_method(selector, 'GetMC')
        background = _as_member(clip, 'background_mc')
        arrow = _as_member(clip, 'dropdown_button_mc')
        selected = _as_member(clip, 'selected_item_mc')
        popup = _as_member(clip, 'dropdown_list_mc')
        geometry = ((clip, '_xscale', '_lss_companion_level_xscale'),
                    (clip, '_yscale', '_lss_companion_level_yscale'),
                    (clip, '_x', '_lss_companion_level_x'),
                    (clip, '_y', '_lss_companion_level_y'),
                    (background, '_xscale', '_lss_companion_level_bg_xscale'),
                    (background, '_yscale', '_lss_companion_level_bg_yscale'),
                    (arrow, '_xscale', '_lss_companion_level_arrow_xscale'),
                    (arrow, '_yscale', '_lss_companion_level_arrow_yscale'),
                    (arrow, '_x', '_lss_companion_level_arrow_x'),
                    (selected, '_xscale', '_lss_companion_level_selected_xscale'),
                    (selected, '_yscale', '_lss_companion_level_selected_yscale'),
                    (popup, '_x', '_lss_companion_level_popup_x'))
        owned = (_as_member(clip, geometry[0][2]) + enc_push([b'\x03']) +
                 bytes([0x49, NOT]))
        capture = b''.join(_as_set_member(clip, saved, _as_member(target, native))
                           for target, native, saved in geometry)
        one = _as_if_true(owned + bytes([NOT]), capture)
        for name, value in (('_xscale', 70), ('_yscale', 70)):
            one += _as_set_member(clip, name, enc_push([number(value)]))
        if positions is None:
            x = enc_push([number(65151), number(50)]) + bytes([0x0D])
            y = enc_push([number(y_numerator), number(5)]) + bytes([0x0D])
        else:
            x, y = (_as_twips(value) for value in positions[slot])
        one += _as_set_member(clip, '_y', y)
        one += _as_set_member(clip, '_x', x)
        for target in (background, arrow, selected):
            one += _as_set_member(target, '_xscale',
                                  enc_push([number(2900), number(70)]) + bytes([0x0D]))
            one += _as_set_member(target, '_yscale', enc_push([number(100)]))
        one += _as_set_member(arrow, '_x', enc_push([number(35626), number(350)]) + bytes([0x0D]))
        one += call_function_actions('LssStyleCompanionLevelButton',
                                     (selected, enc_push([number(7000), number(29)]) +
                                      bytes([0x0D]), enc_push([number(110)]),
                                      enc_push([number(1)]))) + bytes([POP])
        # Preserve the native label_txt presentation without formatting it.
        one += call_function_actions('LssStyleCompanionLevelItems', (selector,)) + bytes([POP])
        # Native frame derives its width from the compact private row/content bounds.
        frame = _as_member(selector, 'm_frame')
        callable_update = (_as_member(frame, 'Update') + bytes([0x44]) +
                           enc_push([literal('function')]) + bytes([0x49]))
        if positions is None:
            one += _as_if_true(callable_update, _as_call_method(frame, 'Update') + bytes([POP]))
        popup_right = _as_member(_as_call_method(popup, 'getBounds', (clip,)), 'xMax')
        popup_x = (_as_member(popup, '_x') + enc_push([number(12496), number(70)]) +
                   bytes([0x0D, ADD2]) + popup_right + bytes([0x0B]))
        one += _as_set_member(popup, '_x', popup_x)
        level_styled = (_as_companion_level_style_enabled(slot) if positions is None else
                        _as_member(clip, '_visible'))
        body += _as_if_true(level_styled, one)
        restore = call_function_actions('LssStyleCompanionLevelButton',
                    (selected, enc_push([number(0)]), enc_push([number(0)]),
                     enc_push([number(2)]))) + bytes([POP])
        restore += b''.join(_as_set_member(target, native, _as_member(clip, saved))
                            for target, native, saved in geometry)
        for _target, _native, saved in geometry:
            restore += clip + enc_push([literal(saved)]) + bytes([0x3A, POP])
        body += _as_if_true(level_styled + bytes([NOT]) + owned + bytes([0x10]), restore)
    enough = (_as_member(_as_global('g_dropDownBoxes'), 'length') +
              enc_push([number(6)]) + bytes([LESS2, NOT]))
    return _as_if_true(enough, body)


def companion_interaction_projection() -> bytes:
    """Accepted7B public hints only; no experimental main-hover alpha ownership."""
    child = _as_global('party_panel_mc')
    helper = _as_member(child, 'LssProjectCompanionHints')
    defined = child + enc_push([b'\x03']) + bytes([0x49, NOT])
    callable_helper = helper + bytes([0x44]) + enc_push([literal('function')]) + bytes([0x49])
    calls = b''.join(_as_call_method(child, 'LssProjectCompanionHints',
                     (enc_push([number(row)]),)) + bytes([POP]) for row in (1, 2))
    return _as_if_true(defined + callable_helper + bytes([0x10]), calls)


def _as_nonempty_string(value: bytes) -> bytes:
    return (value + bytes([0x44]) + enc_push([literal('string')]) + bytes([0x49]) +
            value + enc_push([literal('')]) + bytes([0x49, 0x12, 0x10]))


def _as_defined(value: bytes) -> bytes:
    return value + enc_push([b'\x03']) + bytes([0x49, 0x12])


def locale_receiver_definition() -> bytes:
    """Store eight nonempty type-5 arguments as movie-owned text and refresh existing views."""
    panel = _as_global('last_stand_info_mc')
    writes = b''
    for index, field in enumerate(LOCALE_FIELDS, 1):
        argument = enc_push([reg(index)])
        writes += _as_if_true(_as_nonempty_string(argument), _as_set_member(panel, field, argument))
    writes += call_function('Receive_SetStartButtonText', [literal('')]) + bytes([POP])
    body = (_as_if_true(_as_defined(panel), writes) + enc_push([b'\x03']) + bytes([0x3E]))
    params = [(i, 'locale' + str(i)) for i in range(1, len(LOCALE_FIELDS) + 1)]
    return enc_define_function2(LOCALE_RECEIVER, len(params), len(params) + 1, 0x002A, params, body)


def local_start_text_write() -> bytes:
    """Always retain the English fallback; overwrite only with a valid movie-owned value."""
    panel = _as_global('last_stand_info_mc')
    cached = _as_member(panel, LOCALE_FIELDS[1])
    field = _as_member(_as_member(_as_global('last_stand_btns'), 'start_search'), 'text_txt')
    use_cached = _as_set_member(field, 'text', cached)
    return (set_start_text('Start') + _as_if_true(_as_defined(panel),
            _as_if_true(_as_nonempty_string(cached), use_cached)))


def capture_native_start_argument() -> bytes:
    """Remember only an actual nonempty setter argument; refreshes pass the empty string."""
    buttons = _as_global('last_stand_btns')
    start = _as_member(buttons, 'start_search')
    argument = enc_push([reg(1)])  # pinned Receive_SetStartButtonText(txt) parameter register
    remember = _as_set_member(start, '_lss_native_start_text', argument)
    return _as_if_true(_as_defined(buttons),
           _as_if_true(_as_defined(start), _as_if_true(_as_nonempty_string(argument), remember)))


def restore_native_start_argument() -> bytes:
    """Keep the existing native text untouched until the engine has supplied a value."""
    buttons = _as_global('last_stand_btns')
    start = _as_member(buttons, 'start_search')
    field = _as_member(start, 'text_txt')
    cached = _as_member(start, '_lss_native_start_text')
    restore = _as_set_member(field, 'text', cached)
    return _as_if_true(_as_defined(buttons),
           _as_if_true(_as_defined(start),
           _as_if_true(_as_defined(field), _as_if_true(_as_nonempty_string(cached), restore))))


def patch_product_start_tooltip(data: bytes, hero: bytes) -> tuple[bytes, dict]:
    """Extend the accepted Start setter with tooltip and native slot-arrow projection writes.

    Always derive the pristine accepted input. The failed hover-getter candidate is not an input;
    the getter, existing mode reads and returns stay unchanged. The two native text writes
    use the last nonempty engine argument, so internal empty refreshes cannot erase it.
    """
    if len(data) != PRODUCT_INPUT_SIZE or sha256(data) != PRODUCT_INPUT_SHA256:
        raise SystemExit('the Start metadata patch requires the pinned pre-tooltip product input')
    named_data, description_target_facts = patch_local_description_instance_name(data)
    product_panel_data, map_preview_facts = patch_product_map_preview_x(named_data)
    product_panel_data, arrow_facts = patch_product_slot_kind_arrow_assets(product_panel_data, hero)
    product_panel_data, level_skin_facts = patch_product_random_level_skin(product_panel_data)
    product_panel_data, accepted_arrow_facts = bake_accepted_arrow(product_panel_data)
    product_panel_data, compact_row_facts = compact_level_rows(product_panel_data)
    product_panel_data, row_route_facts = route_private_level_rows(product_panel_data)
    mv = Movie(product_panel_data,
               'accepted product input with local description, centred map preview, and slot arrows')
    candidates = []
    for tag in mv.tags:
        if tag.code != 12:
            continue
        stream = product_panel_data[tag.body:tag.body + tag.len]
        hits = find_function_actions(stream, ('Receive_SetStartButtonText',))
        candidates.extend((tag, stream, hit) for hit in hits)
    if len(candidates) != 1:
        raise SystemExit(f'expected one root Receive_SetStartButtonText, found {len(candidates)}')
    tag, stream, hit = candidates[0]
    body = stream[hit['code_off']:hit['code_off'] + hit['code_len']]
    expected_setter_sha = '258422D7BFB7F0671EE79A8D9DB2A3A1E9F8511CCF147C10E12A2BC6D78A2ABE'
    if len(body) != 768 or sha256(body) != expected_setter_sha:
        raise SystemExit('the accepted Start setter no longer has its pinned label/visibility body')
    # txt is register 1 in this exact DefineFunction2 header; never guess a parameter layout.
    expected_header = (b'Receive_SetStartButtonText\x00\x01\x00\x02\x2a\x00'
                       b'\x01txt\x00\x00\x03')
    if stream[hit['payload']:hit['code_off']] != expected_header:
        raise SystemExit('the Start setter parameter register/header moved')
    getter_hits = find_function_actions(stream, ('Receive_GetTooltipInfo',))
    if len(getter_hits) != 1:
        raise SystemExit('the native tooltip getter is absent or ambiguous')
    getter = getter_hits[0]
    getter_body = stream[getter['code_off']:getter['code_off'] + getter['code_len']]
    if (len(getter_body) != 425 or sha256(getter_body) !=
            'AAB869DDEE613FA4169521808BC90DDFBF55070EB43D9FA45D977C23AF73F1E4'):
        raise SystemExit('the product input carries an unaccepted tooltip getter change')

    input_body = body
    old_actions = iter_actions(body)
    old_returns = [item for item in old_actions if item['op'] == 0x3E]
    if [item['off'] for item in old_returns] != [704, 738]:
        raise SystemExit('the accepted prebuilt Start prefix moved')
    # Rebase the independently pinned prebuilt prefix too: row0 is now VANILLA.
    # Retain the pinned native fallback as a preimage; no caption-zero exemption.
    native_tail = body[old_returns[-1]['nxt']:]
    # Keep the accepted compiled presentation/rank/label code. Only its seven
    # global-mode comparison operands and obsolete header-row guard change.
    rebased = bytearray(body)
    for at, old, new in ((57, 2, 1), (116, 2, 1), (175, 3, 2), (236, 3, 2),
                         (297, 3, 2), (398, 3, 2), (655, 1, 0)):
        if body[at:at + 8] != b'\x96\x05\x00\x07' + struct.pack('<i', old):
            raise SystemExit('the pinned Start global-mode comparison moved')
        struct.pack_into('<i', rebased, at + 4, new)
    # [581,626) was solely the selected-item-zero header bypass. The native
    # fallback preimage, both labels, rank method guard/calls and kind operands survive here.
    lo, hi = 581, 626
    if [item['off'] for item in old_actions if lo <= item['off'] < hi] != [
            581, 589, 594, 595, 603, 604, 609, 610, 618, 619, 620, 621]:
        raise SystemExit('the pinned Start header guard moved')
    def after_header_removal(offset: int) -> int:
        if lo < offset < hi:
            raise SystemExit('a Start branch enters the removed header guard')
        return offset - (hi - lo) if offset >= hi else offset
    rebased = rebased[:lo] + rebased[hi:]
    for action in old_actions:
        if lo <= action['off'] < hi or action['op'] not in (0x99, 0x9D):
            continue
        target = action['nxt'] + struct.unpack_from('<h', body, action['payload'])[0]
        struct.pack_into('<h', rebased, after_header_removal(action['payload']),
                         after_header_removal(target) - after_header_removal(action['nxt']))
    body = bytes(rebased)
    actions = iter_actions(body)
    returns = [(i, item) for i, item in enumerate(actions) if item['op'] == 0x3E]
    if len(returns) != 2:
        raise SystemExit('the headerless Start prefix must have two product label returns')
    descriptions = (LOCAL_START_TOOLTIP, '$9123872')
    interaction_projection = companion_interaction_projection()
    insertions = [(0, capture_native_start_argument() + slot_kind_arrow_projection() +
                      companion_level_layout_projection() + interaction_projection)]
    for (index, action), description in zip(returns, descriptions):
        if index < 2 or actions[index - 2]['op'] != 0x4F:
            raise SystemExit('a Start return no longer follows its existing label write')
        result_push = actions[index - 1]
        if body[result_push['off']:result_push['nxt']] != b'\x96\x01\x00\x02':
            raise SystemExit('a Start label branch no longer has its native return-value push')
        description_write = (local_description_write() if index == returns[0][0]
                             else native_description_restore())
        insertions.append((result_push['off'],
                           description_write + product_start_tooltip_write(description)))
    # Replace the two pinned local/VANILLA literal writes. The native setter argument is stored
    # before any projection; an empty internal refresh cannot erase it. If no native value
    # has arrived, omit the write while still applying the native description/tooltip path.
    local_index = returns[0][0]
    if local_index < 10 or actions[local_index - 2]['op'] != 0x4F:
        raise SystemExit('the pinned local Start label write moved')
    local_start = actions[local_index - 10]['off']
    local_end = actions[local_index - 1]['off']
    original_local = body[local_start:local_end]
    if len(original_local) != 29 or sha256(original_local) != \
            'D54801C906292246C25D16A05BF9FDCF598FE26307F4E2C2BC0A6F5BF2D1E7C0':
        raise SystemExit('the pinned local Start label write identity moved')
    vanilla_index = returns[1][0]
    if vanilla_index < 10 or actions[vanilla_index - 2]['op'] != 0x4F:
        raise SystemExit('the pinned VANILLA label write moved')
    vanilla_start = actions[vanilla_index - 10]['off']
    vanilla_end = actions[vanilla_index - 1]['off']
    original_vanilla = body[vanilla_start:vanilla_end]
    if len(original_vanilla) != 29 or sha256(original_vanilla) != \
            'BC3944AF87ED22DAF0DB1DD39C024DE829791A3E724E0903878D0B9DDCC48168':
        raise SystemExit('the pinned VANILLA text write identity moved')
    # The original unregistered-control tail directly writes txt as well. An empty internal
    # refresh there must not erase a native label either; a real argument was captured above.
    if len(native_tail) != 29 or sha256(native_tail) != \
            '2678ED7D593D5168ADF76210AA05CC1F9F86F29F2401AF64C31978E44AB06CB1':
        raise SystemExit('the pinned unregistered native text write moved')
    tail_start = len(body) - len(native_tail)
    replacements = [(local_start, local_end, local_start_text_write()),
                    (vanilla_start, vanilla_end, restore_native_start_argument()),
                    (tail_start, len(body), restore_native_start_argument())]
    events = sorted([(at, at, block) for at, block in insertions] + replacements,
                    key=lambda event: (event[0], event[1]))
    new_body = bytearray()
    cursor = 0
    for start, end, block in events:
        if start < cursor:
            raise SystemExit('the Start setter edits overlap')
        new_body += body[cursor:start] + block
        cursor = end
    new_body += body[cursor:]
    boundaries = {item['off'] for item in actions} | {len(body)}
    def relocated(offset: int, *, source: bool) -> int:
        result = offset
        for start, end, block in events:
            if start == end:
                if start < offset or (source and start == offset):
                    result += len(block)
            elif start < offset < end:
                raise SystemExit('a Start branch enters the replaced native label write')
            elif end <= offset:
                result += len(block) - (end - start)
        return result
    for action in actions:
        if action['op'] not in (0x99, 0x9D):
            continue
        if any(start <= action['off'] < end for start, end, _ in replacements):
            raise SystemExit('a branch source is inside the replaced native label write')
        target = action['nxt'] + struct.unpack_from('<h', body, action['payload'])[0]
        if target not in boundaries:
            raise SystemExit('the Start setter has a branch outside its action boundaries')
        new_start = relocated(action['off'], source=True)
        new_next = new_start + action['nxt'] - action['off']
        new_payload = new_start + action['payload'] - action['off']
        displacement = relocated(target, source=False) - new_next
        if not -32768 <= displacement <= 32767:
            raise SystemExit('the Start metadata write moves a branch outside S16 range')
        struct.pack_into('<h', new_body, new_payload, displacement)
    new_actions = iter_actions(bytes(new_body))
    new_boundaries = {item['off'] for item in new_actions} | {len(new_body)}
    for action in new_actions:
        if action['op'] in (0x99, 0x9D):
            target = action['nxt'] + struct.unpack_from('<h', new_body, action['payload'])[0]
            if target not in new_boundaries:
                raise SystemExit('a relocated Start setter branch misses an action boundary')
    if len(new_body) > 0xFFFF:
        raise SystemExit('the Start setter exceeds AVM1 UI16 codeLen')
    delta = len(new_body) - len(input_body)
    body_end = hit['code_off'] + hit['code_len']
    # No frame-level branch may require a change outside this setter.
    for action in iter_actions(stream):
        if action['op'] not in (0x99, 0x9D):
            continue
        target = action['nxt'] + struct.unpack_from('<h', stream, action['payload'])[0]
        if (action['nxt'] >= body_end) != (target >= body_end):
            raise SystemExit('a frame-level branch crosses the Start setter; refusing a wider edit')
    new_stream = bytearray(stream[:hit['code_off']] + bytes(new_body) + stream[body_end:])
    struct.pack_into('<H', new_stream, hit['code_len_off'], len(new_body))
    new_stream = bytes(new_stream)
    enabled_hits = find_function_actions(new_stream, ('Receive_SetDropDownEnabled',))
    if len(enabled_hits) != 1:
        raise SystemExit('the native dropdown enabled receiver is absent or ambiguous')
    enabled_hit = enabled_hits[0]
    enabled_body = new_stream[enabled_hit['code_off']:enabled_hit['code_off'] +
                              enabled_hit['code_len']]
    if (len(enabled_body) != 32 or sha256(enabled_body) !=
            '02CE0B818C1466D117F9E4E51C3A6059B267C69A8C252404823D0DFE6A491219'):
        raise SystemExit('the native enabled receiver no longer matches its pinned 32-byte body')
    enabled_refresh = call_function('Receive_SetStartButtonText', [literal('')]) + bytes([POP])
    new_stream = append_to_function_body(new_stream, enabled_hit, enabled_refresh)
    if find_function_actions(new_stream, (LOCALE_RECEIVER,)):
        raise SystemExit('the owned locale receiver already exists')
    start_hit = find_function_actions(new_stream, ('Receive_SetStartButtonText',))[0]
    receiver_at = start_hit['off']
    root_actions = iter_actions(new_stream)
    root_boundaries = {item['off'] for item in root_actions} | {len(new_stream)}
    for action in root_actions:
        if action['op'] not in (0x99, 0x9D):
            continue
        target = action['nxt'] + struct.unpack_from('<h', new_stream, action['payload'])[0]
        if target not in root_boundaries or ((action['nxt'] >= receiver_at) != (target >= receiver_at)):
            raise SystemExit('a root branch crosses the owned locale receiver insertion')
    locale_receiver = locale_receiver_definition()
    new_stream = new_stream[:receiver_at] + locale_receiver + new_stream[receiver_at:]
    editable_functions = ('Receive_SetStartButtonText', 'Receive_SetDropDownEnabled', LOCALE_RECEIVER)
    if strip_named_functions(stream, editable_functions) != strip_named_functions(
            new_stream, editable_functions):
        raise SystemExit('the localization patch changed actions outside its declared receivers')
    new_getter_hits = find_function_actions(new_stream, ('Receive_GetTooltipInfo',))
    if len(new_getter_hits) != 1:
        raise SystemExit('the metadata patch changed tooltip getter identity')
    new_getter = new_getter_hits[0]
    if (new_stream[new_getter['code_off']:new_getter['code_off'] + new_getter['code_len']] !=
            getter_body):
        raise SystemExit('the metadata patch changed the native tooltip getter')
    out = bytearray(product_panel_data[:tag.off] + emit_long_tag(12, new_stream)
                    + product_panel_data[tag.body + tag.len:])
    struct.pack_into('<I', out, 4, len(out))
    parsed = Movie(bytes(out), 'product Start tooltip and slot-arrow result')
    if parsed.file_length != len(out) or len(parsed.tags) != len(mv.tags):
        raise SystemExit('the Start metadata rebuild changed tag count or FileLength')
    changed = [i for i, (before, after) in enumerate(zip(mv.tags, parsed.tags))
               if (product_panel_data[before.off:before.body + before.len] !=
                   bytes(out[after.off:after.body + after.len]) or before.code != after.code)]
    action_tag_index = next(i for i, candidate_tag in enumerate(mv.tags)
                            if candidate_tag is tag)
    changed_expected = [action_tag_index]
    if changed != changed_expected:
        raise SystemExit(f'the tooltip/slot-arrow action patch changed top-level tags outside the '
                         f'root DoAction: {changed}')
    return bytes(out), {
        'strategy': 'existing_start_setter_metadata',
        'input_size': len(data), 'output_size': len(out), 'delta': len(out) - len(data),
        'setter_delta': delta, 'native_description_target': description_target_facts,
        'map_preview_target': map_preview_facts,
        'slot_kind_arrows': arrow_facts,
        'random_level_native_skin': level_skin_facts,
        'random_level_accepted_arrow': accepted_arrow_facts,
        'random_level_compact_rows': compact_row_facts,
        'random_level_row_routes': row_route_facts,
        'setter': 'Receive_SetStartButtonText', 'setter_input_sha256': expected_setter_sha,
        'setter_output_sha256': sha256(bytes(new_body)),
        'setter_length_before': len(input_body), 'setter_length_after': len(new_body),
        'setter_rebased_headerless': True,
        'locale_receiver': LOCALE_RECEIVER, 'locale_receiver_fields': list(LOCALE_FIELDS),
        'locale_receiver_bytes': len(locale_receiver),
        'setter_native_fallback_sha256': sha256(native_tail),  # input bytes, not output
        'setter_native_fallback_projection': 'guarded last nonempty native argument',
        'companion_interaction_projection': {
            'authority': 'party_panel_mc.LssProjectCompanionHints',
            'rows': [1, 2], 'bytes': len(interaction_projection),
            'trigger': 'existing root Start setter after native mode/kind callbacks',
            'native_root_tooltip_getter_unchanged': True},
        'property': 'last_stand_btns.start_search.tooltip_description',
        'local_modes': {'SOLO': 1, 'AI': 2}, 'vanilla_item': 0,
        'local_description': descriptions[0], 'vanilla_description': descriptions[1],
        'local_native_description': LOCAL_LAST_STAND_DESCRIPTION,
        'vanilla_start_text': 'latest nonempty native setter argument; empty refresh preserves cache',
        'insertion_offsets_before_return_push': [at for at, _ in insertions],
        'insertion_lengths': [len(block) for _, block in insertions],
        'enabled_receiver': 'Receive_SetDropDownEnabled',
        'enabled_receiver_input_bytes': len(enabled_body),
        'enabled_receiver_refresh_bytes': len(enabled_refresh),
        'enabled_receiver_refresh': 'refresh slot-arrow enabled/alpha after native enabled state changes',
        'getter': 'Receive_GetTooltipInfo', 'getter_unchanged': True,
        'getter_sha256': sha256(getter_body),
    }


def strip_named_functions(stream: bytes, names) -> bytes:
    """Remove the named function actions for comparison of the remaining bytes.

    Callers require the rest of the stream to remain byte-identical.
    """
    out = bytearray()
    pos = 0
    for a in iter_actions(stream):
        if a['op'] in ACTION_FUNCS and a.get('name') in set(names):
            out += stream[pos:a['off']]
            pos = a['nxt']
    out += stream[pos:]
    return bytes(out)


# Preserve the pinned compact movie and arrow result as guarded intermediates.
OPEN_BASE_PIN = (138556, "C05C2C4EBDAC9D55D16F4AB71F8EA195068E26AD1D5306BA81EC522FC3BB4E15")
OPEN_SETTER_PIN = (48379, "2C4BA81B1A4490D1CA590FC1E94828D585F745D75160CBE37E0B3830408B9563")
OPEN_OLD_PROJECTION_PIN = (21111, '8E67EC6E4A5EDF6309751826D1C9F8B3E6EA8F4FF35A155ADA09EE0B6F03516F')
OPEN_INTERMEDIATE_PIN = (140860, "337E517B6BA7EE6CB37B63EC0CDF5F4A7B4B63A77B8C7177C5A1751F8F3DCE87")
OPEN_RESULT_PIN = (140860, "CBE891EBFBA925AE540B5B584AACC4DE3BD62EDCE586C0BA88B812F794CF2A83")
OPEN_LEVEL_EXPRESSIONS = (
    bytes.fromhex(
        '96 05 00 07 00 00 00 00 96 02 00 08 98 1c 96 05 00 07 01 00 00 00 4e '
        '96 02 00 08 be 52 96 05 00 07 02 00 00 00 49 96 05 00 07 00 00 00 00 '
        '96 02 00 08 98 1c 96 05 00 07 02 00 00 00 4e 96 02 00 08 be 52 '
        '96 05 00 07 03 00 00 00 49 12 10 96 05 00 07 04 00 00 00 '
        '96 05 00 07 02 00 00 00 96 02 00 08 e2 3d 17'),
    bytes.fromhex(
        '96 05 00 07 00 00 00 00 96 02 00 08 98 1c 96 05 00 07 01 00 00 00 4e '
        '96 02 00 08 be 52 96 05 00 07 02 00 00 00 49 96 05 00 07 00 00 00 00 '
        '96 02 00 08 98 1c 96 05 00 07 03 00 00 00 4e 96 02 00 08 be 52 '
        '96 05 00 07 03 00 00 00 49 12 10 96 05 00 07 05 00 00 00 '
        '96 05 00 07 02 00 00 00 96 02 00 08 e2 3d 17'),
)


def _open_need(condition: bool, reason: str) -> None:
    if not condition:
        raise ValueError(reason)


def _open_setter(data: bytes):
    movie = Movie(data)
    _open_need(movie.file_length == len(data), 'OPEN_MOVIE_LENGTH')
    matches = []
    for tag in movie.tags:
        if tag.code == 12:
            stream = data[tag.body:tag.body + tag.len]
            matches.extend((tag, stream, hit) for hit in
                           find_function_actions(stream, ('Receive_SetStartButtonText',)))
    _open_need(len(matches) == 1, 'OPEN_SETTER_UNIQUE')
    tag, stream, hit = matches[0]
    return movie, tag, stream, hit, stream[hit['code_off']:hit['nxt']]


def _open_level_expression_offsets(data: bytes) -> list[tuple[int, bytes]]:
    """Locate each exact native expression inside the unique pinned setter."""
    _, tag, _, hit, body = _open_setter(data)
    actions = iter_actions(body)
    _open_need(actions and actions[-1]['nxt'] == len(body), 'OPEN_SETTER_ACTION_FRAMING')
    boundaries = {action['off'] for action in actions} | {len(body)}
    result = []
    for expression in OPEN_LEVEL_EXPRESSIONS:
        _open_need(body.count(expression) == 1, 'OPEN_LEVEL_EXPRESSION_PIN')
        offset = body.index(expression)
        _open_need(offset in boundaries and offset + len(expression) in boundaries and
                   offset + 75 in boundaries and offset + 77 in boundaries,
                   'OPEN_LEVEL_ACTION_BOUNDARIES')
        absolute = tag.body + hit['code_off'] + offset
        _open_need(data[absolute:absolute + len(expression)] == expression,
                   'OPEN_LEVEL_EXPRESSION_BOUNDS')
        result.append((absolute, expression))
    return result


def _open_no_external_crossing(code: bytes, start: int, end: int) -> None:
    actions = iter_actions(code)
    _open_need(actions and actions[-1]['nxt'] == len(code), 'OPEN_ACTION_FRAMING')
    boundaries = {a['off'] for a in actions} | {len(code)}
    _open_need(start in boundaries and end in boundaries, 'OPEN_SPAN_BOUNDARIES')
    for action in actions:
        if action['op'] not in (0x99, 0x9D) or start <= action['off'] < end:
            continue
        _open_need(action['size'] == 2, 'OPEN_BRANCH_SIZE')
        target = action['nxt'] + struct.unpack_from('<h', code, action['payload'])[0]
        _open_need(target in boundaries and not start < target < end, 'OPEN_BRANCH_ENTERS_SPAN')
        _open_need(not ((action['off'] < start and target >= end) or
                        (action['off'] >= end and target <= start)), 'OPEN_BRANCH_CROSSES_SPAN')


def _open_check_projection(code: bytes) -> None:
    actions = iter_actions(code)
    _open_need(actions and actions[-1]['nxt'] == len(code), 'OPEN_PROJECTION_FRAMING')
    boundaries = {a['off'] for a in actions} | {len(code)}
    for action in actions:
        if action['op'] in (0x99, 0x9D):
            _open_need(action['size'] == 2, 'OPEN_PROJECTION_BRANCH_SIZE')
            target = action['nxt'] + struct.unpack_from('<h', code, action['payload'])[0]
            _open_need(target in boundaries, 'OPEN_PROJECTION_BRANCH_TARGET')
        elif action['op'] in ACTION_FUNCS:
            _open_check_projection(code[action['code_off']:action['nxt']])


def open_slot_arrows(data: bytes) -> tuple[bytes, dict]:
    """Create the pinned four-kind intermediate with an exact inverse."""
    _open_need((len(data), sha256(data)) == OPEN_BASE_PIN, 'OPEN_BASE_PIN')
    movie, tag, stream, hit, body = _open_setter(data)
    _open_need((len(body), sha256(body)) == OPEN_SETTER_PIN, 'OPEN_SETTER_PIN')
    old = slot_kind_arrow_projection()
    _open_need((len(old), sha256(old)) == OPEN_OLD_PROJECTION_PIN and body.count(old) == 1,
               'OPEN_OLD_PROJECTION_PIN')
    start = body.index(old)
    _open_need(start == 193 and body[:start] == capture_native_start_argument(), 'OPEN_START_PREFIX')
    _open_no_external_crossing(stream, hit['off'], hit['nxt'])
    _open_no_external_crossing(body, start, start + len(old))
    new = slot_kind_arrow_projection(four_choices=True)
    _open_check_projection(new)
    changed_body = body[:start] + new + body[start + len(old):]
    _open_need(len(changed_body) <= 0xFFFF, 'OPEN_SETTER_LENGTH')
    changed_stream = bytearray(stream[:hit['code_off']] + changed_body + stream[hit['nxt']:])
    struct.pack_into('<H', changed_stream, hit['code_len_off'], len(changed_body))
    changed_stream = bytes(changed_stream)
    _open_need(strip_named_functions(stream, ('Receive_SetStartButtonText',)) ==
               strip_named_functions(changed_stream, ('Receive_SetStartButtonText',)),
               'OPEN_OTHER_RECEIVERS_CHANGED')
    output = bytearray(data[:tag.off] + emit_long_tag(12, changed_stream) + data[tag.body + tag.len:])
    struct.pack_into('<I', output, 4, len(output))
    output = bytes(output)
    result, new_tag, new_stream, new_hit, new_body = _open_setter(output)
    index = next(i for i, item in enumerate(movie.tags) if item is tag)
    _open_need(len(result.tags) == len(movie.tags) and
               [i for i, (a, b) in enumerate(zip(movie.tags, result.tags)) if a.raw != b.raw] == [index],
               'OPEN_OTHER_TAGS_CHANGED')
    _open_need(new_body == changed_body, 'OPEN_SETTER_READBACK')
    _open_no_external_crossing(new_stream, new_hit['off'], new_hit['nxt'])
    _open_no_external_crossing(new_body, start, start + len(new))
    restored_stream = bytearray(new_stream[:new_hit['code_off']] + new_body[:start] + old +
                                new_body[start + len(new):] + new_stream[new_hit['nxt']:])
    struct.pack_into('<H', restored_stream, new_hit['code_len_off'], len(body))
    _open_need(bytes(restored_stream) == stream, 'OPEN_ROOT_INVERSE')
    restored = bytearray(output[:new_tag.off] + data[tag.off:tag.body + tag.len] +
                         output[new_tag.body + new_tag.len:])
    struct.pack_into('<I', restored, 4, len(restored))
    _open_need(bytes(restored) == data, 'OPEN_MOVIE_INVERSE')
    _open_need((len(output), sha256(output)) == OPEN_INTERMEDIATE_PIN, 'OPEN_INTERMEDIATE_PIN')
    return output, {'baseline_sha256': OPEN_BASE_PIN[1], 'intermediate_sha256': sha256(output),
                    'start_prefix_bytes': start, 'unchanged_tags': len(movie.tags) - 1,
                    'root_inverse': True, 'movie_inverse': True}


def derive_open_slots(data: bytes) -> tuple[bytes, dict]:
    """Hide both absent kinds' levels after the pinned four-choice arrow transform."""
    intermediate, facts = open_slot_arrows(data)
    result = bytearray(intermediate)
    offsets = _open_level_expression_offsets(intermediate)
    for start, expression in offsets:
        _open_need(intermediate[start:start + len(expression)] == expression, 'OPEN_LEVEL_EXPRESSION_PIN')
        offset = start + 75
        _open_need(intermediate[offset:offset + 2] == b'\x49\x12', 'OPEN_LEVEL_COMPARE_PIN')
        result[offset:offset + 2] = b'\x4D\x67'
    output = bytes(result)
    restored = bytearray(output)
    for start, _ in offsets:
        offset = start + 75
        _open_need(output[offset:offset + 2] == b'\x4D\x67', 'OPEN_LEVEL_READBACK')
        restored[offset:offset + 2] = b'\x49\x12'
    _open_need(bytes(restored) == intermediate, 'OPEN_LEVEL_INVERSE')
    prefix = capture_native_start_argument()
    _, _, _, _, before_body = _open_setter(intermediate)
    _, _, _, _, after_body = _open_setter(output)
    _open_need(len(prefix) == 193 and before_body[:len(prefix)] == prefix and
               after_body[:len(prefix)] == prefix, 'OPEN_START_PREFIX_CHANGED')
    _open_need((len(output), sha256(output)) == OPEN_RESULT_PIN, 'OPEN_RESULT_PIN')
    return output, {**facts, 'bytes': len(output), 'sha256': sha256(output),
                    'level_expression_inverse': True}


def derive_start_availability(data: bytes) -> tuple[bytes, dict]:
    """Apply a local composition restriction to the current native enable state."""
    _open_need((len(data), sha256(data)) == OPEN_RESULT_PIN, 'START_AVAILABILITY_INPUT_PIN')
    movie, tag, stream, _, _ = _open_setter(data)
    native = 'Receive_SetStartButtonEnabled'
    receiver = 'Receive_SetLssAiCompositionBlocked'
    hits = find_function_actions(stream, (native,))
    _open_need(len(hits) == 1 and not find_function_actions(stream, (receiver,)), 'START_ENABLE_RECEIVER_UNIQUE')
    hit = hits[0]
    old_body = stream[hit['code_off']:hit['nxt']]
    _open_need(sha256(old_body) == '1AEA37A5732657AE566F034741B611FAED16B3FA155A9B8818F3ABBD80A106D6',
               'START_ENABLE_RECEIVER_PIN')
    _open_no_external_crossing(stream, hit['off'], hit['nxt'])

    button = _as_global('g_startButton')
    native_field = '_lssNativeStartEnabled'
    blocked_field = '_lssAiCompositionBlocked'
    value = enc_push([reg(1)])
    stored = _as_member(button, native_field)
    blocked = _as_member(button, blocked_field)

    def apply_enabled(enabled: bytes, restriction: bytes) -> bytes:
        effective = enabled + restriction + bytes([NOT, 0x10])  # And
        return _as_call_method(button, 'SetEnabled', (effective,)) + bytes([POP])

    native_body = _as_set_member(button, native_field, value) + apply_enabled(value, blocked)
    capture = _as_if_true(_as_defined(stored) + bytes([NOT]),
                          _as_set_member(button, native_field, _as_member(button, 'm_enabled')))
    changed = blocked + bytes([NOT, NOT]) + value + bytes([0x49, NOT])
    restriction_body = _as_if_true(changed, capture + _as_set_member(button, blocked_field, value)
                                   + apply_enabled(stored, value))
    _open_check_projection(native_body)
    _open_check_projection(restriction_body)
    native_header = bytearray(stream[hit['off']:hit['code_off']])
    struct.pack_into('<H', native_header, hit['code_len_off'] - hit['off'], len(native_body))
    replacement = bytes(native_header) + native_body
    replacement += enc_define_function2(receiver, 1, 2, 0x002A, [(1, 'blocked')], restriction_body)
    changed_stream = stream[:hit['off']] + replacement + stream[hit['nxt']:]
    _open_need(strip_named_functions(stream, (native,)) ==
               strip_named_functions(changed_stream, (native, receiver)), 'START_AVAILABILITY_OTHER_ACTIONS')

    output = bytearray(data[:tag.off] + emit_long_tag(12, changed_stream) + data[tag.body + tag.len:])
    struct.pack_into('<I', output, 4, len(output))
    output = bytes(output)
    result, rewritten, _, _, _ = _open_setter(output)
    index = next(i for i, item in enumerate(movie.tags) if item is tag)
    _open_need(len(result.tags) == len(movie.tags) and
               [i for i, (a, b) in enumerate(zip(movie.tags, result.tags)) if a.raw != b.raw] == [index],
               'START_AVAILABILITY_OTHER_TAGS')
    restored = bytearray(output[:rewritten.off] + tag.raw + output[rewritten.body + rewritten.len:])
    struct.pack_into('<I', restored, 4, len(restored))
    _open_need(bytes(restored) == data, 'START_AVAILABILITY_INVERSE')
    return output, {'bytes': len(output), 'sha256': sha256(output), 'movie_inverse': True}


START_AVAILABILITY_PIN = (141397, '5E23507307D3A82B0F340719C31B63D505CEEA1CA79709A6451342724A6E1054')
POPULATE_EX_PIN = (346, '32018AEE1F08651C5B83460382D1F6BEF77FE109F40BAE652683A65BD7B0D50A')
SET_SELECTION_PIN = (52, '77CEC65709B955A8248054B0803C4F9B5C8D9126A3123F02F9DA2957A8FF774C')
ON_CLICK_START_PIN = (36, '4F9E0CADCFE02DAF63E78E019A6C95717783C5DFCFB2CBE095EFA86D9DCD2F31')
SET_START_TEXT_PIN = (50683, '035F1555BE84633250A6A49E1296C4643EDC4D5879DC956F551DA3C725FC4E53')
SLOT_LAYOUT_RET_OFFSETS = (49423, 50238)
SLOT_LAYOUT_RET_OPCODES = b'\x96\x01\x00\x02\x3e'
SEL_SOLO_MODE_OLD = bytes.fromhex(
    '96020004024b96020008a59602000401960500070300000096020008a61c96020008a75217'
    '9602000896960500070100000096020008a83d17'
)


def _callback_no_pool_references(code: bytes) -> None:
    _open_check_projection(code)
    for action in iter_actions(code):
        _open_need(action['op'] != 0x88, 'LOBBY_CALLBACK_CONSTANT_POOL')
        if action['op'] in ACTION_FUNCS:
            _callback_no_pool_references(code[action['code_off']:action['nxt']])
        elif action['op'] == 0x96:
            pos, end = action['payload'], action['nxt']
            while pos < end:
                kind = code[pos]
                pos += 1
                _open_need(kind not in (8, 9), 'LOBBY_CALLBACK_POOL_REF')
                if kind == 0:
                    term = code.find(b'\0', pos, end)
                    _open_need(term >= pos, 'LOBBY_CALLBACK_STRING')
                    pos = term + 1
                else:
                    sizes = {1: 4, 2: 0, 3: 0, 4: 1, 5: 1, 6: 8, 7: 4}
                    _open_need(kind in sizes, 'LOBBY_CALLBACK_PUSH_KIND')
                    pos += sizes[kind]
                _open_need(pos <= end, 'LOBBY_CALLBACK_PUSH_BOUNDS')
            _open_need(pos == end, 'LOBBY_CALLBACK_PUSH_END')


def _splice_inner_prefix(outer_body: bytes, inner_name: str, expected: bytes, prefix: bytes) -> tuple[bytes, int]:
    hits = find_function_actions(outer_body, (inner_name,))
    _open_need(len(hits) == 1, 'LOBBY_INNER_UNIQUE_' + inner_name)
    hit = hits[0]
    inner_body = outer_body[hit['code_off']:hit['nxt']]
    _open_need(inner_body == expected, 'LOBBY_INNER_PIN_' + inner_name)
    outer_actions = iter_actions(outer_body)
    _open_need(outer_actions and outer_actions[-1]['nxt'] == len(outer_body), 'OPEN_ACTION_FRAMING')
    boundaries = {a['off'] for a in outer_actions} | {len(outer_body)}
    _open_need(hit['off'] in boundaries and hit['nxt'] in boundaries, 'OPEN_SPAN_BOUNDARIES')
    new_inner = bytearray(outer_body[hit['off']:hit['code_off']] + prefix + inner_body)
    struct.pack_into('<H', new_inner, hit['code_len_off'] - hit['off'], len(prefix) + len(inner_body))
    changed = bytearray(outer_body[:hit['off']] + new_inner + outer_body[hit['nxt']:])
    delta = len(prefix)
    for action in outer_actions:
        if action['op'] not in (0x99, 0x9D) or hit['off'] <= action['off'] < hit['nxt']:
            continue
        _open_need(action['size'] == 2, 'LOBBY_OUTER_BRANCH_SIZE')
        target = action['nxt'] + struct.unpack_from('<h', outer_body, action['payload'])[0]
        _open_need(target in boundaries and not hit['off'] < target < hit['nxt'], 'LOBBY_OUTER_BRANCH_ENTERS_INNER')
        src_shift = delta if action['off'] >= hit['nxt'] else 0
        tgt_shift = delta if target >= hit['nxt'] else 0
        disp = target + tgt_shift - action['nxt'] - src_shift
        _open_need(-32768 <= disp <= 32767, 'LOBBY_OUTER_BRANCH_RANGE')
        struct.pack_into('<h', changed, action['payload'] + src_shift, disp)
    _open_check_projection(bytes(changed))
    return bytes(changed), hit['code_off']


def _replace_root_function(stream: bytes, name: str, new_body: bytes, trailer: bytes = b'') -> bytes:
    hits = find_function_actions(stream, (name,))
    _open_need(len(hits) == 1, 'LOBBY_FUNCTION_UNIQUE_' + name)
    hit = hits[0]
    _open_no_external_crossing(stream, hit['off'], hit['nxt'])
    _open_need(len(new_body) <= 0xFFFF, 'LOBBY_FUNCTION_SIZE_' + name)
    header = bytearray(stream[hit['off']:hit['code_off']])
    struct.pack_into('<H', header, hit['code_len_off'] - hit['off'], len(new_body))
    return stream[:hit['off']] + bytes(header) + new_body + trailer + stream[hit['nxt']:]


LEVEL_TYPOGRAPHY_TIERS = (
    ((1600, 70), (100, 70), (67, 5), 3),
    ((1600, 70), 0, (67, 5), 3),
    ((1500, 70), 0, 14, (7, 2)),
    ((1400, 70), 0, (74, 5), (21, 5)),
    ((1300, 70), 0, (31, 2), 5),
)


def _level_tier_expr(val: int | tuple[int, int]) -> bytes:
    if isinstance(val, tuple):
        return enc_push([number(val[0]), number(val[1])]) + bytes([0x0D])
    return enc_push([number(val)])


def _companion_level_fmt_body() -> bytes:
    btn_arg = enc_push([reg(1)])
    sel_arg = enc_push([reg(2)])
    size_arg = enc_push([reg(3)])
    ls_arg = enc_push([reg(4)])
    y_arg = enc_push([reg(5)])
    undefined = enc_push([b'\x03'])
    state_body = b''
    for state in ('', 'up', 'over', 'down', 'toggled_on', 'disabled'):
        clip = _as_member(btn_arg, state) if state else btn_arg
        caption = _as_member(clip, 'caption')
        fmt_v = avm.variable('fmt')
        apply_fmt = (
            _as_set_member(fmt_v, 'size', size_arg)
            + _as_set_member(fmt_v, 'letterSpacing', ls_arg)
            + _as_set_member(fmt_v, 'align', enc_push([literal('left')]))
            + _as_call_method(caption, 'setTextFormat', (fmt_v,))
            + bytes([POP])
            + _as_call_method(caption, 'setNewTextFormat', (fmt_v,))
            + bytes([POP])
        )
        one = (
            _as_set_member(caption, '_xscale', enc_push([number(100)]))
            + _as_set_member(caption, '_width', enc_push([number(120)]))
            + _as_set_member(caption, '_height', enc_push([number(44)]))
            + _as_set_member(caption, '_yscale', enc_push([number(100)]))
            + _as_set_member(caption, '_y', y_arg)
            + _as_set_member(
                caption,
                '_xscale',
                avm.choose(
                    sel_arg,
                    enc_push([number(7000), number(29)]) + bytes([0x0D]),
                    enc_push([number(100)]),
                ),
            )
            + avm.local('fmt', _as_call_method(caption, 'getTextFormat'))
            + avm.guarded(avm.defined(fmt_v), apply_fmt)
        )
        state_body += avm.guarded(avm.defined(caption), one)
    body = avm.guarded(avm.defined(btn_arg), state_body) + undefined + b'\x3E'
    _open_check_projection(body)
    return body


def _companion_level_fit_body() -> bytes:
    box_arg = enc_push([reg(1)])
    bool_false = enc_push([b'\x05\x00'])
    bool_true = enc_push([b'\x05\x01'])
    undefined = enc_push([b'\x03'])
    done = undefined + b'\x3E'
    clip_v = avm.variable('clip')
    list_v = avm.variable('listBox')
    count_v = avm.variable('count')
    body = avm.guarded(avm.defined(box_arg) + b'\x12', done)
    body += avm.local('clip', _as_call_method(box_arg, 'GetMC'))
    body += avm.guarded(
        avm.all_of(avm.defined(clip_v), _as_member(clip_v, '_visible') + bool_true + b'\x66') + b'\x12',
        done,
    )
    body += avm.local('listBox', _as_member(box_arg, 'm_listBox'))
    body += avm.local('count', _as_call_method(box_arg, 'GetItemCount'))
    body += avm.guarded(avm.all_of(avm.defined(list_v), count_v + avm.number(0) + b'\x67') + b'\x12', done)
    body += avm.local('maxW', avm.number(0))
    body += avm.local('maxLen', avm.number(0))
    body += avm.local('widestCap', undefined)
    body += avm.local('i', avm.number(0))
    i_v = avm.variable('i')
    item_v = avm.variable('item')
    btn_v = avm.variable('btn')
    cap_v = avm.variable('cap')
    pfmt_v = avm.variable('pfmt')
    tw_v = avm.variable('tw')
    maxw_v = avm.variable('maxW')
    maxlen_v = avm.variable('maxLen')
    tlen_v = avm.variable('tlen')
    wcap_v = avm.variable('widestCap')
    t0 = LEVEL_TYPOGRAPHY_TIERS[0]
    probe_cap = (
        avm.guarded(
            avm.defined(_as_member(cap_v, 'text')),
            avm.local('tlen', _as_member(avm.concat(avm.literal(''), _as_member(cap_v, 'text')), 'length'))
            + avm.guarded(
                tlen_v + maxlen_v + b'\x67',
                avm.literal('maxLen') + tlen_v + b'\x1D',
            ),
        )
        + _as_set_member(cap_v, '_xscale', enc_push([number(100)]))
        + _as_set_member(cap_v, '_yscale', enc_push([number(100)]))
        + _as_set_member(cap_v, '_width', enc_push([number(400)]))
        + avm.local('pfmt', _as_call_method(cap_v, 'getTextFormat'))
        + avm.guarded(
            avm.defined(pfmt_v),
            _as_set_member(pfmt_v, 'size', _level_tier_expr(t0[0]))
            + _as_set_member(pfmt_v, 'letterSpacing', _level_tier_expr(t0[1]))
            + _as_set_member(pfmt_v, 'align', avm.literal('left'))
            + _as_call_method(cap_v, 'setTextFormat', (pfmt_v,))
            + bytes([POP]),
        )
        + avm.local('tw', _as_member(cap_v, 'textWidth'))
        + avm.guarded(
            avm.all_of(avm.equal(tw_v + b'\x44', avm.literal('number')), tw_v + maxw_v + b'\x67'),
            avm.literal('maxW') + tw_v + b'\x1D'
            + avm.literal('widestCap') + cap_v + b'\x1D',
        )
    )
    loop_step = (
        avm.local('item', _as_call_method(list_v, 'GetItem', (i_v,)))
        + avm.local('btn', undefined)
        + avm.guarded(
            avm.all_of(avm.defined(item_v), avm.defined(_as_member(item_v, 'btn'))),
            avm.literal('btn') + _as_call_method(_as_member(item_v, 'btn'), 'GetButtonMovieClip') + b'\x1D',
        )
        + avm.local('cap', undefined)
        + avm.guarded(
            avm.defined(btn_v),
            avm.choose(
                avm.all_of(
                    avm.defined(_as_member(btn_v, 'up')),
                    avm.defined(_as_member(_as_member(btn_v, 'up'), 'caption')),
                ),
                avm.literal('cap') + _as_member(_as_member(btn_v, 'up'), 'caption') + b'\x1D',
                avm.literal('cap') + _as_member(btn_v, 'caption') + b'\x1D',
            ),
        )
        + avm.guarded(avm.defined(cap_v), probe_cap)
        + avm.literal('i') + i_v + avm.number(1) + b'\x47\x1D'
    )
    body += avm.while_true(i_v + count_v + bytes([LESS2]), loop_step)

    def _assign_tier(tier_idx: int) -> bytes:
        sz, ls, sy, py = LEVEL_TYPOGRAPHY_TIERS[tier_idx]
        return (
            avm.literal('winSize') + _level_tier_expr(sz) + b'\x1D'
            + avm.literal('winLs') + _level_tier_expr(ls) + b'\x1D'
            + avm.literal('winSelY') + _level_tier_expr(sy) + b'\x1D'
            + avm.literal('winPopY') + _level_tier_expr(py) + b'\x1D'
        )

    def _init_tier(tier_idx: int) -> bytes:
        sz, ls, sy, py = LEVEL_TYPOGRAPHY_TIERS[tier_idx]
        return (
            avm.local('winSize', _level_tier_expr(sz))
            + avm.local('winLs', _level_tier_expr(ls))
            + avm.local('winSelY', _level_tier_expr(sy))
            + avm.local('winPopY', _level_tier_expr(py))
        )

    body += _init_tier(4)
    body += avm.local('picked', bool_false)
    body += avm.local('mw', avm.number(0))
    fallback_branch = (
        _assign_tier(2)
        + avm.guarded(maxlen_v + avm.number(9) + b'\x49', _assign_tier(1))
        + avm.guarded(maxlen_v + avm.number(8) + b'\x67\x12', _assign_tier(0))
    )
    mw_v = avm.variable('mw')
    probe_more = b''
    for tidx in (1, 2, 3):
        tsz, tls, _, _ = LEVEL_TYPOGRAPHY_TIERS[tidx]
        wfmt_v = avm.variable('wfmt')
        probe_step = (
            avm.local('wfmt', _as_call_method(wcap_v, 'getTextFormat'))
            + avm.guarded(
                avm.defined(wfmt_v),
                _as_set_member(wfmt_v, 'size', _level_tier_expr(tsz))
                + _as_set_member(wfmt_v, 'letterSpacing', _level_tier_expr(tls))
                + _as_set_member(wfmt_v, 'align', avm.literal('left'))
                + _as_call_method(wcap_v, 'setTextFormat', (wfmt_v,))
                + bytes([POP]),
            )
            + avm.literal('mw') + _as_member(wcap_v, 'textWidth') + b'\x1D'
            + avm.guarded(
                avm.all_of(
                    avm.equal(mw_v + b'\x44', avm.literal('number')),
                    mw_v + avm.number(0) + b'\x67',
                    mw_v + avm.number(114) + b'\x67\x12',
                ),
                _assign_tier(tidx) + avm.literal('picked') + bool_true + b'\x1D',
            )
        )
        probe_more += avm.guarded(avm.variable('picked') + b'\x12', probe_step)
    measure_branch = avm.choose(
        maxw_v + avm.number(114) + b'\x67\x12',
        _assign_tier(0),
        probe_more,
    )
    use_fallback = (maxw_v + avm.number(0) + b'\x67\x12') + (avm.defined(wcap_v) + b'\x12') + b'\x11'
    body += avm.choose(use_fallback, fallback_branch, measure_branch)
    sel_clip = _as_member(clip_v, 'selected_item_mc')
    body += avm.guarded(
        avm.defined(sel_clip),
        call_function_actions(
            'LssApplyCompanionLevelFmt',
            (sel_clip, bool_true, avm.variable('winSize'), avm.variable('winLs'), avm.variable('winSelY')),
        ) + bytes([POP]),
    )
    j_v = avm.variable('j')
    ritem_v = avm.variable('ritem')
    body += avm.local('j', avm.number(0))
    apply_rows = (
        avm.local('ritem', _as_call_method(list_v, 'GetItem', (j_v,)))
        + avm.guarded(
            avm.all_of(avm.defined(ritem_v), avm.defined(_as_member(ritem_v, 'btn'))),
            call_function_actions(
                'LssApplyCompanionLevelFmt',
                (
                    _as_call_method(_as_member(ritem_v, 'btn'), 'GetButtonMovieClip'),
                    bool_false,
                    avm.variable('winSize'),
                    avm.variable('winLs'),
                    avm.variable('winPopY'),
                ),
            ) + bytes([POP]),
        )
        + avm.literal('j') + j_v + avm.number(1) + b'\x47\x1D'
    )
    body += avm.while_true(j_v + count_v + bytes([LESS2]), apply_rows)
    body += done
    _open_check_projection(body)
    return body


def derive_lobby_callbacks(data: bytes) -> tuple[bytes, dict]:
    """Add C++-owned lobby/start routing callbacks without modifying native detours."""
    _open_need((len(data), sha256(data)) == START_AVAILABILITY_PIN, 'LOBBY_CALLBACKS_INPUT_PIN')
    movie, tag, stream, _, _ = _open_setter(data)
    routing_fn = 'Receive_SetLssStartRouting'
    slot_layout_apply_fn = 'LssApplyPartySlotLayout'
    slot_layout_fn = 'Receive_SetLssPartySlotLayout'
    tooltip_override_fn = 'Receive_SetLssStartTooltipOverride'
    guest_ro_fn = 'Receive_SetLssGuestReadOnly'
    apply_fmt_fn = 'LssApplyCompanionLevelFmt'
    fit_box_fn = 'LssFitCompanionLevelBox'
    for added_name in (
        routing_fn, slot_layout_apply_fn, slot_layout_fn,
        tooltip_override_fn, guest_ro_fn, apply_fmt_fn, fit_box_fn,
    ):
        _open_need(not find_function_actions(stream, (added_name,)), 'LOBBY_ROUTING_RECEIVER_EXISTS')

    bool_false = enc_push([b'\x05\x00'])
    bool_true = enc_push([b'\x05\x01'])
    undefined = enc_push([b'\x03'])
    ret_false = bool_false + b'\x3E'
    ret_true = bool_true + b'\x3E'
    ret_undef = undefined + b'\x3E'
    boxes = avm.variable('g_dropDownBoxes')

    def _ready_guards(index_expr: bytes, on_fail: bytes) -> bytes:
        box = boxes + index_expr + b'\x4E'
        return (avm.guarded(avm.defined(boxes) + b'\x12', on_fail)
                + avm.guarded(index_expr + avm.member(boxes, 'length') + b'\x48\x12', on_fail)
                + avm.guarded(avm.defined(box) + b'\x12', on_fail))

    def _exec_callback(target: bytes, name: str, arg: bytes) -> bytes:
        return avm.call_method(avm.variable('FEMovieLoader'), 'ExecuteCallback',
                               (target, avm.literal(name), arg)) + b'\x17'

    # 1. Start-routing and 2-human party slot-layout setters called by C++ after registration.
    routing_body = (
        avm.literal('g_lssStartCallbackOwned') + enc_push([reg(1)]) + bool_true + b'\x66\x1D'
        + avm.literal('g_lssVanillaStartAllowed') + enc_push([reg(2)]) + bool_true + b'\x66\x1D'
    )
    _callback_no_pool_references(routing_body)
    routing_def = enc_define_function2(routing_fn, 2, 3, 0x002A,
                                       [(1, 'owned'), (2, 'vanillaAllowed')], routing_body)

    panel = avm.variable('last_stand_info_mc')
    pp = avm.variable('party_panel_mc')
    pp_arr = avm.member(pp, 'g_partyMCArray')
    pp_ready = avm.all_of(avm.defined(pp), avm.defined(pp_arr))
    box0 = avm.variable('box0')
    box1 = avm.variable('box1')
    lev0 = avm.variable('lev0')
    restore_box0 = avm.guarded(
        avm.all_of(avm.defined(box0), avm.defined(avm.member(box0, '_lss_native_y'))),
        avm.set_member(box0, '_y', avm.member(box0, '_lss_native_y')),
    )

    def _set_native_rank(row_index: int, extra_cond: bytes | None = None) -> bytes:
        row = pp_arr + avm.number(row_index) + b'\x4E'
        native_vis = avm.member(row, 'lssNativeRankVisible')
        rank_txt = avm.member(row, 'rank_txt')
        vis_val = native_vis if extra_cond is None else (native_vis + extra_cond + b'\x10')
        cond = avm.all_of(
            pp_ready, avm.defined(row),
            avm.equal(native_vis + b'\x44', avm.literal('boolean')),
            avm.defined(rank_txt),
        )
        return avm.guarded(cond, avm.set_member(rank_txt, '_visible', vis_val))

    def _lock_open_slot(slot: int) -> bytes:
        kind_idx = 2 + slot
        lev_idx = 4 + slot
        prefix = f'ai{slot + 1}kind'
        out = (
            call_function_actions('Receive_SetDropDownVisible', (avm.number(kind_idx), bool_false)) + b'\x17'
            + call_function_actions('Receive_SetDropDownVisible', (avm.number(lev_idx), bool_false)) + b'\x17'
        )
        for suffix in ('prev', 'next'):
            clip = avm.member(panel, prefix + suffix)
            out += avm.set_member(clip, '_visible', bool_false)
            out += avm.set_member(avm.member(clip, 'arrow_btn'), 'enabled', bool_false)
        return out

    lev0_visible = avm.all_of(avm.defined(lev0), avm.equal(avm.member(lev0, '_visible'), bool_true))
    swap_body = (
        avm.local('cap0y', avm.member(avm.member(panel, 'ai1kindcaption'), '_y'))
        + avm.guarded(
            avm.all_of(avm.defined(box0), avm.defined(box1)),
            avm.guarded(
                avm.defined(avm.member(box0, '_lss_native_y')) + b'\x12',
                avm.set_member(box0, '_lss_native_y', avm.member(box0, '_y')),
            ) + avm.set_member(box0, '_y', avm.member(box1, '_y')),
        )
        + b''.join(
            avm.set_member(
                avm.member(panel, 'ai1kind' + suffix), '_y',
                avm.member(avm.member(panel, 'ai2kind' + suffix), '_y'),
            )
            for suffix in ('prev', 'caption', 'next')
        )
        + avm.set_member(avm.member(panel, 'ai2kindcaption'), '_y', avm.variable('cap0y'))
        + avm.guarded(lev0_visible, avm.set_member(lev0, '_y', enc_push([number(1687), number(5)]) + b'\x0D'))
        + _lock_open_slot(1)
        + _set_native_rank(1)
        + _set_native_rank(2, lev0_visible + b'\x12')
    )
    o2_body = restore_box0 + _lock_open_slot(0) + _set_native_rank(1)
    in_2h_ai = avm.all_of(
        avm.equal(avm.call_method(boxes + avm.number(1) + b'\x4E', 'GetSelectedItem'), avm.number(2)),
        avm.variable('g_lssHideRow1') + bool_true + b'\x66',
    )
    apply_guard = avm.all_of(
        avm.defined(boxes),
        avm.member(boxes, 'length') + avm.number(6) + b'\x48\x12',
        avm.defined(panel),
    )
    guest_hide_arrows = b''.join(
        avm.set_member(avm.member(panel, f'ai{slot + 1}kind{suffix}'), '_visible', bool_false)
        + avm.set_member(
            avm.member(avm.member(panel, f'ai{slot + 1}kind{suffix}'), 'arrow_btn'),
            'enabled',
            bool_false,
        )
        for slot in (0, 1)
        for suffix in ('prev', 'next')
    )
    guest_ro_levels = (
        call_function_actions('Receive_SetDropDownVisible', (avm.number(4), bool_false)) + b'\x17'
        + call_function_actions('Receive_SetDropDownVisible', (avm.number(5), bool_false)) + b'\x17'
        + _set_native_rank(1)
        + _set_native_rank(2)
    )
    guest_ai_ro = avm.all_of(
        avm.equal(avm.call_method(boxes + avm.number(1) + b'\x4E', 'GetSelectedItem'), avm.number(2)),
        avm.variable('g_lssGuestReadOnly') + bool_true + b'\x66',
    )
    both_open_body = (
        restore_box0
        + _lock_open_slot(0)
        + _lock_open_slot(1)
        + _set_native_rank(1)
        + _set_native_rank(2)
    )
    in_3h_ai = avm.all_of(
        avm.equal(avm.call_method(boxes + avm.number(1) + b'\x4E', 'GetSelectedItem'), avm.number(2)),
        avm.variable('g_lssLockBothOpen') + bool_true + b'\x66',
    )
    tooltip_mode_or_guest = (
        avm.equal(avm.call_method(boxes + avm.number(1) + b'\x4E', 'GetSelectedItem'), avm.number(2))
        + (avm.variable('g_lssGuestReadOnly') + bool_true + b'\x66')
        + b'\x11'
    )
    apply_inner = (
        avm.local('box0', avm.call_method(boxes + avm.number(2) + b'\x4E', 'GetMC'))
        + avm.local('box1', avm.call_method(boxes + avm.number(3) + b'\x4E', 'GetMC'))
        + avm.local('lev0', avm.call_method(boxes + avm.number(4) + b'\x4E', 'GetMC'))
        + avm.choose(
            in_3h_ai,
            both_open_body,
            avm.choose(
                in_2h_ai,
                avm.choose(avm.variable('g_lssSwapSlotRows') + bool_true + b'\x66', swap_body, o2_body),
                restore_box0,
            ),
        )
        + avm.guarded(guest_ai_ro, guest_hide_arrows + guest_ro_levels)
        + call_function_actions(fit_box_fn, (boxes + avm.number(4) + b'\x4E',)) + b'\x17'
        + call_function_actions(fit_box_fn, (boxes + avm.number(5) + b'\x4E',)) + b'\x17'
        + avm.guarded(
            avm.all_of(
                tooltip_mode_or_guest,
                avm.defined(avm.variable('last_stand_btns')),
                avm.defined(avm.member(avm.variable('last_stand_btns'), 'start_search')),
                _as_nonempty_string(avm.variable('g_lssStartTooltipOverride')),
            ),
            avm.set_member(
                avm.member(avm.variable('last_stand_btns'), 'start_search'),
                'tooltip_description',
                avm.variable('g_lssStartTooltipOverride'),
            ),
        )
    )
    apply_layout_body = avm.guarded(apply_guard, apply_inner) + undefined + b'\x3E'
    _callback_no_pool_references(apply_layout_body)
    apply_layout_def = enc_define_function2(slot_layout_apply_fn, 0, 2, 0x0026, [], apply_layout_body)

    apply_fmt_body = _companion_level_fmt_body()
    _callback_no_pool_references(apply_fmt_body)
    apply_fmt_def = enc_define_function2(
        apply_fmt_fn, 5, 6, 0x002A,
        [(1, 'button'), (2, 'selected'), (3, 'sizeVal'), (4, 'lsVal'), (5, 'yVal')],
        apply_fmt_body,
    )

    fit_box_body = _companion_level_fit_body()
    _callback_no_pool_references(fit_box_body)
    fit_box_def = enc_define_function2(fit_box_fn, 1, 2, 0x002A, [(1, 'box')], fit_box_body)

    slot_layout_body = (
        avm.literal('g_lssHideRow1') + enc_push([reg(1)]) + bool_true + b'\x66\x1D'
        + avm.literal('g_lssSwapSlotRows') + enc_push([reg(2)]) + bool_true + b'\x66\x1D'
        + avm.literal('g_lssLockBothOpen') + enc_push([reg(3)]) + bool_true + b'\x66\x1D'
        + call_function_actions('Receive_SetStartButtonText', (avm.literal(''),)) + b'\x17'
    )
    _callback_no_pool_references(slot_layout_body)
    slot_layout_def = enc_define_function2(
        slot_layout_fn, 3, 4, 0x002A,
        [(1, 'hideRow1'), (2, 'swapRows'), (3, 'lockBothOpen')],
        slot_layout_body,
    )

    tooltip_override_body = (
        avm.literal('g_lssStartTooltipOverride') + enc_push([reg(1)]) + b'\x1D'
        + call_function_actions('Receive_SetStartButtonText', (avm.literal(''),)) + b'\x17'
    )
    _callback_no_pool_references(tooltip_override_body)
    tooltip_override_def = enc_define_function2(
        tooltip_override_fn, 1, 2, 0x002A, [(1, 'tooltipText')], tooltip_override_body)

    guest_ro_body = (
        avm.literal('g_lssGuestReadOnly') + enc_push([reg(1)]) + bool_true + b'\x66\x1D'
        + call_function_actions('Receive_SetStartButtonText', (avm.literal(''),)) + b'\x17'
    )
    _callback_no_pool_references(guest_ro_body)
    guest_ro_def = enc_define_function2(
        guest_ro_fn, 1, 2, 0x002A, [(1, 'guestReadOnly')], guest_ro_body)

    # 1b. Splice LssApplyPartySlotLayout() before both early returns inside Receive_SetStartButtonText.
    setter_hits = find_function_actions(stream, ('Receive_SetStartButtonText',))
    _open_need(len(setter_hits) == 1, 'LOBBY_START_TEXT_UNIQUE')
    setter_body = stream[setter_hits[0]['code_off']:setter_hits[0]['nxt']]
    _open_need((len(setter_body), sha256(setter_body)) == SET_START_TEXT_PIN, 'LOBBY_START_TEXT_PIN')
    layout_call = call_function_actions(slot_layout_apply_fn, ()) + b'\x17'
    _callback_no_pool_references(layout_call)
    pos1, pos2 = SLOT_LAYOUT_RET_OFFSETS
    _open_need(setter_body[pos1:pos1 + len(SLOT_LAYOUT_RET_OPCODES)] == SLOT_LAYOUT_RET_OPCODES and
               setter_body[pos2:pos2 + len(SLOT_LAYOUT_RET_OPCODES)] == SLOT_LAYOUT_RET_OPCODES,
               'LOBBY_START_TEXT_RETURNS_PIN')
    setter_actions = iter_actions(setter_body)
    setter_bounds = {a['off'] for a in setter_actions} | {len(setter_body)}
    _open_need(pos1 in setter_bounds and pos2 in setter_bounds, 'LOBBY_START_TEXT_RET_BOUNDARIES')
    spliced_setter = bytearray(
        setter_body[:pos1] + layout_call + setter_body[pos1:pos2] + layout_call + setter_body[pos2:]
    )
    insert_len = len(layout_call)

    def _shift_forward(offset: int) -> int:
        return (insert_len if offset > pos1 else 0) + (insert_len if offset > pos2 else 0)

    for action in setter_actions:
        if action['op'] not in (0x99, 0x9D):
            continue
        _open_need(action['size'] == 2, 'LOBBY_START_TEXT_BRANCH_SIZE')
        target = action['nxt'] + struct.unpack_from('<h', setter_body, action['payload'])[0]
        _open_need(target in setter_bounds, 'LOBBY_START_TEXT_BRANCH_TARGET')
        new_nxt = action['nxt'] + _shift_forward(action['nxt'])
        new_tgt = target + _shift_forward(target)
        disp = new_tgt - new_nxt
        _open_need(-32768 <= disp <= 32767, 'LOBBY_START_TEXT_BRANCH_RANGE')
        struct.pack_into('<h', spliced_setter, action['payload'] + _shift_forward(action['nxt']), disp)
    new_setter_body = bytes(spliced_setter)
    _open_check_projection(new_setter_body)

    # 2. SelSoloModeCB routes click selection to OnLssGlobalModeChanged when bound.
    solo_prefix = avm.guarded(
        avm.variable('g_lssStartCallbackOwned') + bool_true + b'\x66',
        _exec_callback(enc_push([reg(1)]), 'OnLssGlobalModeChanged', enc_push([reg(2)]) + b'\x4B')
        + call_function('Receive_SetStartButtonText', [literal('')]) + b'\x17' + ret_undef,
    )
    _callback_no_pool_references(solo_prefix)

    # 3. PopulateDropDownListEx returns Bool availability status for indices >= 1.
    pop_hits = find_function_actions(stream, ('Receive_PopulateDropDownListEx',))
    _open_need(len(pop_hits) == 1, 'LOBBY_POPULATE_EX_UNIQUE')
    pop_body = stream[pop_hits[0]['code_off']:pop_hits[0]['nxt']]
    _open_need((len(pop_body), sha256(pop_body)) == POPULATE_EX_PIN, 'LOBBY_POPULATE_EX_PIN')
    pop_idx = avm.variable('lssDropDownIdx')
    pop_prefix = (avm.local('lssDropDownIdx', enc_push([reg(1)]) + avm.number(0) + b'\x4E')
                  + avm.guarded(pop_idx + avm.number(0) + b'\x67', _ready_guards(pop_idx, ret_false)))
    pop_suffix = avm.guarded(enc_push([reg(6)]) + avm.number(0) + b'\x67', ret_true)
    _callback_no_pool_references(pop_prefix)
    _callback_no_pool_references(pop_suffix)
    new_pop_body = pop_prefix + pop_body + pop_suffix
    _open_check_projection(new_pop_body)

    # 4. SetDropDownSelection returns Bool status and validates item bounds for indices >= 1.
    sel_hits = find_function_actions(stream, ('Receive_SetDropDownSelection',))
    _open_need(len(sel_hits) == 1, 'LOBBY_SET_SEL_UNIQUE')
    sel_body = stream[sel_hits[0]['code_off']:sel_hits[0]['nxt']]
    _open_need((len(sel_body), sha256(sel_body)) == SET_SELECTION_PIN, 'LOBBY_SET_SEL_PIN')
    sel_box = boxes + enc_push([reg(1)]) + b'\x4E'
    item_count = avm.call_method(sel_box, 'GetItemCount')
    sel_check = (_ready_guards(enc_push([reg(1)]), ret_false)
                 + avm.guarded(enc_push([reg(2)]) + avm.number(0) + b'\x48', ret_false)
                 + avm.guarded(enc_push([reg(2)]) + item_count + b'\x48\x12', ret_false))
    sel_prefix = avm.guarded(enc_push([reg(1)]) + avm.number(0) + b'\x67', sel_check)
    sel_suffix = avm.guarded(enc_push([reg(1)]) + avm.number(0) + b'\x67', ret_true)
    _callback_no_pool_references(sel_prefix)
    _callback_no_pool_references(sel_suffix)
    new_sel_body = sel_prefix + sel_body + sel_suffix
    _open_check_projection(new_sel_body)

    # 5. OnClickStart routes SOLO/AI and local-only VANILLA through OnLssStartLocalMatch.
    start_hits = find_function_actions(stream, ('OnClickStart',))
    _open_need(len(start_hits) == 1, 'LOBBY_START_UNIQUE')
    start_body = stream[start_hits[0]['code_off']:start_hits[0]['nxt']]
    _open_need((len(start_body), sha256(start_body)) == ON_CLICK_START_PIN, 'LOBBY_START_PIN')
    start_mode = avm.variable('lssStartMode')
    allow_vanilla = avm.all_of(
        start_mode + avm.number(0) + b'\x66',
        avm.variable('g_lssVanillaStartAllowed') + bool_true + b'\x66',
    )
    fire_local = _exec_callback(enc_push([reg(1)]), 'OnLssStartLocalMatch', start_mode + b'\x4B') + ret_undef
    start_prefix = avm.guarded(
        avm.variable('g_lssStartCallbackOwned') + bool_true + b'\x66',
        _ready_guards(avm.number(1), ret_undef)
        + avm.local('lssStartMode', avm.call_method(boxes + avm.number(1) + b'\x4E', 'GetSelectedItem'))
        + avm.guarded(allow_vanilla + b'\x12', fire_local),
    )
    _callback_no_pool_references(start_prefix)
    new_start_body = start_prefix + start_body
    _open_check_projection(new_start_body)

    changed_stream = stream
    for fn_name in ('Receive_PopulateDropDownListWithImage', 'Receive_PopulateDropDownList'):
        hits = find_function_actions(changed_stream, (fn_name,))
        _open_need(len(hits) == 1, 'LOBBY_POPULATE_UNIQUE_' + fn_name)
        spliced, _ = _splice_inner_prefix(
            changed_stream[hits[0]['code_off']:hits[0]['nxt']], 'SelSoloModeCB', SEL_SOLO_MODE_OLD, solo_prefix)
        changed_stream = _replace_root_function(changed_stream, fn_name, spliced)
    changed_stream = _replace_root_function(changed_stream, 'Receive_SetStartButtonText', new_setter_body)
    changed_stream = _replace_root_function(changed_stream, 'Receive_PopulateDropDownListEx', new_pop_body)
    changed_stream = _replace_root_function(changed_stream, 'Receive_SetDropDownSelection', new_sel_body)
    changed_stream = _replace_root_function(
        changed_stream, 'OnClickStart', new_start_body,
        trailer=(routing_def + apply_fmt_def + fit_box_def + apply_layout_def
                 + slot_layout_def + tooltip_override_def + guest_ro_def))

    modified = (
        'Receive_SetStartButtonText',
        'Receive_PopulateDropDownListWithImage', 'Receive_PopulateDropDownList',
        'Receive_PopulateDropDownListEx', 'Receive_SetDropDownSelection', 'OnClickStart',
    )
    _open_need(strip_named_functions(stream, modified) ==
               strip_named_functions(changed_stream, (
                   *modified, routing_fn, apply_fmt_fn, fit_box_fn,
                   slot_layout_apply_fn, slot_layout_fn, tooltip_override_fn, guest_ro_fn,
               )),
               'LOBBY_CALLBACKS_OTHER_ACTIONS')

    output = bytearray(data[:tag.off] + emit_long_tag(12, changed_stream) + data[tag.body + tag.len:])
    struct.pack_into('<I', output, 4, len(output))
    output = bytes(output)
    result, rewritten, new_stream, _, _ = _open_setter(output)
    index = next(i for i, item in enumerate(movie.tags) if item is tag)
    _open_need(len(result.tags) == len(movie.tags) and
               [i for i, (a, b) in enumerate(zip(movie.tags, result.tags)) if a.raw != b.raw] == [index],
               'LOBBY_CALLBACKS_OTHER_TAGS')

    # Invert every edit back to exact input stream and whole movie bytes.
    def _unreplace(cur: bytes, name: str, body: bytes) -> bytes:
        h = find_function_actions(cur, (name,))[0]
        hdr = bytearray(cur[h['off']:h['code_off']])
        struct.pack_into('<H', hdr, h['code_len_off'] - h['off'], len(body))
        return cur[:h['off']] + bytes(hdr) + body + cur[h['nxt']:]

    inv_stream = new_stream
    gr_hit = find_function_actions(inv_stream, (guest_ro_fn,))[0]
    _open_need(inv_stream[gr_hit['code_off']:gr_hit['nxt']] == guest_ro_body, 'LOBBY_GUEST_RO_READBACK')
    inv_stream = inv_stream[:gr_hit['off']] + inv_stream[gr_hit['nxt']:]
    to_hit = find_function_actions(inv_stream, (tooltip_override_fn,))[0]
    _open_need(inv_stream[to_hit['code_off']:to_hit['nxt']] == tooltip_override_body, 'LOBBY_TOOLTIP_OVERRIDE_READBACK')
    inv_stream = inv_stream[:to_hit['off']] + inv_stream[to_hit['nxt']:]
    sl_hit = find_function_actions(inv_stream, (slot_layout_fn,))[0]
    _open_need(inv_stream[sl_hit['code_off']:sl_hit['nxt']] == slot_layout_body, 'LOBBY_SLOT_LAYOUT_READBACK')
    inv_stream = inv_stream[:sl_hit['off']] + inv_stream[sl_hit['nxt']:]
    al_hit = find_function_actions(inv_stream, (slot_layout_apply_fn,))[0]
    _open_need(inv_stream[al_hit['code_off']:al_hit['nxt']] == apply_layout_body, 'LOBBY_SLOT_LAYOUT_APPLY_READBACK')
    inv_stream = inv_stream[:al_hit['off']] + inv_stream[al_hit['nxt']:]
    fb_hit = find_function_actions(inv_stream, (fit_box_fn,))[0]
    _open_need(inv_stream[fb_hit['code_off']:fb_hit['nxt']] == fit_box_body, 'LOBBY_FIT_LEVEL_BOX_READBACK')
    inv_stream = inv_stream[:fb_hit['off']] + inv_stream[fb_hit['nxt']:]
    af_hit = find_function_actions(inv_stream, (apply_fmt_fn,))[0]
    _open_need(inv_stream[af_hit['code_off']:af_hit['nxt']] == apply_fmt_body, 'LOBBY_APPLY_LEVEL_FMT_READBACK')
    inv_stream = inv_stream[:af_hit['off']] + inv_stream[af_hit['nxt']:]
    r_hit = find_function_actions(inv_stream, (routing_fn,))[0]
    _open_need(inv_stream[r_hit['code_off']:r_hit['nxt']] == routing_body, 'LOBBY_ROUTING_READBACK')
    inv_stream = inv_stream[:r_hit['off']] + inv_stream[r_hit['nxt']:]
    st_h = find_function_actions(inv_stream, ('Receive_SetStartButtonText',))[0]
    st_b = inv_stream[st_h['code_off']:st_h['nxt']]
    _open_need(st_b == new_setter_body, 'LOBBY_START_TEXT_READBACK')
    new_pos1 = pos1
    new_pos2 = pos2 + insert_len
    _open_need(st_b[new_pos1:new_pos1 + insert_len] == layout_call and
               st_b[new_pos2:new_pos2 + insert_len] == layout_call,
               'LOBBY_START_TEXT_INSERT_READBACK')
    unspliced_setter = bytearray(
        st_b[:new_pos1] + st_b[new_pos1 + insert_len:new_pos2] + st_b[new_pos2 + insert_len:]
    )

    def _shift_backward(offset: int) -> int:
        return (insert_len if offset >= new_pos1 + insert_len else 0) + (
            insert_len if offset >= new_pos2 + insert_len else 0)

    for action in iter_actions(st_b):
        if action['op'] not in (0x99, 0x9D):
            continue
        if (new_pos1 <= action['off'] < new_pos1 + insert_len or
                new_pos2 <= action['off'] < new_pos2 + insert_len):
            continue
        target = action['nxt'] + struct.unpack_from('<h', st_b, action['payload'])[0]
        old_nxt = action['nxt'] - _shift_backward(action['nxt'])
        old_tgt = target - _shift_backward(target)
        struct.pack_into('<h', unspliced_setter, action['payload'] - _shift_backward(action['nxt']),
                         old_tgt - old_nxt)
    inv_setter = bytes(unspliced_setter)
    inv_stream = _unreplace(inv_stream, 'Receive_SetStartButtonText', inv_setter)
    s_hit = find_function_actions(inv_stream, ('OnClickStart',))[0]
    _open_need(inv_stream[s_hit['code_off']:s_hit['nxt']] == new_start_body, 'LOBBY_START_READBACK')
    inv_stream = _unreplace(inv_stream, 'OnClickStart', new_start_body[len(start_prefix):])
    sel_h = find_function_actions(inv_stream, ('Receive_SetDropDownSelection',))[0]
    _open_need(inv_stream[sel_h['code_off']:sel_h['nxt']] == new_sel_body, 'LOBBY_SEL_READBACK')
    inv_stream = _unreplace(inv_stream, 'Receive_SetDropDownSelection',
                            new_sel_body[len(sel_prefix):len(new_sel_body) - len(sel_suffix)])
    pop_h = find_function_actions(inv_stream, ('Receive_PopulateDropDownListEx',))[0]
    _open_need(inv_stream[pop_h['code_off']:pop_h['nxt']] == new_pop_body, 'LOBBY_POP_READBACK')
    inv_stream = _unreplace(inv_stream, 'Receive_PopulateDropDownListEx',
                            new_pop_body[len(pop_prefix):len(new_pop_body) - len(pop_suffix)])
    for fn_name in ('Receive_PopulateDropDownList', 'Receive_PopulateDropDownListWithImage'):
        fn_h = find_function_actions(inv_stream, (fn_name,))[0]
        fn_b = inv_stream[fn_h['code_off']:fn_h['nxt']]
        in_h = find_function_actions(fn_b, ('SelSoloModeCB',))[0]
        _open_need(fn_b[in_h['code_off']:in_h['code_off'] + len(solo_prefix)] == solo_prefix,
                   'LOBBY_SOLO_READBACK_' + fn_name)
        inv_inner = fn_b[in_h['code_off'] + len(solo_prefix):in_h['nxt']]
        in_hdr = bytearray(fn_b[in_h['off']:in_h['code_off']])
        struct.pack_into('<H', in_hdr, in_h['code_len_off'] - in_h['off'], len(inv_inner))
        restored_fn = bytearray(fn_b[:in_h['off']] + bytes(in_hdr) + inv_inner + fn_b[in_h['nxt']:])
        delta = len(solo_prefix)
        for action in iter_actions(fn_b):
            if action['op'] not in (0x99, 0x9D) or in_h['off'] <= action['off'] < in_h['nxt']:
                continue
            target = action['nxt'] + struct.unpack_from('<h', fn_b, action['payload'])[0]
            src_shift = delta if action['off'] >= in_h['nxt'] else 0
            tgt_shift = delta if target >= in_h['nxt'] else 0
            disp = target - tgt_shift - (action['nxt'] - src_shift)
            struct.pack_into('<h', restored_fn, action['payload'] - src_shift, disp)
        inv_stream = _unreplace(inv_stream, fn_name, bytes(restored_fn))
    _open_need(inv_stream == stream, 'LOBBY_CALLBACKS_STREAM_INVERSE')
    restored = bytearray(output[:rewritten.off] + tag.raw + output[rewritten.body + rewritten.len:])
    struct.pack_into('<I', restored, 4, len(restored))
    _open_need(bytes(restored) == data, 'LOBBY_CALLBACKS_MOVIE_INVERSE')
    return output, {
        'bytes': len(output), 'sha256': sha256(output),
        'stream_inverse': True, 'movie_inverse': True,
        'callbacks_added': (routing_fn, 'OnLssGlobalModeChanged', 'OnLssStartLocalMatch'),
    }
