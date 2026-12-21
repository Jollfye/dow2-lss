"""Present the local host's equipped wargear in the Final Stand party movie."""

from ui.lobby import lobby_base_layout as enc
from ui.lobby import party_panel_interactions as avm


RECEIVE = "Receive_LssFsShowHostWargear"
RECEIVE_LOCAL = "Receive_LssFsShowLocalHostWargear"
RENDER = "LssFsRenderHostWargear"
ROUTE_HOVER = "LssFsRouteLocalHostWargearHover"
HOVER_CALLBACK = "OnLssFsLocalHostWargearHover"
CAN_EDIT = "lssFsHostCanEditWargear"
HERO = "lssFsHostHero"
HERO_NAME = "lssFsHostHeroName"
HOST_ROW = "lssFsHostWargearRow"
NATIVE_PATHS = "lssFsNativeHostWargear"
EQUIPPED_PATHS = "lssFsEquippedHostWargear"
LOCAL_PATHS = "lssFsLocalHostWargear"
LOCAL_OWNER = "lssFsLocalHostWargearOwner"
REPLACED_CELLS = "lssFsReplacedHostWargearCells"
HOVER_CLIP = "lssFsLocalHostWargearHoverClip"
CELL_TEXTURE = "lssFsWargearTexture"
CELL_CHANGED = "lssFsLocalHostWargearChanged"
CELL_PENDING_ROLLOUT = "lssFsLocalHostWargearPendingRollout"

UNDEFINED = avm.push(b"\x03")
FALSE, TRUE = (avm.push(bytes([5, i])) for i in (0, 1))
DONE = UNDEFINED + b"\x3E"


def _not(value):
    return value + bytes([enc.NOT])


def _at(array, index):
    return array + index + bytes([enc.GETMEMBER])


def _host_cells():
    return _at(avm.variable("g_partyWargearArray"), avm.number(0))


def _host_row():
    return _at(avm.variable("g_partyMCArray"), avm.number(0))


def _render_call(native_refresh=FALSE):
    return enc.call_function_actions(RENDER, [native_refresh]) + bytes([enc.POP])


def _receiver(name, args, body):
    return enc.enc_define_function2(name, len(args), 1, 0x2A, [(0, arg) for arg in args], body)


def _clear_hover(root):
    return avm.set_member(root, HOVER_CLIP, UNDEFINED)


def _clear_projection(root):
    return (_clear_hover(root)
            + avm.set_member(root, LOCAL_OWNER, avm.number(0))
            + avm.set_member(root, LOCAL_PATHS, UNDEFINED)
            + avm.set_member(root, REPLACED_CELLS, UNDEFINED))


def refresh_host_row(index):
    root = avm.variable("_level0")
    row = avm.variable("mc")
    hero = avm.variable("heroFileName")
    name = avm.variable("heroName")
    owner = avm.all_of(avm.variable("canSelectHero"), _not(avm.variable("isInvite")))
    same_row = avm.all_of(avm.equal(avm.member(root, HOST_ROW), row),
                         avm.equal(avm.member(root, HERO), hero),
                         avm.equal(avm.member(root, HERO_NAME), name))
    clear = avm.set_member(root, EQUIPPED_PATHS, UNDEFINED) + _clear_projection(root)
    body = avm.guarded(_not(avm.all_of(owner, same_row)), clear)
    body += avm.set_member(root, HOST_ROW, row)
    body += avm.set_member(root, HERO, hero)
    body += avm.set_member(root, HERO_NAME, name)
    body += avm.set_member(root, CAN_EDIT, owner)
    body += avm.set_member(root, NATIVE_PATHS, avm.variable("wargearFileNames"))
    return avm.guarded(avm.equal(index, avm.number(0)), body + _render_call(TRUE))


