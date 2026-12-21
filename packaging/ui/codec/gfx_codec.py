"""Scaleform tag and AVM1 codec used by local UI asset producers."""

from __future__ import annotations

import struct

TAG_NAMES = {
    0: "End",
    1: "ShowFrame",
    2: "DefineShape",
    4: "PlaceObject",
    5: "RemoveObject",
    6: "DefineBits",
    7: "DefineButton",
    8: "JPEGTables",
    9: "SetBackgroundColor",
    10: "DefineFont",
    11: "DefineText",
    12: "DoAction",
    13: "DefineFontInfo",
    14: "DefineSound",
    15: "StartSound",
    17: "DefineButtonSound",
    18: "SoundStreamHead",
    19: "SoundStreamBlock",
    20: "DefineBitsLossless",
    21: "DefineBitsJPEG2",
    22: "DefineShape2",
    24: "Protect",
    26: "PlaceObject2",
    28: "RemoveObject2",
    32: "DefineShape3",
    33: "DefineText2",
    34: "DefineButton2",
    35: "DefineBitsJPEG3",
    36: "DefineBitsLossless2",
    37: "DefineEditText",
    39: "DefineSprite",
    43: "FrameLabel",
    45: "SoundStreamHead2",
    46: "DefineMorphShape",
    48: "DefineFont2",
    56: "ExportAssets",
    57: "ImportAssets",
    58: "EnableDebugger",
    59: "DoInitAction",
    60: "DefineVideoStream",
    61: "VideoFrame",
    62: "DefineFontInfo2",
    64: "EnableDebugger2",
    65: "ScriptLimits",
    66: "SetTabIndex",
    69: "FileAttributes",
    70: "PlaceObject3",
    71: "ImportAssets2",
    73: "DefineFontAlignZones",
    74: "CSMTextSettings",
    75: "DefineFont3",
    76: "SymbolClass",
    77: "Metadata",
    78: "DefineScalingGrid",
    82: "DoABC",
    83: "DefineShape4",
    86: "DefineSceneAndFrameLabelData",
    87: "DefineBinaryData",
    88: "DefineFontName",
}
GFX_TAGS = {
    1000: "ExporterInfo",
    1001: "DefineExternalImage (GFx)",
    1002: "FontTextureInfo",
    1003: "DefineExternalImage2",
    1004: "DefineSubImage",
    1005: "DefineExternalImageLinkage",
    1006: "DefineLineStyles",
    1007: "DefineMorphShape2",
    1008: "ImportAssets",
    1009: "DefineText3",
    1010: "SoundStreamHead",
    1011: "DefineFont4",
    1012: "DefineExternalImageDDS",
    1013: "DefineZlib",
    1014: "SoundStreamBlock",
    1015: "DefineVideo",
    1016: "Video",
    1017: "DefineBinaryData",
    1018: "ImportAssets2",
    1019: "DefineFont",
    1020: "DefineFontInfo",
    1021: "DefineFontInfo2",
    1022: "DefineEditText",
    1023: "DefineExternalImageCompressed",
    1024: "DefineExternalImageCompressed2",
    1025: "MetaData",
    1026: "DefineImportedFont",
    1027: "PartitionObj",
    1028: "SubImage",
    1029: "DefineExternalImagePList",
    1030: "DefineFontName",
    1031: "FrameLabel",
    1032: "DefineFileAttributes",
    1033: "GlyphToShape",
    1034: "DefineSprite",
    1035: "InitAction",
    1036: "PlaceObject3",
    1037: "DefineTabIndex",
    1038: "DefineText4",
    1039: "DefineShape5",
    1040: "DefineShape6",
    1041: "ScaleformMetadata",
    1042: "SoundStreamHead2",
    1043: "DefineBinaryData2",
    1044: "EnableDebugger2",
    1045: "ScriptLimits",
    1046: "DefineFontAlignZones",
    1047: "CSMTextSettings",
    1048: "DefineBinaryData3",
    1049: "DefineExternalImageJPG",
    1050: "DefineShape7",
    1051: "SymbolClass",
    1052: "DefineScalingGrid",
    1053: "GradientGlowFilter",
    1054: "DefineFont5",
}


