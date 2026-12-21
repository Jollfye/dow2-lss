"""Check artefact size against an explicitly supplied reader's source.

No repository fallback is used. The check follows source patterns; it is not
a C++ compiler or a claim about a different binary.
"""
from __future__ import annotations

import re

MODULE_REL = "supplied reader source"


HEADER_OVER = "reader_header_over_bound"


ENTRY_OVER = "reader_entry_over_bound"


COUNTS_OVER = "reader_counts_over_bound"


READ_MAX_OVER = "reader_read_max_exceeded"


UNREADABLE = "reader_bound_unreadable"


_READFILE = re.compile(r"ReadFile\(\s*h\s*,\s*g_gearTableText\s*,\s*([A-Za-z_]\w*)\s*,")


_READFILE_BUFFER = r"char\s+g_gearTableText\s*\[\s*%s\s*\+\s*1u\s*\]"


class BoundsUnreadable(Exception):
    """The bound could not be read out of the reader's own source.  Never a silent pass."""

    def __init__(self, detail: str):
        super().__init__("%s: %s" % (UNREADABLE, detail))
        self.name = UNREADABLE
        self.detail = detail


def _const_unsigned(text: str, name: str, where: str) -> int:
    """The value of ONE `const unsigned <name> = <n>u;` declaration - exactly one, or a refusal."""
    pat = re.compile(r"^[ \t]*const[ \t]+unsigned[ \t]+%s[ \t]*=[ \t]*(\d+)[uU]?[ \t]*;"
                     % re.escape(name), re.MULTILINE)
    hits = pat.findall(text)
    if len(hits) != 1:
        raise BoundsUnreadable("%s does not declare `%s` exactly once (found %d) - this check will not "
                               "guess the bound the reader uses" % (where, name, len(hits)))
    value = int(hits[0])
    if value <= 0:
        raise BoundsUnreadable("%s declares `%s = %d`, which is not a bound" % (where, name, value))
    return value


def _reader_body(text: str, signature: str) -> str:
    if signature not in text:
        raise BoundsUnreadable("%s carries no `%s` - the reader this check measures is not there"
                               % (MODULE_REL, signature))
    return text.split(signature, 1)[1].split("\n}\n", 1)[0]


def read_bounds(module_text: str, source_label: str) -> dict:
    """Measure the supplied reader source; never fall back to a repository path."""
    path = source_label
    text = module_text

    header_max = _const_unsigned(text, "kWargearHeaderMax", MODULE_REL)
    entry_max = _const_unsigned(text, "kWargearEntryLineMax", MODULE_REL)
    counts_max = _const_unsigned(text, "kWargearCountsMax", MODULE_REL)

    calls = _READFILE.findall(text)
    if len(calls) != 2:
        raise BoundsUnreadable("the two table readers do not each read their whole file with one "
                               "`ReadFile(h, g_gearTableText, <bound>, &got, 0)` call (found %d)"
                               % len(calls))
    if len(set(calls)) != 1:
        raise BoundsUnreadable("the two table readers read their files with DIFFERENT bounds (%s), so "
                               "there is no single whole-file bound to measure against"
                               % ", ".join(sorted(set(calls))))
    read_name = calls[0]
    read_max = _const_unsigned(text, read_name, MODULE_REL)
    if not re.search(_READFILE_BUFFER % re.escape(read_name), text):
        raise BoundsUnreadable("the whole-file buffer is not declared as `char g_gearTableText[%s + 1u]`, "
                               "so a read bounded by %s could overflow it" % (read_name, read_name))

    for signature in ("bool GearTableLoad(", "bool CellTableLoad("):
        body = _reader_body(text, signature)
        for decl, const, what in (("header", "kWargearHeaderMax", "header"),
                                  ("line", "kWargearEntryLineMax", "entry line"),
                                  ("counts", "kWargearCountsMax", "census")):
            declaration = (r"^[ \t]*char[ \t]+%s[ \t]*\[[ \t]*%s[ \t]*\]"
                           r"[ \t]*(?:(?:=[ \t]*)?\{[ \t]*0?[ \t]*\})?[ \t]*;"
                           % (re.escape(decl), re.escape(const)))
            if not re.search(declaration, body, re.MULTILINE):
                raise BoundsUnreadable("%s does not declare its %s buffer with `%s` - the bound this "
                                       "check reads would not be the bound the reader uses"
                                       % (signature, what, const))
            literal = re.search(r"^[ \t]*char[ \t]+%s[ \t]*\[[ \t]*\d+[ \t]*\]"
                                % re.escape(decl), body, re.MULTILINE)
            if literal:
                raise BoundsUnreadable("%s still carries the literal buffer `%s` beside `%s`"
                                       % (signature, literal.group(0), const))
        guard_at = body.find("if (headerLen + 1u > sizeof(header))")
        copy_at = body.find("header[i] = text[i];")
        if guard_at < 0:
            raise BoundsUnreadable("%s has no `headerLen + 1u > sizeof(header)` guard" % signature)
        if copy_at < 0 or guard_at > copy_at:
            raise BoundsUnreadable("%s does not bound the header BEFORE it copies it" % signature)
        guard_at = body.find("if (lineLen + 1u > sizeof(line))")
        copy_at = body.find("line[i] = body[at + i];")
        if guard_at < 0:
            raise BoundsUnreadable("%s has no `lineLen + 1u > sizeof(line)` guard" % signature)
        if copy_at < 0 or guard_at > copy_at:
            raise BoundsUnreadable("%s does not bound an entry line BEFORE it copies it" % signature)

    return {"header_max": header_max, "entry_max": entry_max, "counts_max": counts_max,
            "read_max": read_max, "read_max_name": read_name, "source": str(path),
            "module_rel": source_label}


