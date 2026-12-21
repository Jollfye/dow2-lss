"""Format and supported identities of the companion resource tables."""
from __future__ import annotations

from collections import Counter
import json
import sys
from pathlib import Path

_PACKAGING_ROOT = Path(__file__).resolve().parents[1]
if str(_PACKAGING_ROOT) not in sys.path:
    sys.path.insert(0, str(_PACKAGING_ROOT))

from ui.codec import toolchain  # noqa: E402


TABLE_PINS = json.loads((_PACKAGING_ROOT / "config" / "companion_table_pins.json").read_text(encoding="utf-8"))
BODY_SHA256 = TABLE_PINS["art_rows_sha256"]
ENTRY_FIELDS = ("ordinal", "art", "art_len", "page", "list", "group", "slot")


def canon(value: object) -> bytes:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def canonical_body(rows: list) -> bytes:
    return b"".join(canon(row) + b"\n" for row in rows)


def render_build_table(rows: list) -> bytes:
    body = canonical_body(rows)
    toolchain.require(toolchain.sha(body) == BODY_SHA256, "art_body_sha256_mismatch")
    aliases = [count for count in Counter(row["art"] for row in rows).values() if count > 1]
    header = {
        "ev": "wargear_ordinal_art_table", "kind": "derived", "format": 1,
        "entry_fields": list(ENTRY_FIELDS), "table_bytes": len(body), "table_sha256": BODY_SHA256,
        "counts": {"entries": len(rows), "min_ordinal": rows[0]["ordinal"],
                   "max_ordinal": rows[-1]["ordinal"], "art_alias_groups": len(aliases),
                   "art_alias_ordinals": sum(aliases)},
    }
    raw = canon(header) + b"\n" + body
    expected = TABLE_PINS["game_art"]
    toolchain.require(len(raw) == expected["bytes"] and toolchain.sha(raw) == expected["sha256"],
                      "game_art_sha256_mismatch")
    return raw
