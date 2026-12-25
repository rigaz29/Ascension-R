#!/usr/bin/env python3
"""The game's code for a CPU with AVX and without AVX2 and FMA3 (port/kit/avx_only.h, gowa.py --cpu avx).

Builds tests/test_avx_only.c with clang-cl and runs it: every stand-in against the CPU's own instruction, bit for bit,
to nearest and toward zero. That part needs a CPU with AVX2 and FMA3. Then: all the intrinsics the sources use build
with -mavx alone, and the options and the launcher's side agree on the two kinds.

Usage:
    python tests/test_avx_only.py
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import gowa  # noqa: E402

HEADER = ROOT / "port" / "kit" / "avx_only.h"
# Every intrinsic of AVX2 and FMA3 by its name: the 256-bit integer ones, a shift by each lane's own count, a gather.
NEW = re.compile(r"\b_mm256_(?:\w+_(?:epi|epu)(?:8|16|32|64)|\w+_si256|\w*i128_si256|permutevar8x32_ps|f\w+_p[sd])\b"
                 r"|\b_mm_(?:s[rl][la]v_epi32|f(?:n?madd|n?msub)_\w+|broadcast\w+|blend_epi32)\b")
# Of those by the pattern, what AVX has itself.
AVX = re.compile(r"_mm256_(?:set1?|setr|castps|castpd|cvtps|cvttps|cvtpd|load|loadu|store|storeu|stream|setzero|insertf128|"
                 r"extractf128|testz|testc|testnzc|castsi128|zextsi128|insert|extract|floor|undefined|lddqu|set_m128i)_")


def compiler():
    env = gowa.toolchain_env()
    clang = shutil.which("clang-cl", path=env.get("PATH"))
    if not clang:
        if os.environ.get("CI"):
            raise AssertionError("no clang-cl")
        raise unittest.SkipTest("no clang-cl")
    return clang, env


class StandIns(unittest.TestCase):
    def run_it(self, *defs):
        clang, env = compiler()
        with tempfile.TemporaryDirectory() as tmp:
            exe = os.path.join(tmp, "t.exe")
            r = subprocess.run([clang, "/nologo", "/O2", "-mavx2", "-mfma", "/clang:-ffp-contract=off", "/clang:-frounding-math",
                                *defs, "/I" + str(HEADER.parent), str(ROOT / "tests" / "test_avx_only.c"), "/Fe" + exe,
                                "/Fo" + tmp + "\\"], capture_output=True, text=True, env=env, cwd=tmp)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout)
            return r.stdout.strip()

    def test_the_same_as_the_cpus_own(self):
        self.assertEqual(self.run_it(), "60 of 60 the same")

    def test_the_same_toward_zero(self):
        self.assertEqual(self.run_it("-DAVX_ONLY_TOWARD_ZERO"), "6 of 6 the same")


class Sources(unittest.TestCase):
    def test_every_intrinsic_the_sources_use_has_a_stand_in(self):
        names = set(re.findall(r"^#define (_mm\w+) p_mm", HEADER.read_text(encoding="utf-8"), re.M))
        files = [*(ROOT / "native").glob("spu_*.[ch]"), *(ROOT / "ps3recomp" / "runtime" / "spu").glob("*.h"),
                 *(ROOT / "ps3recomp" / "runtime" / "ppu").glob("*.h")]
        used = set()
        for p in files:
            used |= {n for n in NEW.findall(p.read_text(encoding="utf-8", errors="replace")) if not AVX.match(n)}
        self.assertIn("_mm256_shuffle_epi8", used)
        self.assertEqual(sorted(used - names), [])


class Flags(unittest.TestCase):
    def test_avx_has_neither_avx2_nor_fma3(self):
        for kind, src in (("ppu", "x.cpp"), ("spu", "x.c")):
            f = gowa.module_flags(kind, src, None, "avx")
            self.assertFalse([x for x in f if x.endswith(("-mavx2", "-mfma"))], kind)
            self.assertTrue([x for x in f if x.endswith("-mavx")], kind)
            self.assertTrue([x for x in f if x.startswith("/FI") and x.endswith("avx_only.h")], kind)
            self.assertEqual("-DAVX_ONLY_TOWARD_ZERO" in f, kind == "spu")

    def test_avx2_is_what_is_built_unasked(self):
        for kind, src in (("ppu", "x.cpp"), ("spu", "x.c"), ("c", "game_module.c")):
            f = gowa.module_flags(kind, src)
            self.assertEqual(f, gowa.module_flags(kind, src, None, "avx2"))
            self.assertFalse([x for x in f if "avx_only" in x.lower()])

    def test_the_launcher_and_the_build_say_the_same_words(self):
        self.assertEqual(gowa.CPUS, ("avx2", "avx"))
        self.assertIn(' --cpu avx"', (ROOT / "port" / "launcher.cpp").read_text(encoding="utf-8"))
        host = (ROOT / "port" / "game_module_host.c").read_text(encoding="utf-8")
        self.assertIn('"cpu = "', host)
        self.assertIn("\\ncpu = %s\\n", (ROOT / "scripts" / "gowa.py").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