def tag_name(code: int) -> str:
    if code in GFX_TAGS:
        return GFX_TAGS[code]
    return TAG_NAMES.get(code, f"Tag{code}")


class BitReader:
    def __init__(self, data: bytes, pos: int = 0):
        self.d, self.byte, self.bit = (data, pos, 0)

    def align(self) -> None:
        if self.bit:
            self.bit = 0
            self.byte += 1

    def u(self, n: int) -> int:
        v = 0
        for _ in range(n):
            v = v << 1 | self.d[self.byte] >> 7 - self.bit & 1
            self.bit += 1
            if self.bit == 8:
                self.bit, self.byte = (0, self.byte + 1)
        return v

    def s(self, n: int) -> int:
        if n == 0:
            return 0
        v = self.u(n)
        return v - (1 << n) if v & 1 << n - 1 else v


class BitWriter:
    def __init__(self):
        self.bits: list[int] = []

    def u(self, v: int, n: int) -> None:
        for i in range(n - 1, -1, -1):
            self.bits.append(v >> i & 1)

    def s(self, v: int, n: int) -> None:
        self.u(v & (1 << n) - 1, n)

    def bytes(self) -> bytes:
        while len(self.bits) % 8:
            self.bits.append(0)
        out = bytearray()
        for i in range(0, len(self.bits), 8):
            b = 0
            for bit in self.bits[i : i + 8]:
                b = b << 1 | bit
            out.append(b)
        return bytes(out)


def parse_rect(d: bytes, off: int) -> int:
    br = BitReader(d, off)
    nb = br.u(5)
    for _ in range(4):
        br.s(nb)
    br.align()
    return br.byte


def encode_rect(xmin: int, xmax: int, ymin: int, ymax: int) -> bytes:
    nb = 1
    for v in (xmin, xmax, ymin, ymax):
        while not -(1 << nb - 1) <= v < 1 << nb - 1:
            nb += 1
    bw = BitWriter()
    bw.u(nb, 5)
    for v in (xmin, xmax, ymin, ymax):
        bw.s(v, nb)
    return bw.bytes()


def decode_matrix(d: bytes, off: int) -> tuple[dict, int]:
    br = BitReader(d, off)
    sx = sy = 65536
    r0 = r1 = 0
    tx = ty = 0
    if br.u(1):
        nb = br.u(5)
        sx, sy = (br.s(nb), br.s(nb))
    if br.u(1):
        nb = br.u(5)
        r0, r1 = (br.s(nb), br.s(nb))
    nb = br.u(5)
    tx, ty = (br.s(nb), br.s(nb))
    if br.bit:
        br.bit = 0
        br.byte += 1
    return ({"scale_x": sx, "scale_y": sy, "rot0": r0, "rot1": r1, "tx": tx, "ty": ty}, br.byte - off)


def encode_matrix(m: dict) -> bytes:
    bw = BitWriter()
    sx, sy = (m["scale_x"], m["scale_y"])
    if (sx, sy) != (65536, 65536):
        nb = 1
        for v in (sx, sy):
            while not -(1 << nb - 1) <= v < 1 << nb - 1:
                nb += 1
        bw.u(1, 1)
        bw.u(nb, 5)
        bw.s(sx, nb)
        bw.s(sy, nb)
    else:
        bw.u(0, 1)
    r0, r1 = (m["rot0"], m["rot1"])
    if (r0, r1) != (0, 0):
        nb = 1
        for v in (r0, r1):
            while not -(1 << nb - 1) <= v < 1 << nb - 1:
                nb += 1
        bw.u(1, 1)
        bw.u(nb, 5)
        bw.s(r0, nb)
        bw.s(r1, nb)
    else:
        bw.u(0, 1)
    nb = 1
    for v in (m["tx"], m["ty"]):
        while not -(1 << nb - 1) <= v < 1 << nb - 1:
            nb += 1
    bw.u(nb, 5)
    bw.s(m["tx"], nb)
    bw.s(m["ty"], nb)
    return bw.bytes()


class Tag:
    __slots__ = ("off", "code", "len", "body", "raw")

    def __init__(self, off, code, length, body, raw):
        self.off, self.code, self.len, self.body, self.raw = (off, code, length, body, raw)

    @property
    def name(self) -> str:
        return tag_name(self.code)

    def __repr__(self) -> str:
        return f"Tag(0x{self.off:06x} {self.name} len={self.len})"


