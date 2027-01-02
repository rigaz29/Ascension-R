#!/usr/bin/env python3
"""Optimise for this PC (gowa.py kit-build --pgo): the compile options, what the training copy links against, and the
launcher's bar.

The training copy links clang's profile runtime into a DLL that has no C runtime. What the runtime takes from one comes
from ucrtbase.dll and kernel32.dll (port/kit/ucrtbase_pgo.def, kernel32_pgo.def), from the program's table, or from
port/game_module.c under GOWA_PGO_GEN. CI has no clang to link it, so this checks every function the runtime of LLVM
23.1.3 leaves to others (llvm-nm --undefined-only clang_rt.profile-x86_64.lib) against those, and that the DLL a
player plays with is built as before.

Usage:
    python tests/test_kit_pgo.py
"""
import argparse
import io
import json
import os
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import gowa  # noqa: E402

# clang_rt.profile-x86_64.lib of LLVM 23.1.3: what it does not define. The two bias variables are left out: the runtime
# names a default for each with /alternatename, which the link takes.
RUNTIME_NEEDS = set("""
    __acrt_iob_func __chkstk __imp_CloseHandle __imp_CreateEventW __imp_CreateFileA __imp_CreateFileMappingW
    __imp_FlushViewOfFile __imp_GetComputerNameExW __imp_GetLastError __imp_GetNativeSystemInfo
    __imp_GetOverlappedResult __imp_LockFileEx __imp_MapViewOfFile __imp_UnlockFile __imp_UnmapViewOfFile
    __imp_VirtualUnlock __imp_WideCharToMultiByte __security_check_cookie __security_cookie __stdio_common_vfprintf
    __stdio_common_vsprintf _chsize _errno _fdopen _fileno _get_osfhandle _mkdir _open_osfhandle _putenv atexit atoi
    calloc fclose fdopen feof fflush fileno fopen fread free fseek ftell fwrite getenv getpid malloc memcpy memset open
    realloc strchr strcmp strdup strerror strlen strncpy strrchr
""".split())


def def_names(name):
    text = (ROOT / "port" / "kit" / name).read_text(encoding="utf-8")
    body = text.split("EXPORTS", 1)[1]
    return {line.split(";")[0].strip() for line in body.splitlines() if line.split(";")[0].strip()}


def module_names():
    """What port/game_module.c defines by name: the table's thunks (game_module.h's GAME_MODULE_CRT), __chkstk, and
    under GOWA_PGO_GEN its cookie and the PLAIN and ALIAS thunks."""
    src = (ROOT / "port" / "game_module.c").read_text(encoding="utf-8")
    hdr = (ROOT / "port" / "game_module.h").read_text(encoding="utf-8")
    crt = re.search(r"#define GAME_MODULE_CRT\(X\)(.*?)\n\n", hdr, re.S).group(1)
    names = set(re.findall(r"X\((\w+)\)", crt)) | {"__chkstk"}
    pgo = src.split("#ifdef GOWA_PGO_GEN", 1)[1].split("#endif", 1)[0]
    names |= set(re.findall(r"PLAIN\((\w+)\)", pgo)) | set(re.findall(r"ALIAS\((\w+),", pgo))
    names |= set(re.findall(r"^(?:unsigned long long|void) (__security_\w+)", pgo, re.M))
    return names


class Flags(unittest.TestCase):
    def test_the_players_dll_is_built_as_before(self):
        for kind, src in (("ppu", "x.cpp"), ("spu", "x.c"), ("c", "game_module.c")):
            f = gowa.module_flags(kind, src)
            self.assertFalse([x for x in f if "profile" in x or "PGO" in x], kind)

    def test_gen_instruments_the_lifted_code_and_gives_the_module_its_writer(self):
        self.assertIn("-fprofile-instr-generate", gowa.module_flags("ppu", "x.cpp", "gen"))
        self.assertIn("-fprofile-instr-generate", gowa.module_flags("spu", "x.c", "gen"))
        c = gowa.module_flags("c", "game_module.c", "gen")
        self.assertIn("/DGOWA_PGO_GEN", c)
        self.assertFalse([x for x in c if x.startswith("-fprofile")])

    def test_a_profile_is_named_and_the_writer_left_out(self):
        prof = r"C:\work\train\game.profdata"
        self.assertIn("-fprofile-instr-use=" + prof, gowa.module_flags("spu", "x.c", prof))
        self.assertIn("-fprofile-instr-use=" + prof, gowa.module_flags("ppu", "x.cpp", prof))
        self.assertNotIn("/DGOWA_PGO_GEN", gowa.module_flags("c", "game_module.c", prof))


