"""Project-authored PARTY interaction AVM1 emitter, independent of game data."""
from __future__ import annotations

import struct

from ui.codec import gfx_codec as codec
from . import lobby_base_layout as enc
from . import lobby_action_tails as safety

HELPER = 'LssProjectCompanionHints'
PASSIVE_HANDLER = 'LssPassiveOwnedGearHover'
PASSIVE_HERO_HELPER = 'LssProjectPassiveHeroHint'
SAVE_HINT_FIELD = 'LssSetCompanionHintField'
RESTORE_HINTS = 'LssRestoreCompanionHints'
HINT_CHANGES = 'lssCompanionHintChanges'
GETTER = 'Receive_GetTooltipInfo'
RANDOM_HERO_HINT = 'Random race and hero.\nA hero will be chosen when the battle begins.'
RANDOM_GEAR_HINT = 'Random hero wargear.\nA random loadout will be chosen for the hero.'
EMPTY_HERO_HINT = 'Empty race and hero.\nNo hero will enter the battle from this slot.'
EMPTY_GEAR_HINT = 'Empty wargear.\nNo hero will enter the battle from this slot.'
CUSTOM_HERO_HINT = 'Select race and hero.'
RANDOM_HERO_REF = '$65001002'
EMPTY_HERO_REF = '$65001004'

COMPANION_HINTS = (
    ('hintRandomHero', '_lss_tooltip_random_hero', RANDOM_HERO_HINT),
    ('hintRandomGear', '_lss_tooltip_random_gear', RANDOM_GEAR_HINT),
    ('hintEmptyHero', '_lss_tooltip_empty_hero', EMPTY_HERO_HINT),
    ('hintEmptyGear', '_lss_tooltip_empty_gear', EMPTY_GEAR_HINT),
    ('hintCustomHero', '_lss_tooltip_custom_hero', CUSTOM_HERO_HINT),
)
COMPANION_HINT_FIELDS = tuple(field for _, field, _ in COMPANION_HINTS)

WARGEAR_LAYER_PREFIXES = ('aigear_f0', 'aigear_g0')


def push(value):
    return enc.enc_push([value])


def literal(value):
    return push(enc.literal(value))


def number(value):
    return push(enc.number(value))


def variable(name):
    return literal(name) + bytes([enc.GETVAR])


def member(obj, name):
    return obj + literal(name) + bytes([enc.GETMEMBER])


def equal(left, right):
    return left + right + b'\x49'


def defined(value):
    return equal(value, b'\x96\x01\x00\x03') + bytes([enc.NOT])


def local(name, value):
    return literal(name) + value + b'\x3C'


def guarded(condition, body):
    return condition + bytes([enc.NOT]) + enc.if_true(body) + body


def choose(condition, yes, no):
    jump = b'\x99\x02\x00' + struct.pack('<h', len(yes))
    return condition + enc.if_true(no + jump) + no + jump + yes


def companion_control_row(owner, row):
    # Physical party row 1 stays with the joined human even when AI2 is OPEN.
    swapped = member(owner, 'g_lssSwapSlotRows') + push(b'\x05\x01') + b'\x66'
    return choose(swapped, number(3) + row + b'\x0B', row)


def set_member(obj, name, value):
    return obj + literal(name) + value + b'\x4F'


def concat(*values):
    return values[0] + b''.join(value + b'\x47' for value in values[1:])


def while_true(condition, body):
    size = len(condition) + 1 + 5 + len(body) + 5
    back = b'\x99\x02\x00' + struct.pack('<h', -size)
    tail = body + back
    return condition + bytes([enc.NOT]) + enc.if_true(tail) + tail


def cell_loop(body):
    condition = variable('cell') + number(7) + bytes([enc.LESS2])
    increment = literal('cell') + variable('cell') + number(1) + b'\x47\x1D'
    return while_true(condition, body + increment)


def selected(control):
    return number(0) + control + literal('GetSelectedItem') + bytes([enc.CALLMETHOD])


def call_method(obj, name, args=()):
    return (b''.join(reversed(args)) + number(len(args)) + obj + literal(name)
            + bytes([enc.CALLMETHOD]))


