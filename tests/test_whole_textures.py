#!/usr/bin/env python3
"""The whole versions of textures the game draws small: scripts/texture_streams.py, which finds them in a level's files,
and port/whole_textures.cpp, which reads them from an archive. The files are made here; nothing of the game's.

    python tests/test_whole_textures.py
"""
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tests")]
import gametext as gt  # noqa: E402
import modtools as mt  # noqa: E402
import texture_streams as ts  # noqa: E402
from test_textures import toolchain  # noqa: E402

PS3 = ROOT / "ps3recomp"
DRIVER = r"""
#include "whole_textures.h"
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
/* t.exe <usrdir> <out> <file> <small> <whole> <format> <w> <h> <top> <levels> <stream> <rest> */
int wmain(int c, wchar_t** v)
{
    if (c == 2) { int n = 0; whole_textures_each([&](int, const WholeTex&) { n++; }); printf("%d %llu\n", n, (unsigned long long)whole_textures_bytes()); return 0; }
    WholeTex t;
    t.part = _wcstoui64(v[4], NULL, 16);
    t.whole = _wcstoui64(v[5], NULL, 16);
    t.file = 0;
    t.fmt = (uint8_t)_wtoi(v[6]);
    t.w = (uint16_t)_wtoi(v[7]);
    t.h = (uint16_t)_wtoi(v[8]);
    t.top = (uint8_t)_wtoi(v[9]);
    t.levels = (uint8_t)_wtoi(v[10]);
    t.stream = (uint32_t)_wcstoui64(v[11], NULL, 10);
    t.rest = (uint32_t)_wcstoui64(v[12], NULL, 10);
    char file[200];
    WideCharToMultiByte(CP_UTF8, 0, v[3], -1, file, sizeof file, NULL, NULL);
    whole_textures_from(v[1]);
    uint32_t form = 0, levels = 0;
    std::vector<uint8_t> chain;
    std::string why;
    if (!whole_texture_read(t, file, &form, &levels, &chain, &why)) { printf("no: %s\n", why.c_str()); return 0; }
    FILE* f = _wfopen(v[2], L"wb");
    fwrite(chain.data(), 1, chain.size(), f);
    fclose(f);
    printf("form %u levels %u\n", form, levels);
    return 0;
}
"""