def walk_tags(d: bytes, start: int, end: int) -> list[Tag]:
    out: list[Tag] = []
    off = start
    while off + 2 <= end:
        rec = struct.unpack_from("<H", d, off)[0]
        code, ln = (rec >> 6, rec & 63)
        if ln == 63:
            ln = struct.unpack_from("<I", d, off + 2)[0]
            body = off + 6
        else:
            body = off + 2
        raw = d[off : body + ln]
        out.append(Tag(off, code, ln, body, raw))
        if code == 0:
            break
        off = body + ln
    return out


def sprite_children(d: bytes, sp: Tag) -> list[Tag]:
    return walk_tags(d, sp.body + 4, sp.body + sp.len)


def emit_long_tag(code: int, body: bytes) -> bytes:
    return struct.pack("<H", code << 6 | 63) + struct.pack("<I", len(body)) + body


ACTION_NOARG: frozenset[int] = frozenset(
    {
        4,
        5,
        6,
        7,
        8,
        9,
        10,
        11,
        12,
        13,
        14,
        15,
        16,
        17,
        18,
        19,
        20,
        21,
        23,
        24,
        28,
        29,
        32,
        33,
        34,
        35,
        36,
        37,
        38,
        39,
        40,
        41,
        48,
        49,
        50,
        51,
        52,
        53,
        54,
        55,
        58,
        59,
        60,
        61,
        62,
        63,
        64,
        65,
        66,
        67,
        68,
        69,
        70,
        71,
        72,
        73,
        74,
        75,
        76,
        77,
        78,
        79,
        80,
        81,
        82,
        83,
        84,
        85,
        96,
        97,
        98,
        99,
        100,
        101,
        102,
        103,
        104,
        105,
        158,
    }
)
ACTION_SIZED: frozenset[int] = frozenset(
    {129, 131, 135, 136, 138, 139, 140, 141, 142, 143, 148, 150, 153, 154, 155, 157, 159}
)
ACTION_FUNCS = (142, 155)


def iter_actions(stream: bytes) -> list[dict]:
    out: list[dict] = []
    p = 0
    while p < len(stream):
        op = stream[p]
        if op == 0:
            out.append({"off": p, "op": op, "size": 0, "payload": p + 1, "nxt": p + 1})
            break
        if op in ACTION_NOARG:
            out.append({"off": p, "op": op, "size": 0, "payload": p + 1, "nxt": p + 1})
            p += 1
            continue
        if op not in ACTION_SIZED:
            raise SystemExit(f"unknown action opcode 0x{op:02X} at 0x{p:04X} in the stream")
        if p + 3 > len(stream):
            raise SystemExit(f"truncated action 0x{op:02X} at 0x{p:04X}")
        size = struct.unpack_from("<H", stream, p + 1)[0]
        pay = p + 3
        nxt = pay + size
        if nxt > len(stream):
            raise SystemExit(f"action 0x{op:02X} at 0x{p:04X} overruns the stream")
        rec = {"off": p, "op": op, "size": size, "payload": pay, "nxt": nxt}
        if op in ACTION_FUNCS:
            q = stream.index(b"\x00", pay, nxt)
            rec["name"] = stream[pay:q].decode("latin-1")
            code_len = struct.unpack_from("<H", stream, nxt - 2)[0]
            rec["code_len_off"] = nxt - 2
            rec["code_off"] = nxt
            rec["code_len"] = code_len
            nxt = rec["code_off"] + code_len
            rec["nxt"] = nxt
        out.append(rec)
        p = nxt
    return out


def find_function_actions(stream: bytes, names) -> list[dict]:
    want = set(names)
    return [a for a in iter_actions(stream) if a["op"] in ACTION_FUNCS and a.get("name") in want]


def inject_at_code_start(stream: bytes, action: dict, block: bytes) -> bytes:
    off, _nxt = (action["code_off"], action["nxt"])
    new_len = action["code_len"] + len(block)
    if new_len > 65535:
        raise SystemExit("the injected function body would not fit a UI16 codeLen")
    out = bytearray(stream)
    out[off:off] = block
    struct.pack_into("<H", out, action["code_len_off"], new_len)
    return bytes(out)