def all_of(*conditions):
    return conditions[0] + b''.join(item + b'\x10' for item in conditions[1:])


def near_twips(value, expected):
    # Native transforms/bounds are exposed in pixels. Tolerate less than one twip;
    # require a number so undefined/NaN never makes a failed comparison look valid.
    delta = value + number(20) + b'\x0C' + number(expected) + b'\x0B'
    return all_of(equal(value + b'\x44', literal('number')),
                  delta + number(-1) + b'\x67', delta + number(1) + b'\x48')


def hint_writer(row, preserve_native):
    if not preserve_native:
        return set_member

    def write(target, key, value):
        return enc.call_function_actions(SAVE_HINT_FIELD, [row, target, literal(key), value]) + bytes([enc.POP])

    return write


def restore_hints(row):
    return enc.call_function_actions(RESTORE_HINTS, [row]) + bytes([enc.POP])


def reversible_hint_definitions():
    """Restore native hint fields in reverse write order while the applied value still matches."""
    undefined = push(b'\x03')
    done = undefined + b'\x3E'
    row, target, key, applied = (push(enc.reg(i)) for i in (1, 2, 3, 4))
    changes = variable('changes')
    previous = target + key + bytes([enc.GETMEMBER])
    save = guarded(defined(target) + b'\x12', done)
    save += local('changes', member(row, HINT_CHANGES))
    save += guarded(defined(changes) + b'\x12',
                    local('changes', number(0) + b'\x42') + set_member(row, HINT_CHANGES, changes))
    save += call_method(changes, 'push', (target, key, previous, applied)) + bytes([enc.POP])
    save += target + key + applied + b'\x4F' + done
    save_definition = enc.enc_define_function2(
        SAVE_HINT_FIELD, 4, 5, 0x002A, [(1, 'row'), (2, 'target'), (3, 'key'), (4, 'applied')], save)

    restore = guarded(defined(row) + b'\x12', done)
    restore += local('changes', member(row, HINT_CHANGES))
    restore += guarded(defined(changes) + b'\x12', done)
    restore += row + literal(HINT_CHANGES) + b'\x3A\x17'
    restore_body = b''.join(local(name, call_method(changes, 'pop'))
                            for name in ('applied', 'previous', 'key', 'target'))
    obj, field, old, new = (variable(name) for name in ('target', 'key', 'previous', 'applied'))
    restore_field = choose(old + undefined + b'\x66', obj + field + b'\x3A\x17', obj + field + old + b'\x4F')
    restore_body += guarded(obj + field + bytes([enc.GETMEMBER]) + new + b'\x66', restore_field)
    restore += while_true(member(changes, 'length') + number(0) + b'\x67', restore_body) + done
    restore_definition = enc.enc_define_function2(RESTORE_HINTS, 1, 2, 0x002A, [(1, 'row')], restore)
    return save_definition + restore_definition