class Imports(unittest.TestCase):
    def test_every_function_the_runtime_takes_from_others_is_given(self):
        k32, ucrt, mod = def_names("kernel32_pgo.def"), def_names("ucrtbase_pgo.def"), module_names()
        missing = sorted(n for n in RUNTIME_NEEDS
                         if not (n[6:] in k32 if n.startswith("__imp_") else (n in ucrt or n in mod)))
        self.assertEqual(missing, [])

    def test_no_name_comes_from_two_places(self):
        # A ucrtbase name the module also defines would bring a second __imp_ of it: a duplicate at the link.
        self.assertEqual(sorted(def_names("ucrtbase_pgo.def") & module_names()), [])

    def test_the_training_kernel32_has_the_players(self):
        self.assertLessEqual(def_names("kernel32.def"), def_names("kernel32_pgo.def"))
        self.assertLessEqual({"CreateThread", "Sleep", "MoveFileExA"}, def_names("kernel32_pgo.def"))


class WithoutTheProfile(unittest.TestCase):
    """The profiled DLL did not link on a player's PC (#117): the player still gets one, built without the profile."""
    def build(self, profile, fails):
        made, was, say = [], gowa.cmd_module, gowa.say

        def module(args):
            made.append(args.pgo)
            if args.pgo in fails:
                gowa.die("lld-link failed (x)")
        gowa.cmd_module, gowa.say = module, lambda *a: None
        try:
            return gowa.kit_module("mod", 4, profile, "on (trained)" if profile else "off", "avx2"), made
        finally:
            gowa.cmd_module, gowa.say = was, say

    def test_the_profile_is_kept_when_it_builds(self):
        self.assertEqual(self.build("p", ()), ("on (trained)", ["p"]))

    def test_a_build_that_fails_with_it_is_made_without(self):
        self.assertEqual(self.build("p", ("p",)), ("none (with the profile: lld-link failed (x))", ["p", None]))

    def test_a_build_that_fails_without_one_fails(self):
        for profile, fails in ((None, (None,)), ("p", ("p", None))):
            with self.assertRaises(SystemExit):
                self.build(profile, fails)


class Bar(unittest.TestCase):
    def test_the_training_is_on_the_bar_only_when_asked(self):
        off = gowa.KitProgress(io.StringIO(), 4, gowa.KIT_CHUNKS)
        on = gowa.KitProgress(io.StringIO(), 4, gowa.KIT_CHUNKS, pgo=True)
        off.closed = on.closed = True
        self.assertNotIn("train", off.ORDER)
        self.assertEqual(off.ORDER, gowa.KitProgress.ORDER)
        for name in ("train_spu_programs", "train_compile", "train_link", "train", "merge"):
            self.assertIn(name, on.ORDER)
        self.assertLess(on.ORDER.index("merge"), on.ORDER.index("compile"))
        self.assertEqual(set(on.w), set(on.ORDER))

    def test_a_reused_profile_takes_the_training_off_the_bar(self):
        off = gowa.KitProgress(io.StringIO(), 4, gowa.KIT_CHUNKS)
        on = gowa.KitProgress(io.StringIO(), 4, gowa.KIT_CHUNKS, pgo=True)
        off.closed = on.closed = True
        on.no_training()
        self.assertEqual((on.ORDER, on.w, on.total, on.base), (off.ORDER, off.w, off.total, off.base))
        for p in (off, on):
            p.phase("compile", "Compiling")
        self.assertEqual(on.base, off.base)