class Movie:
    def __init__(self, data: bytes, path: str = ""):
        self.d = data
        self.path = path
        if data[:3] not in (b"GFX", b"FWS", b"CWS"):
            raise SystemExit(f"not a GFx/SWF movie: {data[:3]!r}")
        self.sig = data[:3]
        self.version = data[3]
        self.file_length = struct.unpack_from("<I", data, 4)[0]
        rect_end = parse_rect(data, 8)
        self.rect_end = rect_end
        self.frame_rate, self.frame_count = struct.unpack_from("<HH", data, rect_end)
        self.first_tag = rect_end + 4
        self.tags = walk_tags(data, self.first_tag, len(data))

    def stage_bounds(self) -> tuple[int, int, int, int]:
        br = BitReader(self.d, 8)
        nb = br.u(5)
        return (br.s(nb), br.s(nb), br.s(nb), br.s(nb))

    def sprites(self) -> list[Tag]:
        return [t for t in self.tags if t.code == 39]

    def places(self, owner: Tag | None) -> list[Tag]:
        if owner is None:
            return [t for t in self.tags if t.code in (4, 26, 70)]
        return [t for t in walk_tags(self.d, owner.body + 4, owner.body + owner.len) if t.code in (4, 26, 70)]


def make_tag(code: int, body: bytes) -> bytes:
    """Emit the canonical short or long tag header for the given body."""
    length = len(body)
    if length < 0x3F:
        return struct.pack('<H', (code << 6) | length) + body
    return emit_long_tag(code, body)


def decode_place(mv: Movie, t: Tag) -> dict:
    """Decode PlaceObject2 (26) / PlaceObject3 (70). Returns a dict of what is present.

    PlaceObject2 fields follow its flag bits: character, matrix, CXFORMWITHALPHA, ratio,
    NUL-terminated name, then clip depth. PlaceObject3 has an additional flags byte; its
    existing decode path is retained here unchanged.

    The builder and verifier still prove the map drop-down clone byte-identical from raw tag
    bytes. This reader now decodes PlaceObject2's color transform and name fields so native
    controls can be inspected without inferring names from the remaining tag bytes.
    """
    d = mv.d
    p = t.body
    end = t.body + t.len
    out: dict = {'off': t.off, 'code': t.code, 'flags': 0, 'depth': None,
                 'char': None, 'matrix': None, 'name': None, 'ratio': None,
                 'color_transform': None, 'clipdepth': None, 'name_inferred': False}
    flags = d[p]
    out['flags'] = flags
    has_move = bool(flags & 0x01)
    has_char = bool(flags & 0x02)
    has_matrix = bool(flags & 0x04)
    is_place_object2 = t.code == 26
    if is_place_object2:
        has_color_transform = bool(flags & 0x08)
        has_ratio = bool(flags & 0x10)
        has_name = bool(flags & 0x20)
        has_clipdepth = bool(flags & 0x40)
    else:
        # Preserve the existing PlaceObject / PlaceObject3 interpretation.
        has_color_transform = False
        has_ratio = bool(flags & 0x08)
        has_name = bool(flags & 0x10)
        has_clipdepth = bool(flags & 0x20)
    has_clipaction = bool(flags & 0x80)
    p += 1
    out['depth'] = struct.unpack_from('<H', d, p)[0]
    p += 2
    if has_char:
        out['char'] = struct.unpack_from('<H', d, p)[0]
        p += 2
    if has_matrix:
        m, n = decode_matrix(d, p)
        out['matrix'] = m
        p += n
    if has_color_transform:
        br = BitReader(d, p)
        has_add_terms = bool(br.u(1))
        has_mult_terms = bool(br.u(1))
        nbits = br.u(4)
        multipliers = [br.s(nbits) for _ in range(4)] if has_mult_terms else None
        add_terms = [br.s(nbits) for _ in range(4)] if has_add_terms else None
        br.align()
        p = br.byte
        out['color_transform'] = {
            'has_mult_terms': has_mult_terms,
            'has_add_terms': has_add_terms,
            'nbits': nbits,
            'multipliers': multipliers,
            'add_terms': add_terms,
        }
    if has_ratio:
        out['ratio'] = struct.unpack_from('<H', d, p)[0]
        p += 2
    if has_name:
        if is_place_object2:
            name_end = d.find(b'\x00', p, end)
            if name_end < 0:
                raise ValueError(f'PlaceObject2 name at 0x{p:06x} is not NUL-terminated')
            out['name'] = d[p:name_end].decode('latin-1')
            p = name_end + 1
        else:
            n = d[p]
            out['name'] = d[p + 1:p + 1 + n].decode('latin-1')
            p += 1 + n
    else:
        # Preserve legacy unflagged-name inference only when no flagged PO2 fields remain.
        # In particular, printable ClipDepth bytes must not be mistaken for a name.
        if not (is_place_object2 and (has_clipdepth or has_clipaction)):
            tail = d[p:end]
            if tail:
                n = tail[0]
                if 0 < n <= 64 and 1 + n == len(tail) and all(32 <= c < 127 for c in tail[1:1 + n]):
                    out['name'] = tail[1:1 + n].decode('latin-1')
                    out['name_inferred'] = True
                    p += 1 + n
                else:
                    cand = tail[:-1] if tail.endswith(b'\x00') else tail
                    if 2 <= len(cand) <= 64 and all(32 <= c < 127 for c in cand):
                        out['name'] = cand.decode('latin-1')
                        out['name_inferred'] = True
                        p = end
    if is_place_object2 and has_clipdepth:
        out['clipdepth'] = struct.unpack_from('<H', d, p)[0]
        p += 2
    out['has_move'] = has_move
    out['has_clipdepth'] = has_clipdepth
    out['has_clipaction'] = has_clipaction
    out['bytes_consumed'] = p - t.body
    return out