def passive_hero_definition(preserve_native=False):
    """Own hover only on the existing transparent child108 of a companion portrait.

    Raw SWF depth1 and the usual AS2 timeline-biased depth are lookup candidates,
    not assertions about this runtime. Native parent, transform, bounds and alpha
    must identify one unique child before any write. No art or click route is added.
    """
    undefined = b'\x96\x01\x00\x03'
    done = undefined + b'\x3E'
    row, wanted, description = (push(enc.reg(i)) for i in (1, 2, 3))
    write = hint_writer(row, preserve_native)
    hero, hit, candidate = variable('hero'), variable('nativeHit'), variable('candidate')
    generic = member(variable('TooltipType'), 'TypeGeneric')
    handler = variable(PASSIVE_HANDLER)
    allowed = (equal(row, variable('g_partyMCArray') + number(1) + b'\x4E')
               + equal(row, variable('g_partyMCArray') + number(2) + b'\x4E') + b'\x11')
    body = guarded(allowed + b'\x12', done)
    body += local('hero', member(row, 'hero_s_mc'))
    lookup_ok = all_of(defined(hero), equal(
        member(hero, 'getInstanceAtDepth') + b'\x44', literal('function')))
    body += guarded(lookup_ok + b'\x12', done)
    body += local('nativeHit', undefined) + local('ambiguous', b'\x96\x02\x00\x05\x00')
    for depth in (-16383, 1):
        body += local('candidate', call_method(hero, 'getInstanceAtDepth', (number(depth),)))
        native = all_of(defined(candidate), equal(member(candidate, '_parent'), hero),
                        equal(member(candidate, '_alpha'), number(0)),
                        equal(member(candidate, '_xscale'), number(100)),
                        equal(member(candidate, '_yscale'), number(100)),
                        equal(member(candidate, '_rotation'), number(0)),
                        equal(member(candidate, 'getBounds') + b'\x44', literal('function')))
        bounds = variable('nativeBounds')
        geometry = all_of(*(near_twips(member(bounds, key), expected) for key, expected in
                            (('xMin', 436), ('xMax', 2541), ('yMin', 451), ('yMax', 2557))))
        take = guarded(all_of(defined(hit), equal(hit, candidate) + b'\x12'),
                       local('ambiguous', b'\x96\x02\x00\x05\x01'))
        take += guarded(defined(hit) + b'\x12', local('nativeHit', candidate))
        body += guarded(native, local('nativeBounds', call_method(candidate, 'getBounds', (hero,)))
                        + guarded(geometry, take))
    unique = all_of(defined(hit), variable('ambiguous') + b'\x12')
    body += guarded(unique + b'\x12', done)
    no_click = all_of(*(equal(member(hit, key), undefined) for key in
                        ('onPress', 'onRelease', 'onReleaseOutside')))
    clean = all_of(*(equal(member(hit, key), undefined) for key in
                     ('onRollOver', 'onRollOut', 'tooltip_type', 'tooltip_description',
                      'lssPassiveHeroHintOwner', 'lssPassiveHeroCursorOriginal',
                      'lssPassiveHeroCursorChanged')))
    owned = all_of(equal(member(hit, 'lssPassiveHeroHintOwner'), hero),
                   equal(member(hit, 'onRollOver'), handler),
                   equal(member(hit, 'onRollOut'), handler),
                   equal(member(hit, 'tooltip_type'), generic))
    safe = all_of(no_click, clean + owned + b'\x11')
    body += guarded(safe + b'\x12', done)
    writes = (('onRollOver', handler), ('onRollOut', handler),
              ('tooltip_type', generic), ('tooltip_description', description),
              ('lssPassiveHeroHintOwner', hero))
    false, true = b'\x96\x02\x00\x05\x00', b'\x96\x02\x00\x05\x01'
    # Preserve an already-plain native cursor without writing it. Otherwise own
    # the observed value once, before hover makes this otherwise inert child a button.
    claim_cursor = all_of(owned + b'\x12', equal(member(hit, 'useHandCursor'), false) + b'\x12')
    cursor_bind = write(hit, 'lssPassiveHeroCursorOriginal', member(hit, 'useHandCursor'))
    cursor_bind += write(hit, 'lssPassiveHeroCursorChanged', true)
    cursor_bind += write(hit, 'useHandCursor', false)
    body += guarded(wanted, guarded(claim_cursor, cursor_bind)
                    + b''.join(write(hit, key, value) for key, value in writes))
    restore_cursor = all_of(equal(member(hit, 'lssPassiveHeroCursorChanged'), true),
                            equal(member(hit, 'useHandCursor'), false))
    cursor_clear = guarded(restore_cursor, write(
        hit, 'useHandCursor', member(hit, 'lssPassiveHeroCursorOriginal')))
    cursor_clear += write(hit, 'lssPassiveHeroCursorOriginal', undefined)
    cursor_clear += write(hit, 'lssPassiveHeroCursorChanged', undefined)
    body += guarded(all_of(wanted + b'\x12', owned),
                    b''.join(write(hit, key, undefined) for key, _ in writes) + cursor_clear)
    body += done
    validate_branches(body)
    return enc.enc_define_function2(PASSIVE_HERO_HELPER, 3, 4, 0x002A,
                                    [(1, 'row'), (2, 'isPassive'), (3, 'description')], body)