class ProfileCache(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="kit-pgo-cache-")
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.out = os.path.join(self.dir, "game-code")
        self.work = os.path.join(self.out, "work")
        os.makedirs(self.work)
        self.src = os.path.join(self.dir, "trained.profdata")
        Path(self.src).write_bytes(b"PROF" * 2048)
        self.elf = os.path.join(self.dir, "GOWA.elf")
        Path(self.elf).write_bytes(b"ELF")
        self.orig = (gowa.WORK, gowa.GAME_ELF_SHA256, gowa.kit_llvm, gowa.llvm_version, gowa.module_abi, gowa.game_elf,
                     gowa.kit_id, gowa.kit_extras, gowa.kit_pgo_profile, gowa.kit_module, gowa.put_on_disk,
                     gowa.sha256, gowa.PROGRESS, gowa.say, gowa.shutil.disk_usage)
        self.clang = "23.1.3"
        self.abi = 7
        self.elf_sha = "e" * 64
        gowa.WORK = self.work
        gowa.GAME_ELF_SHA256 = self.elf_sha
        gowa.kit_llvm = lambda: "unused"
        gowa.llvm_version = lambda llvm: (self.clang, "0" * 40)
        gowa.module_abi = lambda: self.abi
        gowa.game_elf = lambda: self.elf
        gowa.kit_id = lambda: "kit123"
        gowa.kit_extras = lambda: []
        gowa.say = lambda *a: None
        gowa.PROGRESS = type("P", (gowa.NoProgress,), {"say": lambda self, *a: None})()

    def tearDown(self):
        (gowa.WORK, gowa.GAME_ELF_SHA256, gowa.kit_llvm, gowa.llvm_version, gowa.module_abi, gowa.game_elf,
         gowa.kit_id, gowa.kit_extras, gowa.kit_pgo_profile, gowa.kit_module, gowa.put_on_disk,
         gowa.sha256, gowa.PROGRESS, gowa.say, gowa.shutil.disk_usage) = self.orig

    def test_save_and_reuse_profile(self):
        self.assertTrue(gowa.kit_pgo_save(self.out, self.src, "avx2", abi=7, llvm="unused"))
        prof, note = gowa.kit_pgo_cached(self.out, "avx2", abi=7, llvm="unused")
        self.assertEqual(prof, os.path.join(self.out, gowa.PGO_CACHE))
        self.assertTrue(note.startswith("on (reused profile "))
        # Changes to cpu, abi, elf or clang version invalidate the cache.
        self.assertEqual(gowa.kit_pgo_cached(self.out, "avx", abi=7, llvm="unused"), (None, None))
        self.assertEqual(gowa.kit_pgo_cached(self.out, "avx2", abi=8, llvm="unused"), (None, None))
        self.clang = "24.0.0"
        self.assertEqual(gowa.kit_pgo_cached(self.out, "avx2", abi=7, llvm="unused"), (None, None))
        self.clang = "23.1.3"
        gowa.GAME_ELF_SHA256 = "f" * 64
        self.assertEqual(gowa.kit_pgo_cached(self.out, "avx2", abi=7, llvm="unused"), (None, None))
        gowa.GAME_ELF_SHA256 = self.elf_sha
        # So does another lifter.
        with mock.patch.object(gowa, "kit_lifter", lambda: "0" * 16):
            self.assertEqual(gowa.kit_pgo_cached(self.out, "avx2", abi=7, llvm="unused"), (None, None))
        self.assertRegex(gowa.kit_lifter(), "^[0-9a-f]{16}$")
        # The launcher looks for these two as they stand here (kit_refresh).
        self.assertIn('"abi": 7, ', Path(self.out, gowa.PGO_CACHE_META).read_text(encoding="utf-8"))
        self.assertIn('"cpu": "avx2"', Path(self.out, gowa.PGO_CACHE_META).read_text(encoding="utf-8"))
        # Corrupted profile bytes fail the SHA-256 check.
        Path(prof).write_bytes(b"BAD!" * 2048)
        self.assertEqual(gowa.kit_pgo_cached(self.out, "avx2", abi=7, llvm="unused"), (None, None))
        # Malformed metadata JSON or missing clang version fall back cleanly.
        self.assertTrue(gowa.kit_pgo_save(self.out, self.src, "avx2", abi=7, llvm="unused"))
        Path(self.out, gowa.PGO_CACHE_META).write_text("{bad json", encoding="utf-8")
        self.assertEqual(gowa.kit_pgo_cached(self.out, "avx2", abi=7, llvm="unused"), (None, None))
        gowa.llvm_version = lambda llvm: (_ for _ in ()).throw(OSError("no clang"))
        self.assertIsNone(gowa.kit_pgo_key("avx2", abi=7, llvm="unused"))

    def test_kit_build_reuses_saves_and_drops_bad_cached_profile(self):
        # Pre-populate lifted.txt so kit_build skips analyze/lift.
        Path(self.work, "lifted.txt").write_text("elf %s\nkit kit123\n" % self.elf_sha, encoding="ascii")
        Path(self.work, "build-module").mkdir()
        dll_src = Path(self.work, "build-module", gowa.MODULE_DLL)
        dll_src.write_bytes(b"DLL")
        real_sha = gowa.sha256
        gowa.sha256 = lambda p: self.elf_sha if p == self.elf else real_sha(p)
        free_bytes = [2048 << 20]  # 2 GB: enough for cached PGO (1.5 GB), too small for fresh training (3 GB)
        gowa.shutil.disk_usage = lambda p: type("U", (), {"free": free_bytes[0]})()

        trained = []
        used = []
        fail_with_profile = [False]

        def fake_train(out, jobs, cpu):
            trained.append(cpu)
            return self.src, "on (trained in 10 s, profile abc)"

        def fake_module(mod, jobs, profile, note, cpu):
            used.append((profile, note))
            if fail_with_profile[0] and profile:
                return "none (with the profile: lld-link failed)"
            return note

        gowa.kit_pgo_profile = fake_train
        gowa.kit_module = fake_module
        args = argparse.Namespace(pgo=True, fresh_pgo=False, cpu="avx2", keep_work=True)

        # 1. With 4 GB free and no cache: trains and saves profile.
        free_bytes[0] = 4096 << 20
        self.assertEqual(gowa.kit_build(self.out, 4, args, 0.0), 0)
        self.assertEqual(trained, ["avx2"])
        self.assertTrue(Path(self.out, gowa.PGO_CACHE).is_file())
        self.assertTrue(Path(self.out, gowa.PGO_CACHE_META).is_file())

        # 2. Next build with only 2 GB free: reuses cached profile and skips training.
        free_bytes[0] = 2048 << 20
        self.assertEqual(gowa.kit_build(self.out, 4, args, 0.0), 0)
        self.assertEqual(len(trained), 1)
        self.assertEqual(used[-1][0], os.path.join(self.out, gowa.PGO_CACHE))
        self.assertIn("reused profile", used[-1][1])

        # 3. If a cached profile fails to build the DLL, it is removed so the next build retrains.
        fail_with_profile[0] = True
        self.assertEqual(gowa.kit_build(self.out, 4, args, 0.0), 0)
        self.assertFalse(Path(self.out, gowa.PGO_CACHE).exists())
        self.assertFalse(Path(self.out, gowa.PGO_CACHE_META).exists())

        # 4. If a newly trained profile fails in kit_module, it is not saved to cache.
        free_bytes[0] = 4096 << 20
        self.assertEqual(gowa.kit_build(self.out, 4, args, 0.0), 0)
        self.assertEqual(len(trained), 2)
        self.assertFalse(Path(self.out, gowa.PGO_CACHE).exists())
        self.assertFalse(Path(self.out, gowa.PGO_CACHE_META).exists())

        # 5. --fresh-pgo bypasses a valid cached profile.
        fail_with_profile[0] = False
        self.assertTrue(gowa.kit_pgo_save(self.out, self.src, "avx2", abi=7, llvm="unused"))
        args.fresh_pgo = True
        self.assertEqual(gowa.kit_build(self.out, 4, args, 0.0), 0)
        self.assertEqual(len(trained), 3)


class Settings(unittest.TestCase):
    def test_ini_read_takes_sections_keys_and_quotes(self):
        p = ROOT / "tests" / "_kit_pgo_ini.tmp"
        p.write_text('[paths]\nHDD0 = "C:\\a b\\hdd0"\n; a note\n[patches]\ndisable_shadows = on\n', encoding="utf-8")
        try:
            ini = gowa.ini_read(str(p))
        finally:
            p.unlink()
        self.assertEqual(ini["paths"]["hdd0"], "C:\\a b\\hdd0")
        self.assertEqual(ini["patches"], {"disable_shadows": "on"})

    def test_nothing_to_take_off_is_taken_off(self):
        self.assertTrue(gowa.junction_off(str(ROOT / "tests" / "no-such-junction")))


if __name__ == "__main__":
    unittest.main()