def _matrix_decode_full(d: bytes, off: int) -> dict:
    br = BitReader(d, off)
    out = {
        "has_scale": 0,
        "sbits": 0,
        "scale_x": 65536,
        "scale_y": 65536,
        "has_rot": 0,
        "rbits": 0,
        "rot0": 0,
        "rot1": 0,
        "tbits": 0,
        "tx": 0,
        "ty": 0,
        "bits": 0,
    }
    out["has_scale"] = br.u(1)
    if out["has_scale"]:
        out["sbits"] = br.u(5)
        out["scale_x"], out["scale_y"] = (br.s(out["sbits"]), br.s(out["sbits"]))
    out["has_rot"] = br.u(1)
    if out["has_rot"]:
        out["rbits"] = br.u(5)
        out["rot0"], out["rot1"] = (br.s(out["rbits"]), br.s(out["rbits"]))
    out["tbits"] = br.u(5)
    out["tx"], out["ty"] = (br.s(out["tbits"]), br.s(out["tbits"]))
    out["bits"] = (
        1
        + (5 + 2 * out["sbits"] if out["has_scale"] else 0)
        + 1
        + (5 + 2 * out["rbits"] if out["has_rot"] else 0)
        + 5
        + 2 * out["tbits"]
    )
    return out


def reencode_translation(matrix_bytes: bytes, tx: int, ty: int) -> bytes:
    m = _matrix_decode_full(matrix_bytes, 0)
    if m["has_scale"] or m["has_rot"]:
        raise SystemExit("the source matrix is not a pure translation; refusing to re-encode")
    nbits = 1
    for v in (tx, ty):
        while not -(1 << nbits - 1) <= v < 1 << nbits - 1:
            nbits += 1
    total_bits = 1 + 1 + 5 + 2 * nbits
    nbytes = (total_bits + 7) // 8
    if nbytes != len(matrix_bytes):
        raise SystemExit(
            f"the re-encoded translation needs {nbytes} B, the source matrix is {len(matrix_bytes)} B (tx={tx} ty={ty})"
        )
    bw = BitWriter()
    bw.u(0, 1)
    bw.u(0, 1)
    bw.u(nbits, 5)
    bw.s(tx, nbits)
    bw.s(ty, nbits)
    out = bw.bytes()
    if len(out) != len(matrix_bytes):
        raise SystemExit(f"the re-encoded matrix is {len(out)} B, not {len(matrix_bytes)} B")
    back = _matrix_decode_full(out, 0)
    if (back["tx"], back["ty"]) != (tx, ty) or back["bits"] > len(out) * 8:
        raise SystemExit("the re-encoded matrix does not round-trip")
    return out
