#!/usr/bin/env python3
"""The Kit's DLL goes onto the disk whole before it takes its name, and its size and SHA-256 are what the launcher checks
at Play (gowa.py: put_on_disk; port/game_module_host.c: game_module_check). Made-up files, no game file.

Usage:
    python tests/test_kit_on_disk.py
"""
import hashlib
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import gowa  # noqa: E402


class OnDisk(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="kit-disk-"))
        self.src, self.to = self.dir / "made.dll", self.dir / "game.dll"
        self.data = os.urandom((2 << 20) + 12345)
        self.src.write_bytes(self.data)

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_a_whole_copy_with_its_size_and_digest(self):
        self.to.write_bytes(b"the one before")
        self.assertEqual(gowa.put_on_disk(str(self.src), str(self.to)),
                         (len(self.data), hashlib.sha256(self.data).hexdigest()))
        self.assertEqual(self.to.read_bytes(), self.data)
        self.assertFalse(Path(str(self.to) + ".new").exists())

    def test_on_the_disk_before_it_has_the_name(self):
        did = []
        fsync, replace = os.fsync, os.replace
        with mock.patch.object(gowa.os, "fsync", lambda fd: (did.append("fsync"), fsync(fd))), \
                mock.patch.object(gowa.os, "replace", lambda a, b: (did.append("replace"), replace(a, b))):
            gowa.put_on_disk(str(self.src), str(self.to))
        self.assertEqual(did, ["fsync", "replace"])

    def test_the_launcher_reads_what_the_build_writes(self):
        host = (ROOT / "port" / "game_module_host.c").read_text(encoding="utf-8")
        build = (ROOT / "scripts" / "gowa.py").read_text(encoding="utf-8")
        for key in ("size = ", "sha256 = "):
            self.assertIn('strncmp(line, "%s", %d)' % (key, len(key)), host)
            self.assertIn("\\n%s%%" % key, build)


if __name__ == "__main__":
    unittest.main()