def chain(rnd, w, h, unit, packs):
    """A full chain's bytes, and where each level starts; packs: of bytes that zlib makes smaller."""
    out, at = b"", []
    while True:
        n = mt.level_bytes(w, h, unit)
        at.append(len(out))
        out += bytes([rnd.randrange(4)]) * n if packs else rnd.randbytes(n)
        if w == 1 and h == 1:
            return out, at
        w, h = max(1, w // 2), max(1, h // 2)


def entry(name, cc, w, h, off, data):
    """A WAD's texture entry: 208 bytes of heads, then the levels it holds."""
    b = bytearray(208)
    struct.pack_into(">II", b, 60, off, 2)
    struct.pack_into("<II", b, 92, h, w)
    b[164:168] = cc
    b = bytes(b) + data
    e = struct.pack(">HHI", 1, 0x16, len(b)) + name.encode().ljust(56, b"\0") + b
    return e + b"\0" * (-len(e) % 16)


class WholeTextures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        clang, env = toolchain()
        cls.tmp = tempfile.mkdtemp(prefix="whole-")
        cls.exe = os.path.join(cls.tmp, "t.exe")
        src = os.path.join(cls.tmp, "t.cpp")
        Path(src).write_text(DRIVER)
        z = ROOT / "third_party" / "zlib"
        cmd = [clang, "/nologo", "/O1", "/EHsc", "/std:c++17", "-D_CRT_SECURE_NO_WARNINGS", "/I" + str(ROOT / "port"),
               "/I" + str(ROOT), "/I" + str(PS3 / "include"), "/I" + str(PS3 / "libs" / "video"), "/I" + str(PS3), src,
               str(ROOT / "port" / "whole_textures.cpp"), str(PS3 / "libs" / "video" / "rsx_tex_replace.c"),
               str(PS3 / "libs" / "video" / "rsx_texture_layout.c"),
               *[str(z / f) for f in ("adler32.c", "crc32.c", "inffast.c", "inflate.c", "inftrees.c", "zutil.c")],
               "/Fe" + cls.exe, "/Fo" + cls.tmp + "\\"]
        r = subprocess.run(cmd, capture_output=True, text=True, env=env, cwd=cls.tmp)
        if r.returncode:
            raise AssertionError(r.stdout + r.stderr)
        # A level of three textures, each over the edge of an archive's 64 KB blocks; the second packs, the others not.
        rnd = random.Random(7)
        wad, cls.ts, cls.want = b"", rnd.randbytes(5000), {}
        for name, cc, unit, w, h, packs in (("TXA.1.dds", b"DXT1", 8, 512, 512, False),
                                            ("TXB.2.dds", b"DXT5", 16, 1024, 512, True),
                                            ("TXC.3.dds", b"DXT3", 16, 256, 256, False)):
            data, at = chain(rnd, w, h, unit, packs)
            wad += entry(name, cc, w, h, len(cls.ts), data[at[2]:])
            cls.ts += data[:at[2]]
            cls.want[(w, h)] = (data, len(at), {b"DXT1": 1, b"DXT3": 2, b"DXT5": 3}[cc])
        cls.wad = wad + entry("TXD.4.dds", b"DXT1", 64, 64, 0xFFFFFFFF, chain(rnd, 64, 64, 8, False)[0])   # whole in the WAD
        cls.usr = os.path.join(cls.tmp, "Spiel \u00fc", "USRDIR")
        os.makedirs(cls.usr)
        Path(cls.usr, "HECA.PSARC").write_bytes(gt.psarc_pack({"/WAD/A.WAD": cls.wad, "/WAD/A.TS": cls.ts, "/X.TXT": b"x"}))
        Path(cls.usr, "BROKEN.PSARC").write_bytes(b"PSAR" + b"\xff" * 400)
        cls.rows = list(ts.streamed(cls.wad, cls.ts))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def read(self, row, usr=None, name="/WAD/A.WAD"):
        small, whole, fmt, w, h, top, levels, off, at = row
        out = os.path.join(self.tmp, "out.bin")
        if os.path.exists(out):
            os.remove(out)
        r = subprocess.run([self.exe, usr or self.usr, out, name, "%016x" % small, "%016x" % whole,
                            *map(str, (fmt, w, h, top, levels, off, at))], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout.strip(), Path(out).read_bytes() if os.path.exists(out) else None

    def test_found_and_read(self):
        self.assertEqual(len(self.rows), 3)
        for row in self.rows:
            data, n, form = self.want[(row[3], row[4])]
            said, got = self.read(row)
            self.assertEqual(said, "form %d levels %d" % (form, n))
            self.assertEqual(got, data)

    def test_another_release(self):
        row = list(self.rows[0])
        row[7] += 8        # another place in the stream
        self.assertIn("another release", self.read(row)[0])
        row = list(self.rows[0])
        row[8] += 8        # and in the WAD
        self.assertIn("another release", self.read(row)[0])

    def test_not_there(self):
        self.assertIn("not in the game's archives", self.read(self.rows[0], name="/WAD/B.WAD")[0])
        self.assertIn("not in the game's archives", self.read(self.rows[0], usr=self.tmp)[0])
        row = list(self.rows[0])
        row[7] = len(self.ts) - 100      # past the file's end
        self.assertIn("cannot be read", self.read(row)[0])

    def test_table(self):
        r = subprocess.run([self.exe, "-"], capture_output=True, text=True)
        n, most = map(int, r.stdout.split())
        self.assertGreater(n, 1000)
        self.assertLess(most, 600 << 20)


if __name__ == "__main__":
    unittest.main()