def owned_lobby_hint(owner, field, fallback):
    """Read our parent movie's locale value; otherwise retain exact English."""
    panel = member(owner, 'last_stand_info_mc')
    text = member(panel, field)
    valid = all_of(equal(text + b'\x44', literal('string')),
                   equal(text, literal('')) + b'\x12')
    return choose(defined(panel), choose(valid, text, literal(fallback)), literal(fallback))


def helper_definition(preserve_native=False):
    index = push(enc.reg(1))
    undefined = b'\x96\x01\x00\x03'
    done = undefined + b'\x3E'
    mc, owner, boxes = variable('mc'), variable('owner'), variable('boxes')
    write = hint_writer(mc, preserve_native)
    row_parent = member(mc, '_parent')
    panel = member(row_parent, '_parent')
    global_control = boxes + number(1) + bytes([enc.GETMEMBER])
    control_row = index if preserve_native else variable('controlRow')
    kind_control = boxes + control_row + number(1) + b'\x47' + bytes([enc.GETMEMBER])
    is_ai, is_custom = variable('isAi'), variable('isCustom')
    is_random, is_empty = variable('isRandom'), variable('isEmpty')
    generic = member(variable('TooltipType'), 'TypeGeneric')
    passive = member(member(mc, 'btn_mc'), 'btn_hit_area')
    portrait = member(mc, 'player')
    hero_area = member(mc, 'hero_s_mc')
    body = guarded(equal(index, number(1)) + equal(index, number(2)) + b'\x11' + b'\x12', done)
    body += local('mc', variable('g_partyMCArray') + index + bytes([enc.GETMEMBER]))
    body += guarded(defined(mc) + b'\x12', done)
    if preserve_native:
        body += restore_hints(mc)
    body += local('owner', member(panel, '_parent'))
    owner_ok = (defined(owner) + equal(member(owner, 'party_panel_mc'), panel) + b'\x10'
                + equal(member(member(owner, 'party_panel_mc'), 'party_mc'), row_parent) + b'\x10')
    body += guarded(owner_ok + b'\x12', done)
    if not preserve_native:
        body += local('controlRow', companion_control_row(owner, index))
    body += local('boxes', member(owner, 'g_dropDownBoxes'))
    controls_ok = (defined(boxes) + member(boxes, 'length') + number(3) + b'\x67\x10'
                   + equal(member(global_control, 'GetSelectedItem') + b'\x44', literal('function')) + b'\x10'
                   + equal(member(kind_control, 'GetSelectedItem') + b'\x44', literal('function')) + b'\x10')
    body += guarded(controls_ok + b'\x12', done)
    if preserve_native:
        info = member(owner, 'last_stand_info_mc')
        mode_clip = member(info, enc.MODE_NAME)
        kind_clip = choose(equal(index, number(1)), *(member(info, spec['name']) for spec in enc.SLOT_CONTROL_SPECS))
        body += local('modeClip', mode_clip) + local('kindClip', kind_clip)
        mode_clip, kind_clip = variable('modeClip'), variable('kindClip')
        clips_present = all_of(defined(mode_clip), defined(kind_clip),
                               equal(member(global_control, 'GetMC') + b'\x44', literal('function')),
                               equal(member(kind_control, 'GetMC') + b'\x44', literal('function')))
        body += guarded(clips_present + b'\x12', done)
        clips_owned = all_of(equal(call_method(global_control, 'GetMC'), mode_clip),
                             equal(call_method(kind_control, 'GetMC'), kind_clip))
        body += guarded(clips_owned + b'\x12', done)
    body += local('mode', selected(global_control)) + local('kind', selected(kind_control))
    body += guarded(variable('mode') + number(0) + b'\x48', done)
    body += local('isAi', equal(variable('mode'), number(2)))
    body += local('isCustom', is_ai + equal(variable('kind'), number(2)) + b'\x10')
    body += local('isRandom', is_ai + equal(variable('kind'), number(1)) + b'\x10')
    body += local('isEmpty', is_ai + equal(variable('kind'), number(3)) + b'\x10')
    known_kind = is_custom + is_random + b'\x11' + is_empty + b'\x11'
    if preserve_native:
        body += guarded(all_of(is_ai, known_kind) + b'\x12', done)
    else:
        body += guarded(is_ai + known_kind + b'\x12\x10', done)
    for name, field, fallback in COMPANION_HINTS:
        body += local(name, owned_lobby_hint(owner, field, fallback))
    ai_hero_hint = choose(is_custom, variable('hintCustomHero'),
                          choose(is_random, variable('hintRandomHero'), variable('hintEmptyHero')))
    # hero_s_mc retains the native portrait frame and hit geometry even when its
    # image and the separate player affordance are hidden. No visibility/art/input change.
    suppress_custom_hint = all_of(is_custom, equal(member(owner, 'g_lssGuestReadOnly'), push(b'\x05\x01')))
    show_hero_area_hint = all_of(is_ai, suppress_custom_hint + b'\x12')
    body += write(hero_area, 'tooltip_type', choose(show_hero_area_hint, generic, undefined))
    body += write(hero_area, 'tooltip_description', choose(show_hero_area_hint, ai_hero_hint, literal('')))
    body += write(portrait, 'tooltip_type', choose(suppress_custom_hint, undefined, generic))
    body += write(portrait, 'tooltip_description',
                  choose(suppress_custom_hint, literal(''), choose(is_ai, ai_hero_hint, literal('$9101427'))))
    body += enc.call_function_actions(PASSIVE_HERO_HELPER,
                                     [mc, is_random + is_empty + b'\x11', ai_hero_hint]) + bytes([enc.POP])
    # Native hover resolves to row.enemy for RANDOM/EMPTY, a sibling outside
    # hero_s_mc's ancestor chain. Project metadata only on that carrier.
    carrier = variable('passivePortraitCarrier')
    body += local('passivePortraitCarrier', member(mc, 'enemy'))
    carrier_identity = all_of(equal(carrier + b'\x44', literal('movieclip')),
                              equal(member(carrier, '_parent'), mc),
                              equal(member(carrier, '_name'), literal('enemy')))
    carrier_clean = all_of(*(equal(member(carrier, key), undefined) for key in
                             ('tooltip_type', 'tooltip_title', 'tooltip_description',
                              'lssPassiveEnemyHintOwner')))
    carrier_owned = all_of(equal(member(carrier, 'lssPassiveEnemyHintOwner'), mc),
                           equal(member(carrier, 'tooltip_type'), generic),
                           equal(member(carrier, 'tooltip_title'), undefined),
                           equal(member(carrier, 'tooltip_description'), literal(RANDOM_HERO_HINT))
                           + equal(member(carrier, 'tooltip_description'), literal(RANDOM_HERO_REF))
                           + b'\x11'
                           + equal(member(carrier, 'tooltip_description'), literal(EMPTY_HERO_HINT))
                           + b'\x11'
                           + equal(member(carrier, 'tooltip_description'), literal(EMPTY_HERO_REF))
                           + b'\x11')
    # Final Stand places this clip above the portrait even when the CUSTOM
    # button is enabled. Set tooltip metadata without changing its handlers.
    suppress_carrier = all_of(is_custom, equal(member(owner, 'g_lssGuestReadOnly'), push(b'\x05\x01')))
    carrier_hint = all_of(known_kind, suppress_carrier + b'\x12') if preserve_native else is_random + is_empty + b'\x11'
    carrier_bind = write(carrier, 'tooltip_type', generic)
    carrier_bind += write(carrier, 'tooltip_description', ai_hero_hint)
    carrier_bind += write(carrier, 'lssPassiveEnemyHintOwner', mc)
    carrier_clear = b''.join(write(carrier, key, undefined) for key in
                             ('tooltip_type', 'tooltip_description', 'lssPassiveEnemyHintOwner'))
    body += guarded(carrier_identity,
                    guarded(all_of(carrier_hint, carrier_clean + carrier_owned + b'\x11'),
                            carrier_bind)
                    + guarded(all_of(carrier_hint + b'\x12', carrier_owned), carrier_clear))
    body += write(passive, 'tooltip_type', choose(is_ai, choose(is_empty, generic, undefined), generic))
    body += write(passive, 'tooltip_description', choose(
        is_ai, choose(is_empty, variable('hintEmptyGear'), literal('')), literal('$9101429')))
    if not preserve_native:
        observed = concat(literal('row='), index, literal(' mode='), variable('mode'),
                          literal(' kind='), variable('kind'), literal(' hero='),
                          member(hero_area, 'tooltip_description'), literal(' player='),
                          member(portrait, 'tooltip_description'), literal(' gap='),
                          member(passive, 'tooltip_description'), literal(' gap_type='),
                          member(passive, 'tooltip_type') + b'\x44')
        body += local('observed', observed)
        changed = equal(member(mc, 'lssCompanionHintReadback'), variable('observed')) + b'\x12'
        body += guarded(changed, set_member(mc, 'lssCompanionHintReadback', variable('observed'))
                        + concat(literal('LSS_COMPANION_HINTS '), variable('observed')) + b'\x26')

    source, copy = variable('source'), variable('copy')
    over, out = member(source, 'onRollOver'), member(source, 'onRollOut')
    callbacks = (is_custom + equal(over + b'\x44', literal('function')) + b'\x10'
                 + equal(out + b'\x44', literal('function')) + b'\x10')
    cell = variable('cell')
    original = variable('g_partyWargearArray') + index + bytes([enc.GETMEMBER]) + cell + bytes([enc.GETMEMBER])
    cells = local('source', original)
    cell_body = write(source, 'tooltip_type', choose(is_random, generic, undefined))
    cell_body += write(source, 'tooltip_description', choose(is_random, variable('hintRandomGear'), literal('')))
    for prefix in WARGEAR_LAYER_PREFIXES:
        copy_body = local('copyName', concat(literal(prefix), cell))
        copy_body += local('copy', mc + variable('copyName') + bytes([enc.GETMEMBER]))
        copy_ok = (defined(copy) + equal(copy, source) + b'\x12\x10'
                   + equal(member(copy, '_parent'), mc) + b'\x10'
                   + equal(member(copy, '_name'), variable('copyName')) + b'\x10')
        passive_callback = choose(is_random, variable(PASSIVE_HANDLER), undefined)
        bind = write(copy, 'onRollOver', choose(callbacks, over, passive_callback))
        bind += write(copy, 'onRollOut', choose(callbacks, out, passive_callback))
        bind += write(copy, 'lssNativeWargearSource', choose(callbacks, source, undefined))
        bind += write(copy, 'tooltip_type', choose(is_random, generic, undefined))
        bind += write(copy, 'tooltip_description', choose(is_random, variable('hintRandomGear'), literal('')))
        if not preserve_native:
            bound = (callbacks + equal(member(copy, 'onRollOver'), over) + b'\x10'
                     + equal(member(copy, 'onRollOut'), out) + b'\x10')
            readback = concat(literal('row='), index, literal(' cell='), cell,
                              literal(' copy='), member(copy, '_target'), literal(' source='),
                              member(source, '_target'), literal(' bound='), bound,
                              literal(' hint='), member(copy, 'tooltip_description'))
            bind += local('binding', readback)
            bind += guarded(equal(member(copy, 'lssNativeWargearReadback'), variable('binding')) + b'\x12',
                            set_member(copy, 'lssNativeWargearReadback', variable('binding'))
                            + concat(literal('LSS_OWNED_GEAR_HOVER '), variable('binding')) + b'\x26')
        cell_body += copy_body + guarded(copy_ok, bind)
    cells += guarded(defined(source) + equal(member(source, '_parent'), mc) + b'\x10', cell_body)
    body += local('cell', number(0)) + cell_loop(cells)
    body += done
    validate_branches(body)
    return enc.enc_define_function2(HELPER, 1, 2, 0x002A, [(1, 'arrayIndex')], body)


def validate_branches(body):
    safety._branches(body)
    return codec.iter_actions(body)
