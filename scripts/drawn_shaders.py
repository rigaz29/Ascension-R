#!/usr/bin/env python3
"""The fragment programs that play has drawn with, for the order of the pixel shaders' build (port/precompile.cpp).

    Ascension-R.exe --list-pixel-shaders list.txt
    python scripts/drawn_shaders.py list.txt <shader cache>.dxil [...]

Adds what those shader caches drew with to port/pixel_shaders_drawn.inc: the upper halves of the programs' ids, nothing
of the programs themselves. Says how many of each kind of entry were drawn, which is what the build's rule for the light
sets rests on (docs/notes/2026-12-24-pixel-shaders-drawn.md). Python 3.14 or later (compression.zstd).
"""
import collections
import re
import struct
import sys
from compression import zstd
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "port" / "pixel_shaders_drawn.inc"
ENTRY = re.compile(r"([0-9A-F]{8})_([0-9A-F]{8})")


def records(data, at):
    while len(data) - at >= 8:
        tag, size = struct.unpack_from("<4sI", data, at)
        if len(data) - at - 8 < size:
            break
        yield tag, data[at + 8:at + 8 + size]
        at += 8 + size


def sources(path):
    """The keys of the sources a shader cache has, its journal's too."""
    pack = Path(path).read_bytes()
    packed, pack_id, folded = struct.unpack_from("<QQQ", pack, 24)
    window = {zstd.DecompressionParameter.window_log_max: 31}
    recs = list(records(zstd.ZstdDecompressor(options=window).decompress(pack[48:48 + packed]), 0))
    journal = Path(str(path) + ".journal")
    if journal.exists():
        data = journal.read_bytes()
        same = len(data) >= 16 and struct.unpack_from("<Q", data, 8)[0] == pack_id and folded >= 16
        recs += records(data, folded if same else 16)
    return {struct.unpack_from("<Q", body)[0] for tag, body in recs if tag == b"SRCK"}


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    progs = []
    for line in open(sys.argv[1], encoding="latin-1"):
        if not line.startswith("W "):
            ident, key, _, name = line.rstrip("\n").split(" ", 3)
            progs.append((int(ident, 16) >> 32, int(key, 16), ENTRY.fullmatch(name)))
    cached = set().union(*(sources(p) for p in sys.argv[2:]))
    unlit = {m[1] for _, _, m in progs if m and m[2] == "00000000"}
    kinds = collections.defaultdict(set)
    for _, key, m in progs:
        kinds[key].add("not named" if not m else m[2] if m[1] in unlit else "no unlit one")
    count = collections.defaultdict(collections.Counter)
    for key, kind in kinds.items():
        kept = kind & {"not named", "no unlit one", "00000000", "651291EA"}
        count[min(kept) if kept else "left out"][key in cached] += 1
    for kind, c in sorted(count.items()):
        print("%-13s %6d drawn, %6d not" % (kind, c[True], c[False]))
    ids = {ident for ident, key, _ in progs if key in cached}
    old = {int(x, 16) for x in re.findall(r"0x[0-9a-f]+", OUT.read_text())} if OUT.exists() else set()
    new = ["0x%08x," % i for i in sorted(ids | old)]
    OUT.write_text("".join(" ".join(new[i:i + 10]) + "\n" for i in range(0, len(new), 10)), newline="\n")
    print("%s: %d, %d of them new" % (OUT.name, len(new), len(ids - old)))


if __name__ == "__main__":
    main()