def _render():
    root = avm.variable("_level0")
    donor = avm.member(root, NATIVE_PATHS)
    fallback = avm.member(root, EQUIPPED_PATHS)
    projected = avm.member(root, LOCAL_PATHS)
    body = avm.local("hostCells", _host_cells())
    can_render = avm.all_of(avm.member(root, CAN_EDIT), avm.defined(avm.variable("hostCells")), avm.defined(donor))
    body += avm.guarded(_not(can_render), DONE)
    body += avm.local("cell", avm.number(0))
    cell = avm.variable("cell")
    native_path = avm.variable("nativePath")
    stock_path = avm.variable("stockPath")
    path = avm.variable("displayPath")
    clip = avm.variable("hostCell")
    empty = avm.literal("")
    donor_has_icon = _not(avm.equal(native_path, empty))
    show = _not(avm.equal(path, empty))
    changed_texture = _not(avm.equal(path, avm.member(clip, CELL_TEXTURE)))
    load = avm.call_method(avm.member(clip, "image"), "loadMovie", (path,)) + bytes([enc.POP])
    load += avm.set_member(clip, CELL_TEXTURE, path)
    render = avm.local("hostCell", _at(avm.variable("hostCells"), cell))
    render += avm.local("nativePath", _at(donor, cell))
    # InitPlayer just reloaded every nonempty donor texture. An empty donor
    # path only hid the clip, so its texture cache still describes the image.
    render += avm.guarded(avm.all_of(avm.variable("nativeRefresh"), donor_has_icon),
                          avm.set_member(clip, CELL_TEXTURE, native_path))
    render += avm.local("stockPath", avm.choose(
        donor_has_icon, native_path, avm.choose(avm.defined(fallback), _at(fallback, cell), empty)))
    render += avm.local("displayPath", avm.choose(avm.defined(projected), _at(projected, cell), stock_path))
    cell_bit = avm.number(1) + cell + b"\x63"  # BitLShift
    replaced = avm.member(root, REPLACED_CELLS) + cell_bit + b"\x60"  # BitAnd
    render += avm.set_member(clip, CELL_CHANGED, _not(avm.equal(replaced, avm.number(0))))
    render += avm.guarded(avm.all_of(show, changed_texture), load)
    render += avm.set_member(clip, "_visible", show)
    return _receiver(RENDER, ("nativeRefresh",), body + avm.cell_loop(render))


def _receivers():
    fields = tuple(f"gear{index}" for index in range(7))
    values = tuple(avm.variable(field) for field in fields)
    root = avm.variable("_level0")
    can_edit = avm.equal(avm.member(root, CAN_EDIT), TRUE)
    reject, accept = FALSE + b"\x3E", TRUE + b"\x3E"
    paths = b"".join(reversed(values)) + avm.number(len(fields)) + b"\x42"
    stock = avm.guarded(_not(can_edit), reject)
    stock += avm.set_member(root, EQUIPPED_PATHS, paths) + _render_call() + accept

    enabled, owner = (avm.variable(arg) for arg in ("enabled", "owner"))
    local = avm.guarded(_not(avm.equal(enabled + b"\x44", avm.literal("boolean"))), reject)
    clear = _clear_projection(root) + _render_call()
    owner_is_zero = owner + avm.number(0) + b"\x66"  # StrictEquals
    local += avm.guarded(_not(enabled), avm.guarded(_not(owner_is_zero), reject)
                         + avm.guarded(_projected(), clear) + accept)
    ready = avm.all_of(can_edit, avm.defined(_host_cells()), avm.defined(_host_row()),
                       avm.equal(avm.member(root, HOST_ROW), _host_row()),
                       _not(avm.equal(avm.member(root, HERO), avm.literal(""))))
    local += avm.guarded(_not(ready), reject)
    # A signed AVM1 integer conversion would reject the upper half of the u32 range.
    owner_integral = owner + avm.call_method(avm.variable("Math"), "floor", (owner,)) + b"\x66"
    u32_limit = avm.number(65536) + avm.number(65536) + b"\x0C"  # Multiply
    owner_in_range = avm.all_of(owner + avm.number(0) + b"\x67",
                                owner + u32_limit + bytes([enc.LESS2]))
    local += avm.guarded(_not(avm.all_of(owner_integral, owner_in_range)), reject)
    replaced = avm.variable("replacedCells")
    integral = replaced + replaced + b"\x18\x66"  # ToInteger, StrictEquals
    in_range = avm.all_of(replaced + avm.number(-1) + b"\x67",
                          replaced + avm.number(1 << len(fields)) + bytes([enc.LESS2]))
    local += avm.guarded(_not(avm.all_of(integral, in_range)), reject)
    strings = avm.all_of(*(avm.equal(value + b"\x44", avm.literal("string")) for value in values))
    local += avm.guarded(_not(strings), reject)
    for value in values:
        is_image = avm.all_of(
            avm.equal(avm.call_method(value, "indexOf", (avm.literal("img://"),)), avm.number(0)),
            avm.member(value, "length") + avm.number(6) + b"\x67")
        valid = avm.equal(value, avm.literal("")) + is_image + b"\x11"
        local += avm.guarded(_not(valid), reject)
    local += avm.guarded(_not(avm.equal(avm.member(root, LOCAL_OWNER), owner)), _clear_hover(root))
    local += avm.set_member(root, LOCAL_OWNER, owner)
    local += avm.set_member(root, REPLACED_CELLS, replaced)
    local += avm.set_member(root, LOCAL_PATHS, paths) + _render_call() + accept
    return (_receiver(RECEIVE, fields, stock)
            + _receiver(RECEIVE_LOCAL, ("enabled", "owner", "replacedCells", *fields), local))