def measure(raw: bytes) -> dict:
    """The artefact AS THE READER SEES IT: the header line, then every non-empty line after the first LF.

    The module splits exactly this way (`memchr(text, '\\n', len)` for the header, then a walk that skips
    empty lines), so the lengths here are the lengths the reader's own comparisons see - no re-rendering,
    no re-serialising, no "the file would be this long if we wrote it again".
    """
    lines = raw.split(b"\n")
    header = len(lines[0]) if lines else 0
    entry_max = 0
    entry_max_line = 0
    entries = 0
    for index, line in enumerate(lines[1:], start=2):
        if not line:
            continue
        entries += 1
        if len(line) > entry_max:
            entry_max = len(line)
            entry_max_line = index
    return {"bytes": len(raw), "header": header, "entries": entries,
            "entry_max": entry_max, "entry_max_line": entry_max_line}


def counts_object_len(raw: bytes):
    """Return the length inside the header's `counts` braces, or None if absent.

    Count balanced braces so nested objects such as `limits` are included in
    the buffer bound; the first closing brace is not necessarily the end.
    """
    head = raw.split(b"\n", 1)[0]
    m = re.search(rb'"counts"\s*:\s*\{', head)
    if not m:
        return None
    depth = 0
    start = m.end()
    i = start
    while i < len(head):
        c = head[i:i + 1]
        if c == b"{":
            depth += 1
        elif c == b"}":
            if depth == 0:
                return i - start
            depth -= 1
        i += 1
    return None


def check_artefact(raw: bytes, bounds: dict, where: str = "the artefact") -> list:
    """Measured source bounds exceeded, as `(name, detail)` pairs.

    An empty list means these checks fit, not that every native reader condition
    or a particular compiled binary has been validated.
    """
    facts = measure(raw)
    problems = []
    if facts["bytes"] > bounds["read_max"]:
        problems.append((
            READ_MAX_OVER,
            "%s is %d bytes and the reader reads at most %d (%s in %s), so it would read a TRUNCATED "
            "file and refuse it by the wrong name (`table_bytes_mismatch`)" % (
                where, facts["bytes"], bounds["read_max"], bounds["read_max_name"],
                bounds["module_rel"])))
    if facts["header"] + 1 > bounds["header_max"]:
        problems.append((
            HEADER_OVER,
            "%s's header line (line 1) is %d characters and needs %d with its NUL, and the reader's own "
            "bound (`kWargearHeaderMax = %d` in %s) fits %d - the module refuses it by name "
            "`header_over_bound` and draws NOTHING" % (
                where, facts["header"], facts["header"] + 1, bounds["header_max"],
                bounds["module_rel"], bounds["header_max"] - 1)))
    census = counts_object_len(raw)
    if census is not None and census + 1 > bounds["counts_max"]:
        problems.append((
            COUNTS_OVER,
            "%s's header carries a `counts` object of %d characters, which needs %d with its NUL, and the "
            "reader's own buffer (`kWargearCountsMax = %d` in %s) fits %d - the module refuses the "
            "artefact under the name `counts_absent`, which blames a census that is there" % (
                where, census, census + 1, bounds["counts_max"], bounds["module_rel"],
                bounds["counts_max"] - 1)))
    if facts["entry_max"] + 1 > bounds["entry_max"]:
        problems.append((
            ENTRY_OVER,
            "%s's longest entry line is line %d with %d characters, which needs %d with its NUL, and the "
            "reader's own bound (`kWargearEntryLineMax = %d` in %s) fits %d - the module refuses the "
            "artefact by name `entry_over_bound`" % (
                where, facts["entry_max_line"], facts["entry_max"], facts["entry_max"] + 1,
                bounds["entry_max"], bounds["module_rel"], bounds["entry_max"] - 1)))
    return problems
