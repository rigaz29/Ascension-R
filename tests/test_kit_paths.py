#!/usr/bin/env python3
"""gowa.py's messages name a path on another drive as it is (issue #1).

On a player's PC the Kit is beside Ascension-R.exe and GOWA_WORK in the data folder. With the Kit on E: and the data on
C:, os.path.relpath(<the data>, <the Kit>) raised "path is on mount 'C:', start on mount 'E:'", and the Kit's build
stopped on the message after its first lift.

Usage:
    python tests/test_kit_paths.py
"""
import os
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import gowa  # noqa: E402


class Shown(unittest.TestCase):
    def test_a_path_in_the_tree_is_relative(self):
        self.assertEqual(gowa.shown(os.path.join(gowa.ROOT, "spu", "wwspm")), os.path.join("spu", "wwspm"))

    @unittest.skipUnless(os.name == "nt", "drives are Windows'")
    def test_a_path_on_another_drive_is_as_it_is(self):
        drive = "F:" if os.path.splitdrive(gowa.ROOT)[0].upper() == "E:" else "E:"
        p = drive + "\\Ascension-R\\work\\spu\\wwspm"
        with self.assertRaises(ValueError):
            os.path.relpath(p, gowa.ROOT)      # what the Kit's build stopped on
        self.assertEqual(gowa.shown(p), p)

    def test_no_message_takes_a_work_folder_relative_to_the_tree(self):
        """The folders under GOWA_WORK, and GOWA_ELF, go through shown() in every message."""
        src = (ROOT / "scripts" / "gowa.py").read_text(encoding="utf-8")
        work = re.findall(r"^([A-Z_]+) = os\.path\.join\((?:WORK|ANALYSIS|RECOMPILED)\b", src, re.M)
        self.assertIn("WWS_PM_DIR", work)
        for name in work + ["elf", "WORK", "ANALYSIS", "RECOMPILED"]:
            self.assertNotIn("os.path.relpath(%s, ROOT)" % name, src, name)

    def test_the_bench_names_an_exe_on_another_drive(self):
        """bench.py records the exe it ran: one unpacked on D: stopped it too."""
        src = (ROOT / "scripts" / "bench.py").read_text(encoding="utf-8")
        self.assertNotIn("os.path.relpath(exe, ROOT)", src)
        self.assertNotIn("os.path.relpath(out, ROOT)", src)


class Brackets(unittest.TestCase):
    """A Kit in a folder with [ and ] in its name finds its files (issue #82): glob read "God of War [BCES01741]" as a
    set of letters, found none of native/spu_*.c, and the game's DLL did not link."""

    def test_the_native_sources_in_a_folder_with_brackets(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            root = os.path.join(d, "God of War [BCES01741]", "kit")
            os.makedirs(os.path.join(root, "native"))
            for n in ("spu_edge_skin.c", "spu_g6_noise.c", "spu_edge_job.h"):
                open(os.path.join(root, "native", n), "w").close()
            with open(os.path.join(root, gowa.KIT_FILES), "w", encoding="utf-8") as f:
                f.write("native/spu_edge_skin.c\nnative/spu_g6_noise.c\nnative/spu_edge_job.h\n")
            self.assertEqual(gowa.kit_native_sources(root), ["spu_edge_skin.c", "spu_g6_noise.c"])
            self.assertEqual(len(gowa.glob_in(os.path.join(d, "God of War [BCES01741]"), "kit", "native", "*.h")), 1)

    def test_no_glob_takes_a_folder_unescaped(self):
        src = (ROOT / "scripts" / "gowa.py").read_text(encoding="utf-8")
        self.assertEqual(re.findall(r"\bglob\.i?glob\((?!os\.path\.join\(glob\.escape)", src), [])


if __name__ == "__main__":
    unittest.main()