def _projected():
    return avm.defined(avm.member(avm.variable("_level0"), LOCAL_PATHS))


def _route_hover():
    root = avm.variable("_level0")
    clip, show = (avm.variable(arg) for arg in ("clip", "show"))
    owner = avm.member(root, LOCAL_OWNER)
    owned = avm.variable("ownsHover")
    pending = avm.equal(avm.member(clip, CELL_PENDING_ROLLOUT), TRUE)
    accept = TRUE + b"\x3E"
    body = avm.guarded(_not(avm.defined(clip)), FALSE + b"\x3E")
    # Consume the rollout paired with a local rollover even after its row or
    # owner retires. Only the clip still holding the hover can send a hide.
    body += avm.local("localRollout", avm.all_of(_not(show), pending))
    body += avm.guarded(pending, avm.set_member(clip, CELL_PENDING_ROLLOUT, UNDEFINED))
    body += avm.local("ownsHover", avm.equal(avm.member(root, HOVER_CLIP), clip))
    body += avm.guarded(avm.all_of(_not(show), owned), _clear_hover(root))
    fall_through = avm.variable("localRollout") + b"\x3E"

    row = avm.member(root, HOST_ROW)
    active = avm.all_of(_projected(), avm.member(root, CAN_EDIT), owner + avm.number(0) + b"\x67",
                        avm.defined(row), avm.equal(row, _host_row()),
                        avm.equal(row, avm.member(clip, "_parent")), avm.member(clip, CELL_CHANGED))
    body += avm.guarded(_not(active), fall_through)
    cells = avm.variable("hostCells")
    body += avm.local("hostCells", _host_cells())
    body += avm.guarded(_not(avm.defined(cells)), fall_through)
    body += avm.local("cell", avm.number(0))
    cell = avm.variable("cell")
    visible = avm.all_of(avm.member(row, "_visible"), avm.member(clip, "_visible"))
    flag = avm.choose(show, avm.literal("1"), avm.literal("0"))
    payload = avm.concat(owner, avm.literal(";"), cell, avm.literal(";"), flag)
    callback = avm.call_method(avm.variable("FEMovieLoader"), "ExecuteCallback",
                               (clip, avm.literal(HOVER_CALLBACK), payload)) + bytes([enc.POP])
    claim = avm.set_member(root, HOVER_CLIP, clip) + avm.set_member(clip, CELL_PENDING_ROLLOUT, TRUE)
    dispatch = avm.guarded(show, claim) + callback
    matched = avm.guarded(avm.all_of(visible, show + owned + b"\x11"), dispatch) + accept
    lookup = avm.guarded(avm.equal(clip, _at(cells, cell)), matched)
    return _receiver(ROUTE_HOVER, ("clip", "show"), body + avm.cell_loop(lookup) + fall_through)


def _hover_edge(show):
    clip = avm.push(enc.reg(1))  # Native OnWargearRollOver/Out object parameter.
    return avm.guarded(enc.call_function_actions(ROUTE_HOVER, [clip, show]), DONE)


def rollover_edge():
    return _hover_edge(TRUE)


def rollout_edge():
    return _hover_edge(FALSE)


def tooltip_edge():
    # Native tooltip metadata can remain on the stock clip after a mouseover.
    # Preserve it for stock mode and decline requests from projected cells.
    entity = avm.variable("lssFsTooltipEntity")
    current = avm.call_method(avm.variable("Mouse"), "getTopMostEntity", (TRUE,))
    body = avm.local("lssFsTooltipEntity", current)
    walk = avm.guarded(avm.member(entity, CELL_CHANGED), FALSE + b"\x3E")
    walk += avm.literal("lssFsTooltipEntity") + avm.member(entity, "_parent") + b"\x1D"
    return avm.guarded(_projected(), body + avm.while_true(avm.defined(entity), walk))


def definitions():
    return _render() + _receivers() + _route_hover()
