# Exact minimal source slices from scripts/gfxrw.py; see metadata/source-provenance.json.
from __future__ import annotations
import struct

class BitReader:
    def __init__(self, data: bytes, pos: int = 0):
        self.d, self.byte, self.bit = data, pos, 0

    def align(self) -> None:
        if self.bit:
            self.bit = 0
            self.byte += 1

    def u(self, n: int) -> int:
        v = 0
        for _ in range(n):
            v = (v << 1) | ((self.d[self.byte] >> (7 - self.bit)) & 1)
            self.bit += 1
            if self.bit == 8:
                self.bit, self.byte = 0, self.byte + 1
        return v

    def s(self, n: int) -> int:
        if n == 0:
            return 0
        v = self.u(n)
        return v - (1 << n) if v & (1 << (n - 1)) else v

def parse_rect(d: bytes, off: int) -> int:
    br = BitReader(d, off)
    nb = br.u(5)
    for _ in range(4):
        br.s(nb)
    br.align()
    return br.byte

class Tag:
    __slots__ = ('off', 'code', 'len', 'body', 'raw')

    def __init__(self, off, code, length, body, raw):
        self.off, self.code, self.len, self.body, self.raw = off, code, length, body, raw

def record_header(code: int, length: int) -> bytes:
    if length < 0x3F:
        return struct.pack('<H', (code << 6) | length)
    return struct.pack('<HI', (code << 6) | 0x3F, length)

def make_tag(code: int, body: bytes) -> bytes:
    return record_header(code, len(body)) + body

def walk_tags(d: bytes, start: int, end: int) -> list[Tag]:
    """Walk a tag sequence.

    MEASURED layout of this container (settled by walking the main timeline twice: only this
    reading reaches `End` AND lands every placement name on its real bytes):

      * `tag + 0` : UI16 `(code << 6) | len`
      * `len == 0x3F` - the LONG form, which is nearly every tag in this movie: a UI32 length
        at `tag + 2`, the BODY at `tag + 6`, i.e. a 6-byte header
      * otherwise the SHORT form (the file's first tags: `ExporterInfo`, `FileAttributes`,
        `SetBackgroundColor`): the body is at `tag + 2`, a 2-byte header

    `work\\gfx\\gfxtags.py` reads a uniform 6-byte header, which is why it reports the same
    tag offsets for long tags; its `--tags` DefineSprite child walk starts one tag too late,
    so this tool's `sprite_children()` is the authority for a sprite's display list.
    """
    out: list[Tag] = []
    off = start
    while off + 2 <= end:
        rec = struct.unpack_from('<H', d, off)[0]
        code, ln = rec >> 6, rec & 0x3F
        if ln == 0x3F:
            ln = struct.unpack_from('<I', d, off + 2)[0]
            body = off + 6
        else:
            body = off + 2
        raw = d[off:body + ln]
        out.append(Tag(off, code, ln, body, raw))
        if code == 0:
            break
        off = body + ln
    return out

class Movie:
    def __init__(self, data: bytes, path: str = ''):
        self.d = data
        self.path = path
        if data[:3] not in (b'GFX', b'FWS', b'CWS'):
            raise SystemExit(f'not a GFx/SWF movie: {data[:3]!r}')
        self.sig = data[:3]
        self.version = data[3]
        self.file_length = struct.unpack_from('<I', data, 4)[0]
        rect_end = parse_rect(data, 8)
        self.rect_end = rect_end
        self.frame_rate, self.frame_count = struct.unpack_from('<HH', data, rect_end)
        self.first_tag = rect_end + 4
        self.tags = walk_tags(data, self.first_tag, len(data))
